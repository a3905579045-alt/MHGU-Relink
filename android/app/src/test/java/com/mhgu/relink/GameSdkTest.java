package com.mhgu.relink;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import static org.junit.Assert.*;

public class GameSdkTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();

    @Test public void rejectsMissingDirectoryAndShortHeader() throws IOException {
        assertFalse(GameSdk.valid(new File(tmp.getRoot(), "missing")));
        assertFalse(GameSdk.valid(tmp.getRoot()));
        File sdk = tmp.newFile("sdk");
        Files.write(sdk.toPath(), new byte[] {'N','S','O','0'});
        assertFalse(GameSdk.valid(sdk));
    }

    @Test public void checksMagicAndAllThreeSegmentExtents() throws IOException {
        File sdk = tmp.newFile("sdk");
        ByteBuffer h = ByteBuffer.allocate(0x130).order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 0; i < 3; i++) {
            h.position(0x10 + i * 16);
            h.putInt(0x100 + i * 16).putInt(i * 4096).putInt(16);
            h.putInt(0x60 + i * 4, 16);
        }
        Files.write(sdk.toPath(), h.array());
        assertFalse(GameSdk.valid(sdk));
        h.putInt(0, 0x304f534e);
        Files.write(sdk.toPath(), h.array());
        assertTrue(GameSdk.valid(sdk));
        h.putInt(0x38, 64);
        Files.write(sdk.toPath(), h.array());
        assertFalse(GameSdk.valid(sdk)); // uncompressed copy past EOF
        h.putInt(0xc, 7);
        Files.write(sdk.toPath(), h.array());
        assertTrue(GameSdk.valid(sdk));
        for (int i = 0; i < 3; i++) {
            h.putInt(0x60 + i * 4, -1);
            Files.write(sdk.toPath(), h.array());
            assertFalse(GameSdk.valid(sdk));
            h.putInt(0x60 + i * 4, 16);
        }
        h.putInt(0x3c, -1);
        Files.write(sdk.toPath(), h.array());
        assertFalse(GameSdk.valid(sdk));
    }
}
