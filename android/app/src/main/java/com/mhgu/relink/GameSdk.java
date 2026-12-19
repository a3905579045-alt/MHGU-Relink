package com.mhgu.relink;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Check only the NSO header and extents; the native loader still decodes the segments. */
final class GameSdk {
    static boolean valid(File sdk) {
        if (!sdk.isFile()) return false;
        ByteBuffer h = ByteBuffer.allocate(0x100).order(ByteOrder.LITTLE_ENDIAN);
        try (DataInputStream in = new DataInputStream(new FileInputStream(sdk))) {
            in.readFully(h.array());
        } catch (IOException | SecurityException e) {
            return false;
        }
        if (h.getInt(0) != 0x304f534e) return false; // NSO0
        long length = sdk.length();
        long image = (u32(h, 0x34) + u32(h, 0x38) + u32(h, 0x3c) + 4095) & ~4095L;
        if (image > 0xc00000L) return false; // HLE_BASE - SDK_BASE
        for (int i = 0; i < 3; ++i) {
            int pos = 0x10 + 16 * i;
            long offset = u32(h, pos), size = u32(h, pos + 8), stored = u32(h, 0x60 + 4 * i);
            if ((h.getInt(0xc) & (1 << i)) == 0) stored = Math.max(stored, size);
            if (offset < 0x100 || size == 0 || stored == 0 || offset + stored > length ||
                    u32(h, pos + 4) + size > image) return false;
        }
        return true;
    }

    private static long u32(ByteBuffer h, int offset) {
        return Integer.toUnsignedLong(h.getInt(offset));
    }
}
