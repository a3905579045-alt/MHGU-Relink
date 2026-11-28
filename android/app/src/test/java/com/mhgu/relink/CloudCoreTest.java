// SPDX-License-Identifier: MIT
// Copyright (c) 2026 MHGU-Relink contributors
package com.mhgu.relink;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import org.junit.Test;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Date;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import io.github.mhsave.SaveArchive;
import io.github.mhsave.SaveConverter;
import io.github.mhsave.ZipExporter;

/** Format, ZIP and staged-restore checks that need no Android runtime. */
public class CloudCoreTest {
    private static final int GU = SaveConverter.SIZE_MHGU;
    private static final int XX = SaveConverter.SIZE_MHXX;
    private static final int MARK = SaveConverter.MARK_OFFSET;
    private static final int XX_HEADER = 1_205_364;
    private static final int GU_HEADER = 1_625_244;

    // ---- fixtures

    private static byte[] bytes(int size, int seed) {
        byte[] data = new byte[size];
        for (int i = 0; i < size; i++) data[i] = (byte) (i * 31 + seed * 7);
        return data;
    }

    private static byte[] gu(int seed) {
        byte[] data = bytes(GU, seed);
        data[MARK] = 0x74;
        data[MARK + 1] = (byte) 0xee;
        data[MARK + 2] = (byte) 0xb2;
        data[MARK + 3] = 0x36;
        return data;
    }

    private static byte[] xx(int seed) {
        return bytes(XX, seed);
    }

    private static byte[] zipOf(Object... namesAndData) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (int i = 0; i < namesAndData.length; i += 2) {
                zip.putNextEntry(new ZipEntry((String) namesAndData[i]));
                zip.write((byte[]) namesAndData[i + 1]);
                zip.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    private static File home() throws IOException {
        return Files.createTempDirectory("mhgu-cloud-test").toFile();
    }

    private static File slot(File home) throws IOException {
        File slot = new File(home, "Saves");
        assertTrue(slot.mkdirs() || slot.isDirectory());
        return slot;
    }

    private static void delete(File file) {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) delete(child);
        if (!file.delete()) file.deleteOnExit();
    }

    // ---- GU <-> MHXX conversion

    @Test
    public void xxToGuAndBackIsTheOriginal() throws Exception {
        byte[] source = xx(1);
        byte[] template = gu(2);
        byte[] converted = SaveConverter.toSwitch(source, template);
        assertEquals(GU, converted.length);
        SaveConverter.requireMhgu(converted);

        byte[] back = SaveConverter.to3ds(converted, source);
        assertEquals(XX, back.length);
        assertArrayEquals(source, back);
    }

    @Test
    public void xxToGuKeepsTheHeaderAndSlotLayout() throws Exception {
        byte[] source = xx(3);
        byte[] template = gu(4);
        byte[] converted = SaveConverter.toSwitch(source, template);

        assertArrayEquals(Arrays.copyOfRange(template, 0, 40), Arrays.copyOfRange(converted, 0, 40));
        assertArrayEquals(Arrays.copyOfRange(source, 4, 12), Arrays.copyOfRange(converted, 40, 48));
        assertArrayEquals(Arrays.copyOfRange(template, 44, GU_HEADER - 4),
                Arrays.copyOfRange(converted, 48, GU_HEADER));
        assertArrayEquals(Arrays.copyOfRange(source, XX_HEADER, 2_372_861),
                Arrays.copyOfRange(converted, GU_HEADER, 2_792_741));
        assertArrayEquals(Arrays.copyOfRange(source, 2_372_861, 2_372_921),
                Arrays.copyOfRange(converted, 2_792_741, 2_792_801));
        assertArrayEquals(Arrays.copyOfRange(source, 4_725_681, XX),
                Arrays.copyOfRange(converted, 5_158_629, GU));
    }

    @Test
    public void guToXxKeepsTheHeaderAndSlotLayout() throws Exception {
        byte[] source = gu(5);
        byte[] template = xx(6);
        byte[] converted = SaveConverter.to3ds(source, template);

        assertArrayEquals(Arrays.copyOfRange(template, 0, 4), Arrays.copyOfRange(converted, 0, 4));
        assertArrayEquals(Arrays.copyOfRange(source, 40, 44), Arrays.copyOfRange(converted, 4, 8));
        assertArrayEquals(Arrays.copyOfRange(template, 8, XX_HEADER),
                Arrays.copyOfRange(converted, 8, XX_HEADER));
        assertArrayEquals(Arrays.copyOfRange(source, GU_HEADER, 2_792_741),
                Arrays.copyOfRange(converted, XX_HEADER, 2_372_861));
        assertArrayEquals(Arrays.copyOfRange(source, 2_792_741, 2_792_801),
                Arrays.copyOfRange(converted, 2_372_861, 2_372_921));
        assertArrayEquals(Arrays.copyOfRange(source, 5_158_629, GU),
                Arrays.copyOfRange(converted, 4_725_681, XX));
    }

    @Test
    public void convertersRejectWrongSizesAndMarkers() throws Exception {
        try {
            SaveConverter.toSwitch(xx(7), new byte[100]);
            fail("accepted a short MHGU template");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("bytes"));
        }
        try {
            SaveConverter.to3ds(gu(8), new byte[XX + 1]);
            fail("accepted a wrong-size MHXX template");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("bytes"));
        }
        byte[] noMarker = gu(9);
        noMarker[MARK] = 0;
        try {
            SaveConverter.requireMhgu(noMarker);
            fail("accepted a save without the marker");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
        }
        try {
            SaveConverter.to3ds(new byte[GU], xx(10));
            fail("accepted an MHGU source without the marker");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
        }
        try {
            SaveConverter.toSwitch(xx(7), new byte[GU]);
            fail("accepted an MHGU template without the marker");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
        }
    }

    // ---- ZIP

    @Test
    public void zipRoundTripKeepsTheSave() throws Exception {
        byte[] original = gu(11);
        byte[] zip = ZipExporter.pack(original, new Date(0));
        assertArrayEquals(original, SaveArchive.extract(zip));
    }

    @Test
    public void backupEntryIsAllowedAndIgnored() throws Exception {
        byte[] original = gu(12);
        byte[] zip = zipOf("system", original, "system_backup", gu(13));
        assertArrayEquals(original, SaveArchive.extract(zip));
    }

    @Test
    public void referenceSwitchLayoutIsAccepted() throws Exception {
        byte[] original = gu(14);
        byte[] zip = zipOf("0100770008DD8000/", new byte[0],
                "0100770008DD8000/system", original,
                "0100770008DD8000/system_backup", gu(15));
        assertArrayEquals(original, SaveArchive.extract(zip));
    }

    @Test
    public void twoSystemEntriesAreRejected() throws Exception {
        try {
            SaveArchive.extract(zipOf("system", gu(16), "0100770008DD8000/system", gu(17)));
            fail("accepted two system files");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("more than one"));
        }
    }

    @Test
    public void unsafePathsAreRejected() throws Exception {
        String[] names = {"../system", "/system", "system/../system", "folder/system", "system\\evil", "C:system"};
        for (String name : names) {
            try {
                SaveArchive.extract(zipOf(name, gu(18)));
                fail("accepted unsafe ZIP entry " + name);
            } catch (IOException expected) {
                assertTrue(name + ": " + expected.getMessage(),
                        expected.getMessage().contains("unsafe") || expected.getMessage().contains("unexpected file"));
            }
        }
    }

    @Test
    public void sizeAndMarkerAreValidated() throws Exception {
        try {
            SaveConverter.requireMhgu(new byte[100]);
            fail("accepted a short save");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("bytes"));
        }
        byte[] wrongMarker = gu(19);
        wrongMarker[MARK] = 0;
        try {
            SaveConverter.requireMhgu(wrongMarker);
            fail("accepted a save with a wrong marker");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
        }
        try {
            SaveArchive.extract(zipOf("system", wrongMarker));
            fail("ZIP with a wrong marker was accepted");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
        }
        try {
            SaveArchive.extract(zipOf("system", new byte[100]));
            fail("ZIP with a short system was accepted");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("bytes"));
        }
    }

    @Test
    public void tooManyEntriesAreRejected() throws Exception {
        try {
            SaveArchive.extract(rawZipOf("system_backup", SaveArchive.MAX_ENTRIES + 1));
            fail("accepted more than 128 entries");
        } catch (IOException expected) {
            assertTrue(expected.getMessage(), expected.getMessage().contains("太多"));
        }
    }

    // ---- raw ZIP helper (ZipOutputStream refuses duplicate names, and the entry cap needs them)

    private static byte[] rawZipOf(String name, int count) throws IOException {
        byte[] nameBytes = name.getBytes(StandardCharsets.UTF_8);
        ByteArrayOutputStream local = new ByteArrayOutputStream();
        ByteArrayOutputStream central = new ByteArrayOutputStream();
        int offset = 0;
        for (int i = 0; i < count; i++) {
            writeLE(local, 0x04034b50, 4);
            writeLE(local, 20, 2);
            writeLE(local, 0, 2);
            writeLE(local, 0, 2);
            writeLE(local, 0, 2);
            writeLE(local, 0, 2);
            writeLE(local, 0, 4);
            writeLE(local, 0, 4);
            writeLE(local, 0, 4);
            writeLE(local, nameBytes.length, 2);
            writeLE(local, 0, 2);
            local.write(nameBytes);

            writeLE(central, 0x02014b50, 4);
            writeLE(central, 20, 2);
            writeLE(central, 20, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 4);
            writeLE(central, 0, 4);
            writeLE(central, 0, 4);
            writeLE(central, nameBytes.length, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 2);
            writeLE(central, 0, 4);
            writeLE(central, offset, 4);
            central.write(nameBytes);
            offset += 30 + nameBytes.length;
        }
        int centralOffset = offset;
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        local.writeTo(all);
        central.writeTo(all);
        writeLE(all, 0x06054b50, 4);
        writeLE(all, 0, 2);
        writeLE(all, 0, 2);
        writeLE(all, count, 2);
        writeLE(all, count, 2);
        writeLE(all, central.size(), 4);
        writeLE(all, centralOffset, 4);
        writeLE(all, 0, 2);
        return all.toByteArray();
    }

    private static void writeLE(ByteArrayOutputStream out, int value, int count) {
        for (int i = 0; i < count; i++) out.write((value >>> (8 * i)) & 0xff);
    }

    // ---- staged restore

    @Test
    public void stagingNeverTouchesTheLiveSave() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            byte[] live = gu(20), downloaded = gu(21);
            File system = new File(slot, "system");
            Files.write(system.toPath(), live);

            File journal = CloudCore.stage(home, slot, downloaded);
            assertTrue(journal.isFile());
            assertTrue(CloudCore.hasPending(home));
            assertArrayEquals("stage must not write the live save", live, Files.readAllBytes(system.toPath()));

            assertTrue(CloudCore.applyPending(home, slot));
            assertArrayEquals(downloaded, Files.readAllBytes(system.toPath()));
            assertFalse(CloudCore.hasPending(home));

            File[] kept = new File(new File(home, "MHGUCloud"), "backups").listFiles();
            assertNotNull(kept);
            assertEquals(1, kept.length);
            assertArrayEquals(live, Files.readAllBytes(new File(kept[0], "system").toPath()));
        } finally {
            delete(home);
        }
    }

    @Test
    public void restoreIsRefusedWhenTheLiveSaveChanges() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            byte[] live = gu(22), downloaded = gu(23), changed = gu(24);
            File system = new File(slot, "system");
            Files.write(system.toPath(), live);
            assertTrue(CloudCore.stage(home, slot, downloaded).isFile());

            Files.write(system.toPath(), changed);  // the game saved after the download
            try {
                CloudCore.applyPending(home, slot);
                fail("restore replaced a save that changed after staging");
            } catch (IOException expected) {
                assertTrue(expected.getMessage(), expected.getMessage().contains("changed"));
            }
            assertArrayEquals(changed, Files.readAllBytes(system.toPath()));
            assertFalse(CloudCore.hasPending(home));
            File[] failed = new File(new File(home, "MHGUCloud"), "pending")
                    .listFiles((dir, name) -> name.startsWith("failed-"));
            assertNotNull(failed);
            assertEquals(1, failed.length);
            File[] backups = new File(new File(home, "MHGUCloud"), "backups").listFiles();
            assertTrue("nothing was replaced, so there is no backup to keep", backups == null || backups.length == 0);
        } finally {
            delete(home);
        }
    }

    @Test
    public void restoreIsRefusedWhenTheSaveFolderMoved() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            Files.write(new File(slot, "system").toPath(), gu(25));
            assertTrue(CloudCore.stage(home, slot, gu(26)).isFile());
            File moved = new File(home, "Moved");
            assertTrue(moved.mkdirs());
            try {
                CloudCore.applyPending(home, moved);
                fail("restore accepted a different save folder");
            } catch (IOException expected) {
                assertTrue(expected.getMessage(), expected.getMessage().contains("folder"));
            }
            assertFalse(CloudCore.hasPending(home));
        } finally {
            delete(home);
        }
    }

    @Test
    public void nothingToApplyIsNotAnError() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            Files.write(new File(slot, "system").toPath(), gu(27));
            assertFalse(CloudCore.applyPending(home, slot));
            assertFalse(CloudCore.hasPending(home));
        } finally {
            delete(home);
        }
    }

    @Test
    public void invalidStagedSaveIsRejected() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            Files.write(new File(slot, "system").toPath(), gu(28));
            try {
                CloudCore.stage(home, slot, new byte[GU]);
                fail("staged a save without the marker");
            } catch (IOException expected) {
                assertTrue(expected.getMessage(), expected.getMessage().contains("marker"));
            }
            assertFalse(CloudCore.hasPending(home));
        } finally {
            delete(home);
        }
    }

    @Test
    public void corruptedPendingSaveIsDiscardedWithoutTouchingTheLiveSave() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            byte[] live = gu(41);
            File system = new File(slot, "system");
            Files.write(system.toPath(), live);
            assertTrue(CloudCore.stage(home, slot, gu(42)).isFile());
            Files.write(CloudCore.pendingSave(home).toPath(), new byte[GU]);

            try {
                CloudCore.applyPending(home, slot);
                fail("applied a corrupted pending save");
            } catch (IOException expected) {
                assertTrue(expected.getMessage(), expected.getMessage().contains("invalid"));
            }
            assertArrayEquals(live, Files.readAllBytes(system.toPath()));
            assertFalse(CloudCore.hasPending(home));
            File[] failed = CloudCore.pendingDir(home).listFiles((dir, name) -> name.startsWith("failed-"));
            assertNotNull(failed);
            assertEquals(1, failed.length);
        } finally {
            delete(home);
        }
    }

    @Test
    public void convertedMhxxSaveCanBeStagedAndApplied() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            byte[] live = gu(29);
            byte[] converted = SaveConverter.toSwitch(xx(30), live);
            Files.write(new File(slot, "system").toPath(), live);

            assertTrue(CloudCore.stage(home, slot, converted).isFile());
            assertTrue(CloudCore.applyPending(home, slot));
            assertArrayEquals(converted, Files.readAllBytes(new File(slot, "system").toPath()));
            assertArrayEquals(converted, Files.readAllBytes(new File(slot, "system_backup").toPath()));
        } finally {
            delete(home);
        }
    }

    // ---- MHXX template

    @Test
    public void mhxxTemplateIsStoredAndValidated() throws Exception {
        File home = home();
        try {
            byte[] template = xx(31);
            CloudCore.storeTemplate(home, template);
            assertArrayEquals(template, Files.readAllBytes(CloudCore.templateFile(home).toPath()));

            try {
                CloudCore.importTemplate(home, new ByteArrayInputStream(new byte[100]));
                fail("accepted a short MHXX template");
            } catch (IOException expected) {
                assertTrue(expected.getMessage(), expected.getMessage().contains("bytes"));
            }
            assertArrayEquals(template, Files.readAllBytes(CloudCore.templateFile(home).toPath()));
        } finally {
            delete(home);
        }
    }

    @Test
    public void importTemplateReadsAnExactThreeDsFile() throws Exception {
        File home = home();
        try {
            byte[] template = xx(32);
            CloudCore.importTemplate(home, new ByteArrayInputStream(template));
            assertArrayEquals(template, Files.readAllBytes(CloudCore.templateFile(home).toPath()));
            assertTrue(CloudCore.hasTemplate(home));
        } finally {
            delete(home);
        }
    }
}
