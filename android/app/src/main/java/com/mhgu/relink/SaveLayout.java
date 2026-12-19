package com.mhgu.relink;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.util.Arrays;

/**
 * The save slot used by Java (import/export/cloud) and by runtime/save_layout.c:
 * Saves/ in the files folder, or the folder chosen in mhgurecomp.ini ([Android] SaveFolder)/save_0.
 * The old MHGURecomp/save/save_0 is copied once; it is never deleted.
 */
final class SaveLayout {
    static final int SIZE = 5159100, MARK_AT = 0x14;
    private static final byte[] MARK = {0x74, (byte) 0xee, (byte) 0xb2, 0x36};
    private static final String MARKER = ".layout-v1";

    private SaveLayout() {}

    static File home(Context c) {
        return FilesFolder.get(c);
    }

    /** The folder chosen in the settings, or "" for the default Saves layout. */
    static String configured(Context c) {
        File ini = new File(home(c), "mhgurecomp.ini");
        try (BufferedReader r = new BufferedReader(new FileReader(ini))) {
            boolean android = false;
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.startsWith("[")) {
                    android = line.equalsIgnoreCase("[Android]");
                } else if (android && line.toLowerCase().startsWith("savefolder")) {
                    int eq = line.indexOf('=');
                    if (eq >= 0) {
                        String value = line.substring(eq + 1).trim();
                        return value.equalsIgnoreCase("none") ? "" : value;
                    }
                }
            }
        } catch (IOException e) {
            // (no settings yet)
        }
        return "";
    }

    /** The folder that holds system and system_backup. */
    static File slot(Context c) {
        String custom = configured(c);
        if (!custom.isEmpty()) return new File(custom, "save_0");
        return new File(home(c), "Saves");
    }

    /** The Saves folder before the slot (the cloud menu shows this path). */
    static File saves(Context c) {
        return slot(c);
    }

    static boolean isSave(File f) {
        if (f.length() != SIZE) return false;
        byte[] head = new byte[MARK_AT + MARK.length];
        try (FileInputStream in = new FileInputStream(f)) {
            if (in.read(head) != head.length) return false;
        } catch (IOException e) {
            return false;
        }
        return Arrays.equals(Arrays.copyOfRange(head, MARK_AT, head.length), MARK);
    }

    private static void copy(File from, File to) throws IOException {
        if (!to.getParentFile().isDirectory() && !to.getParentFile().mkdirs()) throw new IOException("no Saves folder");
        File tmp = new File(to.getPath() + ".part");
        try (FileInputStream in = new FileInputStream(from); FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            out.getFD().sync();
        }
        if (!tmp.renameTo(to)) {
            tmp.delete();
            throw new IOException("couldn't publish " + to);
        }
    }

    /** Before the game starts: copy the old slot into Saves once. */
    static synchronized void prepare(Context c) {
        if (!configured(c).isEmpty()) return;
        File saves = new File(home(c), "Saves");
        File marker = new File(saves, MARKER);
        File target = new File(saves, "system");
        try {
            if (!saves.isDirectory() && !saves.mkdirs() && !saves.isDirectory()) return;
            if (marker.isFile() || isSave(target)) {
                if (!marker.isFile()) marker.createNewFile();
                return;
            }
            File old = new File(home(c), "MHGURecomp/save/save_0/system");
            if (isSave(old)) {
                copy(old, target);
                File backup = new File(old.getParentFile(), "system_backup");
                if (isSave(backup)) copy(backup, new File(saves, "system_backup"));
            }
            marker.createNewFile();
        } catch (IOException e) {
            // (the native runtime tries again; the old slot stays usable)
        }
    }
}
