/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package io.github.mhsave;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.Date;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Packs one MHGU save into a ZIP with a single entry named {@code system}. */
public final class ZipExporter {
    private ZipExporter() {}

    public static byte[] pack(byte[] save, Date time) throws IOException {
        SaveConverter.requireMhgu(save);
        ByteArrayOutputStream bytes = new ByteArrayOutputStream(1024 * 1024);
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            ZipEntry entry = new ZipEntry("system");
            if (time != null) entry.setTime(time.getTime());
            zip.putNextEntry(entry);
            zip.write(save);
            zip.closeEntry();
        }
        return bytes.toByteArray();
    }
}
