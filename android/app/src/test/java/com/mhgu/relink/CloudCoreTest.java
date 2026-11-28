package com.mhgu.relink;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import org.junit.Test;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Date;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import io.github.mhsave.SaveArchive;
import io.github.mhsave.SaveConverter;
import io.github.mhsave.ZipExporter;

/** Local checks for the cloud ZIP format and for the staged-restore transaction (no Android runtime needed). */
public class CloudCoreTest {
    private static final int SIZE = SaveConverter.SIZE_MHGU;

    private static byte[] save(int seed) {
        byte[] data = new byte[SIZE];
        for (int i = 0; i < data.length; i++) data[i] = (byte) (i * 31 + seed * 7);
        data[SaveConverter.MARK_OFFSET] = 0x74;
        data[SaveConverter.MARK_OFFSET + 1] = (byte) 0xee;
        data[SaveConverter.MARK_OFFSET + 2] = (byte) 0xb2;
        data[SaveConverter.MARK_OFFSET + 3] = 0x36;
        return data;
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

    @Test
    public void zipRoundTripKeepsTheSave() throws Exception {
        byte[] original = save(3);
        byte[] zip = ZipExporter.pack(original, new Date(0));
        assertArrayEquals(original, SaveArchive.extract(zip));
    }

    @Test
    public void backupEntryIsAllowedAndIgnored() throws Exception {
        byte[] original = save(4);
        byte[] zip = zipOf("system", original, "system_backup", save(5));
        assertArrayEquals(original, SaveArchive.extract(zip));
    }

    @Test
    public void referenceSwitchLayoutIsAccepted() throws Exception {
        byte[] original = save(8);
        byte[] zip = zipOf("0100770008DD8000/", new byte[0],
                "0100770008DD8000/system", original,
                "0100770008DD8000/system_backup", save(9));
        assertArrayEquals(original, SaveArchive.extract(zip));
        try {
            SaveArchive.extract(zipOf("system", save(8), "0100770008DD8000/system", save(9)));
            fail("accepted two system files");
        } catch (IOException expected) {
            assertTrue(expected.getMessage().contains("more than one"));
        }
    }

    @Test
    public void unsafePathsAreRejected() throws Exception {
        String[] names = {"../system", "/system", "system/../system", "folder/system", "system\\evil", "C:system"};
        for (String name : names) {
            try {
                SaveArchive.extract(zipOf(name, save(6)));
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
            assertTrue(expected.getMessage().contains("bytes"));
        }
        byte[] wrongMarker = save(7);
        wrongMarker[SaveConverter.MARK_OFFSET] = 0;
        try {
            SaveConverter.requireMhgu(wrongMarker);
            fail("accepted a save with a wrong marker");
        } catch (IOException expected) {
            assertTrue(expected.getMessage().contains("marker"));
        }
        try {
            SaveArchive.extract(zipOf("system", wrongMarker));
            fail("ZIP with a wrong marker was accepted");
        } catch (IOException expected) {
            assertTrue(expected.getMessage().contains("marker"));
        }
        try {
            SaveArchive.extract(zipOf("system", new byte[100]));
            fail("ZIP with a short system was accepted");
        } catch (IOException expected) {
            assertTrue(expected.getMessage().contains("bytes"));
        }
    }

    @Test
    public void stagingNeverTouchesTheLiveSave() throws Exception {
        File home = home();
        try {
            File slot = slot(home);
            byte[] live = save(10), downloaded = save(11);
            File system = new File(slot, "system");
            Files.write(system.toPath(), live);

            File journal = CloudCore.stage(home, slot, downloaded);
            assertTrue(journal.isFile());
            assertTrue(CloudCore.hasPending(home));
            assertArrayEquals("stage must not write the live save", live, Files.readAllBytes(system.toPath()));

            assertTrue(CloudCore.applyPending(home, slot));
            assertArrayEquals(downloaded, Files.readAllBytes(system.toPath()));
            assertFalse(CloudCore.hasPending(home));

            File backups = new File(new File(home, "MHGUCloud"), "backups");
            File[] kept = backups.listFiles();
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
            byte[] live = save(20), downloaded = save(21), changed = save(22);
            File system = new File(slot, "system");
            Files.write(system.toPath(), live);
            assertTrue(CloudCore.stage(home, slot, downloaded).isFile());

            Files.write(system.toPath(), changed);  // the game saved after the download
            try {
                CloudCore.applyPending(home, slot);
                fail("restore replaced a save that changed after staging");
            } catch (IOException expected) {
                assertTrue(expected.getMessage().contains("changed"));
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
            Files.write(new File(slot, "system").toPath(), save(30));
            assertTrue(CloudCore.stage(home, slot, save(31)).isFile());
            File moved = new File(home, "Moved");
            assertTrue(moved.mkdirs());
            try {
                CloudCore.applyPending(home, moved);
                fail("restore accepted a different save folder");
            } catch (IOException expected) {
                assertTrue(expected.getMessage().contains("folder"));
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
            Files.write(new File(slot, "system").toPath(), save(40));
            assertFalse(CloudCore.applyPending(home, slot));
            assertFalse(CloudCore.hasPending(home));
        } finally {
            delete(home);
        }
    }
}
