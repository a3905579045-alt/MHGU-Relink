// SPDX-License-Identifier: MIT
// Copyright (c) 2026 MHGU-Relink contributors
package com.mhgu.relink;

import android.content.Context;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.text.SimpleDateFormat;
import java.util.Base64;
import java.util.Date;
import java.util.Locale;

import io.github.mhsave.SaveArchive;
import io.github.mhsave.SaveConverter;
import io.github.mhsave.WebDavClient;
import io.github.mhsave.ZipExporter;

/**
 * The cloud-save transaction and the MHGU/MHXX upload/download glue.
 *
 * <p>A download never touches the live save. It is validated and written to
 * {@code MHGUCloud/pending/system} together with a journal that records the save folder and the
 * hash of the live file. On the next start {@link #applyPending(Context)} checks both, keeps a
 * copy in {@code MHGUCloud/backups/<stamp>}, and only then replaces {@code system} and
 * {@code system_backup}. If the game saved in the meantime, the restore is refused and the
 * pending save is kept as a {@code failed-*.txt} note.</p>
 *
 * <p>Only plain files and streams are used here so the transaction can be tested without an
 * Android runtime.</p>
 */
final class CloudCore {
    static final String TAG = "MHGU";
    static final String STATE = "MHGUCloud";
    static final String PENDING = "pending";
    static final String BACKUPS = "backups";
    static final String TEMPLATE = "template-mhxx";
    static final String FOLDER_MHGU = "MHGU";
    static final String FOLDER_MHXX = "MHXX";

    private static final String JOURNAL = "restore.journal";
    private static final String SYSTEM = "system";
    private static final String SYSTEM_BACKUP = "system_backup";
    private static final int MAX_LIVE = 8 * 1024 * 1024;

    private CloudCore() {}

    // ---- files and state

    static File state(File home) {
        return new File(home, STATE);
    }

    static File pendingDir(File home) {
        return new File(state(home), PENDING);
    }

    static File journal(File home) {
        return new File(pendingDir(home), JOURNAL);
    }

    static File pendingSave(File home) {
        return new File(pendingDir(home), SYSTEM);
    }

    static File templateFile(File home) {
        return new File(new File(state(home), TEMPLATE), SYSTEM);
    }

    static boolean hasPending(File home) {
        return journal(home).isFile() && pendingSave(home).isFile();
    }

    // ---- staging

    /**
     * Validates {@code save} and writes it as pending. The live save is not touched. The returned
     * file is the journal {@link #applyPending(File, File)} reads.
     */
    static File stage(File home, File slot, byte[] save) throws IOException {
        SaveConverter.requireMhgu(save);
        File dir = pendingDir(home);
        mkdirs(dir);

        writeAtomic(pendingSave(home), save);

        String slotPath;
        try {
            slotPath = slot.getCanonicalPath();
        } catch (IOException e) {
            slotPath = slot.getAbsolutePath();
        }
        byte[] live = readIfExists(new File(slot, SYSTEM));
        String hash = live == null ? "-" : sha256(live);
        String text = "version=1\n"
                + "slot=" + Base64.getUrlEncoder().withoutPadding().encodeToString(slotPath.getBytes(StandardCharsets.UTF_8)) + "\n"
                + "sha256=" + hash + "\n";
        File journal = journal(home);
        writeAtomic(journal, text.getBytes(StandardCharsets.UTF_8));
        return journal;
    }

    /**
     * Applies a staged save. Returns false when there is nothing to apply. Throws (and keeps the
     * live save untouched) when the folder moved or the live save changed after staging.
     */
    static boolean applyPending(File home, File slot) throws IOException {
        File journal = journal(home);
        File pending = pendingSave(home);
        if (!journal.isFile() || !pending.isFile()) return false;

        String recordedSlot;
        String recordedHash;
        try {
            String text = new String(Files.readAllBytes(journal.toPath()), StandardCharsets.UTF_8);
            String slotValue = value(text, "slot=");
            String hashValue = value(text, "sha256=");
            if (!text.startsWith("version=1\n") || slotValue == null || hashValue == null) {
                throw new IOException("invalid journal");
            }
            recordedSlot = new String(Base64.getUrlDecoder().decode(slotValue), StandardCharsets.UTF_8);
            recordedHash = hashValue;
        } catch (RuntimeException | IOException e) {
            fail(home, "暂存记录已损坏（journal），未恢复：" + e.getMessage());
            throw new IOException("暂存记录已损坏（journal），未恢复。", e);
        }

        String currentSlot;
        try {
            currentSlot = slot.getCanonicalPath();
        } catch (IOException e) {
            currentSlot = slot.getAbsolutePath();
        }
        if (!currentSlot.equals(recordedSlot)) {
            fail(home, "存档文件夹已改变（folder），未恢复。下载时是 " + recordedSlot + "，现在是 " + currentSlot + "。");
            throw new IOException("存档文件夹已改变（folder），未恢复。");
        }

        File liveFile = new File(slot, SYSTEM);
        File liveBackupFile = new File(slot, SYSTEM_BACKUP);
        byte[] live = readIfExists(liveFile);
        String liveHash = live == null ? "-" : sha256(live);
        if (!liveHash.equals(recordedHash)) {
            fail(home, "存档在下载后已被游戏改写（changed），未覆盖。");
            throw new IOException("存档在下载后已被游戏改写（changed），未覆盖。");
        }

        byte[] save;
        try {
            save = readIfExists(pending);
            if (save == null) throw new IOException("暂存文件不见了（missing）。");
            SaveConverter.requireMhgu(save);
        } catch (IOException e) {
            fail(home, "暂存的存档无效（invalid），未恢复：" + e.getMessage());
            throw new IOException("暂存的存档无效（invalid），未恢复。", e);
        }

        // Read the current pair once and keep it before anything is replaced.
        byte[] liveBackup = readIfExists(liveBackupFile);
        if (live != null || liveBackup != null) backup(home, live, liveBackup);

        // Last check: if a save appeared between the first hash and the backup, refuse.
        byte[] latest = readIfExists(liveFile);
        String latestHash = latest == null ? "-" : sha256(latest);
        if (!latestHash.equals(recordedHash)) {
            fail(home, "存档在恢复过程中被改写（changed），未覆盖。");
            throw new IOException("存档在恢复过程中被改写（changed），未覆盖。");
        }

        mkdirs(slot);
        writeAtomic(liveFile, save);
        writeAtomic(liveBackupFile, save);

        deleteQuietly(journal);
        deleteQuietly(pending);
        File[] left = pendingDir(home).listFiles();
        if (left != null && left.length == 0) deleteQuietly(pendingDir(home));
        return true;
    }

    /** Before the game starts: apply a cloud download, never throwing into the game's start path. */
    static void applyPending(Context c) {
        try {
            File home = FilesFolder.get(c);
            File slot = SaveLayout.slot(c);
            if (applyPending(home, slot)) Log.i(TAG, "cloud: pending save applied");
        } catch (Exception e) {
            Log.w(TAG, "cloud: restore not applied: " + e.getMessage());
        }
    }

    /** Records why a staged save was refused; the pending data is removed, the note stays. */
    private static void fail(File home, String reason) {
        File dir = pendingDir(home);
        try {
            mkdirs(dir);
            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date());
            writeAtomic(new File(dir, "failed-" + stamp + ".txt"), reason.getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
            // (the pending data is still removed; the caller reports the refusal)
        }
        deleteQuietly(journal(home));
        deleteQuietly(pendingSave(home));
    }

    private static void backup(File home, byte[] system, byte[] backup) throws IOException {
        File root = new File(state(home), BACKUPS);
        mkdirs(root);
        String base = new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date());
        File keep = new File(root, base);
        for (int i = 2; keep.exists() && i < 1000; i++) keep = new File(root, base + "-" + i);
        if (!keep.mkdirs() && !keep.isDirectory()) throw new IOException("无法创建备份文件夹（backup）。");
        if (system != null) writeAtomic(new File(keep, SYSTEM), system);
        if (backup != null) writeAtomic(new File(keep, SYSTEM_BACKUP), backup);
    }

    // ---- MHXX template

    static void storeTemplate(File home, byte[] xx) throws IOException {
        SaveConverter.requireMhxx(xx);
        writeAtomic(templateFile(home), xx);
    }

    /** Reads a 3DS system file (at most SIZE_MHXX + 1 bytes) and stores it as the MHXX template. */
    static void importTemplate(File home, InputStream in) throws IOException {
        if (in == null) throw new IOException("无法读取所选的模板文件。");
        ByteArrayOutputStream out = new ByteArrayOutputStream(SaveConverter.SIZE_MHXX);
        byte[] buffer = new byte[1 << 16];
        int total = 0;
        int n;
        while ((n = in.read(buffer)) > 0) {
            total += n;
            if (total > SaveConverter.SIZE_MHXX) {
                throw new IOException("模板大小不正确（bytes）：MHXX 存档需要 " + SaveConverter.SIZE_MHXX + " 字节。");
            }
            out.write(buffer, 0, n);
        }
        storeTemplate(home, out.toByteArray());
    }

    static boolean hasTemplate(File home) {
        return templateFile(home).isFile();
    }

    // ---- upload / download

    /**
     * Packs the current save and uploads it. For MHXX the current MHGU save is converted with the
     * stored 3DS template. Returns the cloud file name.
     */
    static String upload(File home, File slot, String folder, WebDavClient client) throws IOException {
        if (!FOLDER_MHGU.equals(folder) && !FOLDER_MHXX.equals(folder)) {
            throw new IOException("云端文件夹只能是 MHGU 或 MHXX。");
        }
        byte[] save = readSave(slot);
        if (FOLDER_MHXX.equals(folder)) {
            File template = templateFile(home);
            if (!template.isFile()) {
                throw new IOException("尚未选择 MHXX 模板（一个 3DS 的 system 文件），无法转换上传。");
            }
            byte[] xxTemplate = readIfExists(template);
            if (xxTemplate == null) {
                throw new IOException("尚未选择 MHXX 模板（一个 3DS 的 system 文件），无法转换上传。");
            }
            SaveConverter.requireMhxx(xxTemplate);
            save = SaveConverter.to3ds(save, xxTemplate);
            SaveConverter.requireMhxx(save);
        }
        byte[] zip = ZipExporter.pack(save, new Date());
        String name = "Android_" + folder + "_" + System.currentTimeMillis() + ".zip";
        client.upload(folder, name, zip);
        return name;
    }

    /**
     * Downloads and validates a cloud save, then stages it. For MHXX the 3DS save is converted with
     * the current MHGU save as the template. Returns the staged pending file.
     */
    static File download(File home, File slot, String folder, String remoteName, WebDavClient client)
            throws IOException {
        if (!FOLDER_MHGU.equals(folder) && !FOLDER_MHXX.equals(folder)) {
            throw new IOException("云端文件夹只能是 MHGU 或 MHXX。");
        }
        byte[] zip = client.download(folder, remoteName);
        byte[] save;
        if (FOLDER_MHXX.equals(folder)) {
            byte[] xx = SaveArchive.extractRaw(zip);
            SaveConverter.requireMhxx(xx);
            byte[] guTemplate = readIfExists(new File(slot, SYSTEM));
            if (guTemplate == null) {
                throw new IOException("下载 MHXX 存档需要当前有效的 MHGU 存档作为模板（template）。");
            }
            SaveConverter.requireMhgu(guTemplate);
            save = SaveConverter.toSwitch(xx, guTemplate);
            SaveConverter.requireMhgu(save);
        } else {
            save = SaveArchive.extract(zip);
        }
        stage(home, slot, save);
        return pendingSave(home);
    }

    // ---- small IO helpers

    private static byte[] readSave(File slot) throws IOException {
        File file = new File(slot, SYSTEM);
        if (!file.isFile()) throw new IOException("找不到当前存档（" + file + "），请先在游戏中保存。");
        byte[] data = readIfExists(file);
        if (data == null) throw new IOException("找不到当前存档（" + file + "），请先在游戏中保存。");
        SaveConverter.requireMhgu(data);
        return data;
    }

    private static byte[] readIfExists(File file) throws IOException {
        if (!file.isFile()) return null;
        if (file.length() > MAX_LIVE) throw new IOException("文件大小异常（" + file.getName() + "）。");
        return Files.readAllBytes(file.toPath());
    }

    private static String value(String text, String prefix) {
        for (String line : text.split("\n")) if (line.startsWith(prefix)) return line.substring(prefix.length());
        return null;
    }

    private static String sha256(byte[] data) {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            byte[] hash = digest.digest(data);
            StringBuilder text = new StringBuilder(hash.length * 2);
            for (byte b : hash) text.append(String.format(Locale.ROOT, "%02x", b & 0xff));
            return text.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException("SHA-256 unavailable", e);
        }
    }

    private static void mkdirs(File dir) throws IOException {
        if (dir.isDirectory()) return;
        if (!dir.mkdirs() && !dir.isDirectory()) throw new IOException("无法创建文件夹（" + dir + "）。");
    }

    /** Writes to a sibling .part file with fsync, then renames over the target. */
    private static void writeAtomic(File target, byte[] data) throws IOException {
        File dir = target.getParentFile();
        if (dir == null) throw new IOException("没有目标文件夹（" + target + "）。");
        mkdirs(dir);
        File tmp = new File(dir, target.getName() + ".part");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(data);
            out.getFD().sync();
        }
        try {
            Files.move(tmp.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE);
        } catch (AtomicMoveNotSupportedException e) {
            Files.move(tmp.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
        }
    }

    private static void deleteQuietly(File file) {
        try {
            Files.deleteIfExists(file.toPath());
        } catch (IOException ignored) {
            // (the next start retries; a leftover file is harmless)
        }
    }
}
