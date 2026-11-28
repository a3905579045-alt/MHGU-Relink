/* SPDX-License-Identifier: GPL-3.0-or-later. MHGU Relink cloud saves. */
package io.github.mhsave;

import java.io.IOException;

/**
 * MHGU save-format checks. The cloud menu only ships MHGU (Switch) saves, so the MHXX conversion from the
 * reference implementation is not included: a save is 5159100 bytes and carries the game marker at +0x14.
 */
public final class SaveConverter {
    public static final int SIZE_MHGU = 5159100;
    public static final int MARK_OFFSET = 0x14;
    private static final byte[] MARK = {0x74, (byte) 0xee, (byte) 0xb2, 0x36};

    private SaveConverter() {}

    /** Throws unless {@code save} is exactly the size and marker of a save this game can load. */
    public static void requireMhgu(byte[] save) throws IOException {
        if (save == null) throw new IOException("no save data");
        if (save.length != SIZE_MHGU) {
            throw new IOException("not an MHGU save: " + save.length + " bytes instead of " + SIZE_MHGU);
        }
        for (int i = 0; i < MARK.length; i++) {
            if (save[MARK_OFFSET + i] != MARK[i]) throw new IOException("not an MHGU save: wrong game marker");
        }
    }
}
