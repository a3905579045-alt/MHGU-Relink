package com.mhgu.relink;

import static org.junit.Assert.*;
import org.junit.Test;

public class ModFilesTest {
    @Test public void emptyCleanedNameUsesDistinctSafeFolders() {
        assertTrue(ModFiles.safeName("... ").startsWith("mod-"));
        assertNotEquals(ModFiles.safeName("... "), ModFiles.safeName(" "));
        assertEquals("mod", ModFiles.safeName("mod"));
    }
}
