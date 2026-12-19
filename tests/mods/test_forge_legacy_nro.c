#include <assert.h>

#include "forge_legacy_nro.h"

static void write_pair(const char *name, long offset, uint32_t w0, uint32_t w1) {
    FILE *f = fopen(name, "wb");
    uint32_t words[] = {w0, w1};
    assert(f && !fseek(f, 0x10, SEEK_SET) && fwrite("NRO0", 1, 4, f) == 4);
    assert(!fseek(f, offset, SEEK_SET) && fwrite(words, sizeof *words, 2, f) == 2 && !fclose(f));
}

int main(void) {
    ForgePluginPath paths[] = {"older/drink.nro", "./mhgu-sdk.nro", "./000-MG001-SHEN.NRO",
                               "./001-mhgu002-core.nro", "later/other.nro"};
    ForgePluginPath before[5];
    memcpy(before, paths, sizeof paths);
    uint32_t base = 0x03200000u;
    write_pair(paths[3], 0xc2120, 0x00898ac0u, 0x033b2a04u);
    write_pair(paths[2], 0x1b2a04, 0, 0);
    assert(!forge_legacy_nro_pin(paths, 5, base));  // a different file with the same name
    write_pair(paths[2], 0x1b2a04, 0xe92d500fu, 0xed2d0b10u);
    assert(!forge_legacy_nro_pin(paths, 3, base));  // no matching core
    assert(!forge_legacy_nro_pin(paths, 5, base + 0x10000));
    assert(!memcmp(before, paths, sizeof paths));
#ifdef MHGU_NO_LEGACY_NRO_BASE
    assert(!forge_legacy_nro_pin(paths, 5, base) && !memcmp(before, paths, sizeof paths));
    puts("PASS: legacy NRO placement opt-out preserves discovery order");
#else
    assert(forge_legacy_nro_pin(paths, 5, base));
    const int order[] = {2, 0, 1, 3, 4};
    for (int i = 0; i < 5; i++) assert(!strcmp(paths[i], before[order[i]]));
    assert(!forge_legacy_nro_pin(paths, 5, base));
    puts("PASS: matching legacy NRO gets the first address; all other plugin slots keep their relative order");
#endif
}
