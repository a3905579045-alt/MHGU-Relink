/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package io.github.mhsave;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipInputStream;

/**
 * Reads the {@code system} file out of a cloud ZIP. Only {@code system} (required) and {@code system_backup}
 * (ignored) are accepted, either at the ZIP root (what this app uploads) or under the reference app's
 * {@code 0100770008DD8000/} Switch folder. Every entry is checked against its declared size and CRC, and the
 * extracted save is validated with {@link SaveConverter#requireMhgu(byte[])}. Entry names are checked before
 * use, so a ZIP can never address a path outside the directory it would be written to.
 */
public final class SaveArchive {
    public static final int MAX_ZIP = 16 * 1024 * 1024;
    private static final String SAVE = "system", BACKUP = "system_backup";
    private static final String SWITCH_FOLDER = "0100770008DD8000";
    private static final int MAX_ENTRIES = 8;
    private static final int BUFFER = 32768;

    private SaveArchive() {}

    public static byte[] extract(byte[] zipData) throws IOException {
        if (zipData == null) throw new IOException("empty ZIP");
        if (zipData.length > MAX_ZIP) throw new IOException("ZIP is larger than 16 MB");
        byte[] save = null;
        long total = 0;
        int entries = 0;
        try (ZipInputStream zip = new ZipInputStream(new ByteArrayInputStream(zipData))) {
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                if (++entries > MAX_ENTRIES) throw new IOException("ZIP has too many entries");
                String rawName = entry.getName();
                if (entry.isDirectory() || rawName.endsWith("/")) {
                    if (!(SWITCH_FOLDER + "/").equals(rawName)) throw new IOException("ZIP contains a folder: " + rawName);
                    zip.closeEntry();
                    continue;
                }
                String name = safePath(rawName);
                boolean isSave = name.equals(SAVE) || name.equals(SWITCH_FOLDER + "/" + SAVE);
                boolean isBackup = name.equals(BACKUP) || name.equals(SWITCH_FOLDER + "/" + BACKUP);
                if (!isSave && !isBackup) {
                    throw new IOException("ZIP contains an unexpected file: " + name);
                }
                if (isSave && save != null) throw new IOException("ZIP contains more than one system file");
                boolean keep = isSave;
                ByteArrayOutputStream bytes = keep ? new ByteArrayOutputStream(SaveConverter.SIZE_MHGU) : null;
                CRC32 crc = new CRC32();
                long size = 0;
                byte[] buffer = new byte[BUFFER];
                int n;
                while ((n = zip.read(buffer)) != -1) {
                    size += n;
                    total += n;
                    if (size > SaveConverter.SIZE_MHGU) throw new IOException("ZIP entry is larger than one MHGU save");
                    if (total > 2L * SaveConverter.SIZE_MHGU) throw new IOException("ZIP expands to more than two saves");
                    crc.update(buffer, 0, n);
                    if (keep) bytes.write(buffer, 0, n);
                }
                if (entry.getSize() >= 0 && entry.getSize() != size) {
                    throw new IOException("ZIP entry size mismatch");
                }
                if (entry.getCrc() >= 0 && entry.getCrc() != crc.getValue()) {
                    throw new IOException("ZIP entry CRC mismatch");
                }
                if (keep) save = bytes.toByteArray();
                zip.closeEntry();
            }
        } catch (ZipException e) {
            throw new IOException("ZIP is corrupt: " + e.getMessage(), e);
        }
        if (save == null) throw new IOException("ZIP has no system file");
        SaveConverter.requireMhgu(save);
        return save;
    }

    /** Normalizes a ZIP entry name and rejects anything that could escape the target directory. */
    static String safePath(String raw) throws IOException {
        if (raw == null) throw new IOException("ZIP entry has no name");
        String name = raw.startsWith("./") ? raw.substring(2) : raw;
        if (name.isEmpty() || name.startsWith("/") || name.endsWith("/")
                || name.indexOf('\\') >= 0 || name.indexOf(':') >= 0 || name.indexOf('\0') >= 0) {
            throw new IOException("ZIP contains an unsafe path: " + raw);
        }
        for (String part : name.split("/", -1)) {
            if (part.isEmpty() || part.equals(".") || part.equals("..")) {
                throw new IOException("ZIP contains an unsafe path: " + raw);
            }
        }
        return name;
    }
}
