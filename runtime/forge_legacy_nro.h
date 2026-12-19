#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef char ForgePluginPath[1400];

#ifndef MHGU_NO_LEGACY_NRO_BASE
static inline bool forge_nro_has_pair(const char *path, long offset, uint32_t w0, uint32_t w1) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char magic[4];
    uint32_t words[2];
    bool match = !fseek(f, 0x10, SEEK_SET) && fread(magic, 1, sizeof magic, f) == sizeof magic &&
                 !memcmp(magic, "NRO0", sizeof magic) && !fseek(f, offset, SEEK_SET) &&
                 fread(words, sizeof *words, 2, f) == 2 && words[0] == w0 && words[1] == w1;
    fclose(f);
    return match;
}
#endif

static inline bool forge_legacy_nro_pin(ForgePluginPath *paths, int count, uint32_t base) {
#ifdef MHGU_NO_LEGACY_NRO_BASE
    (void)paths; (void)count; (void)base;
    return false;
#else
    if (base != 0x03200000u) return false;
    int shen = -1, core = -1;
    for (int i = 0; i < count; i++) {
        const char *name = strrchr(paths[i], '/') + 1;
        if (!strcasecmp(name, "000-mg001-shen.nro")) shen = i;
        if (!strcasecmp(name, "001-mhgu002-core.nro")) core = i;
    }
    // The core's hook table names an absolute address in the Shen code image, not a relocated symbol.
    if (shen <= 0 || core < 0 || !forge_nro_has_pair(paths[core], 0xc2120, 0x00898ac0u, 0x033b2a04u) ||
        !forge_nro_has_pair(paths[shen], 0x1b2a04, 0xe92d500fu, 0xed2d0b10u)) return false;
    ForgePluginPath first;
    memcpy(first, paths[shen], sizeof first);
    memmove(paths + 1, paths, shen * sizeof *paths);
    memcpy(paths[0], first, sizeof first);
    return true;
#endif
}
