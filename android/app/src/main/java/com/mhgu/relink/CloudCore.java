/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package com.mhgu.relink;

import android.content.Context;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;
import java.util.Properties;
import java.util.UUID;

import io.github.mhsave.SaveArchive;
import io.github.mhsave.SaveConverter;

/**
 * Local side of the cloud menu: upload naming, staging a downloaded save, and applying it before the game
 * starts. Nothing here replaces the live save while the Activity is up. A downloaded save is written to
 * {@code MHGUCloud/pending} together with a journal that records the save folder, the SHA-256 of the current
 * save, and the SHA-256 of the new one. {@link #applyPending(Context)} runs from
 * {@code GameActivity.prepareFiles()}; it refuses the transaction if the live save changed in the meantime,
 * and it keeps a copy of the replaced save in {@code MHGUCloud/backups}.
 */
public final class CloudCore {
    static final String TAG = "MHGU";
    static final String FOLDER = "MHGUCloud";
    static final String PENDING = "pending";
    static final String JOURNAL = "request.properties";
    static final String BACKUPS = "backups";
    private static final String VERSION = "1";

    private CloudCore() {}

    static File dir(File home, String name) throws IOException {
        File f = new File(home, FOLDER + File.separator + name);
        if (!f.isDirectory() && !f.mkdirs() && !f.isDirectory()) throw new IOException("cannot create the cloud folder");
        return f;
    }

    public static File dir(Context c, String name) throws IOException {
        return dir(FilesFolder.get(c), name);
    }

    static byte[] read(File f) throws IOException {
        if (!f.isFile()) throw new IOException("the file named " + f.getName() + " does not exist");
        if (f.length() > SaveArchive.MAX_ZIP) throw new IOException("the file " + f.getName() + " is too large");
        return Files.readAllBytes(f.toPath());
    }

    static String hash(byte[] data) {
        try {
            StringBuilder text = new StringBuilder(64);
            for (byte b : MessageDigest.getInstance("SHA-256").digest(data)) {
                text.append(String.format(Locale.ROOT, "%02x", b));
            }
            return text.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException("SHA-256 is unavailable", e);
        }
    }

    /** Writes a new file through a synced temporary file in the same folder; an existing file is refused. */
    static void writeFresh(File target, byte[] data) throws IOException {
        publish(target, data, false);
    }

    /** Replaces a file through a synced temporary file in the same folder. */
    static void writeAtomic(File target, byte[] data) throws IOException {
        publish(target, data, true);
    }

    private static void publish(File target, byte[] data, boolean replace) throws IOException {
        File parent = target.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs() && !parent.isDirectory()) {
            throw new IOException("cannot create " + parent);
        }
        File tmp = new File(target.getPath() + ".part");
        if (tmp.exists() && !tmp.delete()) throw new IOException("cannot remove " + tmp.getName());
        try {
            try (FileOutputStream out = new FileOutputStream(tmp)) {
                out.write(data);
                out.getFD().sync();
            }
            if (!Arrays.equals(data, read(tmp))) throw new IOException("write-back check failed for " + target.getName());
            if (replace) {
                try {
                    Files.move(tmp.toPath(), target.toPath(),
                            StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                } catch (AtomicMoveNotSupportedException e) {
                    if (!tmp.renameTo(target)) throw new IOException("cannot replace " + target.getName());
                }
            } else {
                try {
                    Files.move(tmp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE);
                } catch (AtomicMoveNotSupportedException e) {
                    if (!tmp.renameTo(target)) throw new IOException("cannot publish " + target.getName());
                }
            }
        } finally {
            if (tmp.exists() && !tmp.delete()) tmp.deleteOnExit();
        }
    }

    static String uploadName(long millis) {
        return "Android_MHGU_" + millis + ".zip";
    }

    /** True while a downloaded save waits for the next start. */
    static boolean hasPending(File home) {
        return new File(new File(home, FOLDER + File.separator + PENDING), JOURNAL).isFile();
    }

    static File journal(File home) {
        return new File(new File(home, FOLDER + File.separator + PENDING), JOURNAL);
    }

    /**
     * Writes a downloaded save to {@code MHGUCloud/pending} and records the transaction. The live save is only
     * read, never written. Refuses if another restore is already waiting.
     */
    static File stage(File home, File slot, byte[] raw) throws IOException {
        SaveConverter.requireMhgu(raw);
        File live = new File(slot, "system");
        byte[] old = read(live);
        SaveConverter.requireMhgu(old);
        File pending = dir(home, PENDING);
        File journal = new File(pending, JOURNAL);
        if (journal.exists()) throw new IOException("a restore is already waiting; restart the app first");
        File data = new File(pending, "system-" + UUID.randomUUID() + ".bin");
        writeFresh(data, raw);
        try {
            Properties props = new Properties();
            props.setProperty("version", VERSION);
            props.setProperty("save", live.getCanonicalPath());
            props.setProperty("oldHash", hash(old));
            props.setProperty("newHash", hash(raw));
            props.setProperty("data", data.getCanonicalPath());
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            props.store(out, "MHGU Relink cloud restore");
            writeFresh(journal, out.toByteArray());
        } catch (IOException | RuntimeException e) {
            data.delete();
            throw e;
        }
        return journal;
    }

    public static File stage(Context c, byte[] raw) throws IOException {
        return stage(FilesFolder.get(c), SaveLayout.slot(c), raw);
    }

    /**
     * Before the game starts: puts a staged save in place, keeping a copy of the current one. Refuses when the
     * save folder moved, when the live save is no longer the one recorded at stage time, or when either file
     * fails its SHA-256 or MHGU check. Returns false when there is nothing to do or the restore failed; the
     * failure is logged and the journal is moved aside so a stale transaction is not retried at every start.
     */
    public static boolean applyPending(Context c) {
        try {
            return applyPending(FilesFolder.get(c), SaveLayout.slot(c));
        } catch (Exception e) {
            Log.e(TAG, "cloud restore: " + e.getMessage(), e);
            return false;
        }
    }

    static boolean applyPending(File home, File slot) throws IOException {
        File pending = new File(home, FOLDER + File.separator + PENDING);
        File journal = new File(pending, JOURNAL);
        if (!journal.isFile()) return false;
        Properties props = new Properties();
        try (InputStream in = new FileInputStream(journal)) {
            props.load(in);
        }
        File data = new File(props.getProperty("data", ""));
        boolean dataInsidePending = false;
        try {
            if (!VERSION.equals(props.getProperty("version"))) throw new IOException("unknown restore record");
            File dataParent = data.getCanonicalFile().getParentFile();
            if (dataParent == null || !dataParent.equals(pending.getCanonicalFile())) {
                throw new IOException("the staged save is outside the pending folder");
            }
            dataInsidePending = true;
            if (data.length() > SaveArchive.MAX_ZIP) throw new IOException("the staged save is too large");
            File live = new File(slot, "system");
            if (!live.getCanonicalPath().equals(props.getProperty("save"))) {
                throw new IOException("the save folder changed; the restore was cancelled");
            }
            byte[] old = read(live);
            SaveConverter.requireMhgu(old);
            if (!hash(old).equals(props.getProperty("oldHash"))) {
                throw new IOException("the save changed since the download; the restore was cancelled");
            }
            byte[] raw = read(data);
            SaveConverter.requireMhgu(raw);
            if (!hash(raw).equals(props.getProperty("newHash"))) {
                throw new IOException("the staged save failed its SHA-256 check");
            }
            backup(home, old);
            replace(live, old, raw, props.getProperty("oldHash"));
            if (!journal.delete() && journal.exists()) {
                throw new IOException("the save was restored but the pending record could not be removed");
            }
            if (!data.delete() && data.exists()) Log.w(TAG, "cloud restore: the staged copy stays");
            return true;
        } catch (IOException | RuntimeException e) {
            if (dataInsidePending) data.delete();
            discard(pending, journal);
            if (e instanceof IOException) throw (IOException) e;
            throw new IOException(e);
        }
    }

    private static void backup(File home, byte[] old) throws IOException {
        String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date());
        File backups = dir(home, BACKUPS);
        File keep = new File(backups, stamp);
        for (int i = 2; keep.exists() && i < 100; i++) keep = new File(backups, stamp + "-" + i);
        if (!keep.isDirectory() && !keep.mkdirs() && !keep.isDirectory()) throw new IOException("cannot create a backup folder");
        writeFresh(new File(keep, "system"), old);
    }

    private static void replace(File live, byte[] old, byte[] raw, String oldHash) throws IOException {
        File tmp = new File(live.getPath() + ".mhgucloud-new");
        if (tmp.exists()) throw new IOException("a temporary restore file was left next to the save; check it first");
        if (!hash(read(live)).equals(oldHash)) throw new IOException("the save changed just before writing; the restore was cancelled");
        writeFresh(tmp, raw);
        try {
            try {
                Files.move(tmp.toPath(), live.toPath(),
                        StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (AtomicMoveNotSupportedException e) {
                if (!tmp.renameTo(live)) throw new IOException("cannot replace the save");
            }
            if (!Arrays.equals(raw, read(live))) throw new IOException("the restored save does not read back the same");
        } catch (IOException e) {
            try {
                writeAtomic(live, old);
                if (!Arrays.equals(old, read(live))) throw new IOException("the rollback does not read back the same");
            } catch (IOException rollback) {
                e.addSuppressed(rollback);
                throw new IOException("the restore failed and the old save could not be verified; "
                        + "a copy is in MHGUCloud/" + BACKUPS, e);
            }
            throw new IOException("the restore failed; the old save was put back", e);
        } finally {
            if (tmp.exists() && !tmp.delete()) tmp.deleteOnExit();
        }
    }

    private static void discard(File pending, File journal) {
        File failed = new File(pending, "failed-" + System.currentTimeMillis() + ".properties");
        if (!journal.renameTo(failed) && journal.exists()) {
            if (!journal.delete()) Log.w(TAG, "cloud restore: the failed record stays in " + journal);
        }
    }
}
