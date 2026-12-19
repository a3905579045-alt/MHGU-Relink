// Private to cheats.c. Only diagnostics: these writes never change cheat order or undo.
#pragma once
#ifdef MHGU_NO_CHEAT_OVERLAP
static inline void cheat_overlap_reset(void) {}
static inline void cheat_overlap_write(struct CheatWord *w, uint64_t a, uint32_t n, uint64_t v) {
    (void)w; (void)a; (void)n; (void)v;
}
#else
// Index pairs belong to the current list, never to heap pointers that a rescan can free.
static uint8_t overlap_told[(MAX_CHEATS * (MAX_CHEATS - 1) / 2 + 7) / 8];
static void cheat_overlap_reset(void) { memset(overlap_told, 0, sizeof overlap_told); }

static void cheat_overlap_write(struct CheatWord *w, uint64_t a, uint32_t n, uint64_t v) {
    uint32_t mask = 0, value = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t byte = a + i - w->addr;
        if (byte >= 4) continue;
        mask |= 0xffu << (8 * byte);
        value |= (uint32_t)((v >> (8 * i)) & 0xff) << (8 * byte);
    }
    if ((w->mask & mask) == mask && !((w->value ^ value) & mask)) return;
    w->mask |= mask;
    w->value = (w->value & ~mask) | value;

    int total = count(), index = 0;
    while (index < total && cheats[index] != cur) ++index;
    if (index == total) return;
    for (int i = 0; i < total; ++i) {
        const Cheat *other = cheats[i];
        if (i == index || !other->ran) continue;
        int hi = i > index ? i : index, lo = i < index ? i : index;
        unsigned bit = (unsigned)(hi * (hi - 1) / 2 + lo);
        if (overlap_told[bit / 8] & (1u << (bit % 8))) continue;
        for (int j = 0; j < other->nwords; ++j) {
            const struct CheatWord *old = &other->words[j];
            if (old->addr != w->addr || !((old->value ^ value) & old->mask & mask)) continue;
            overlap_told[bit / 8] |= (uint8_t)(1u << (bit % 8));
            const Module *m = &g_modules[w->addr >= SDK_BASE];
            LOG("[cheats] code overlap: \"%s\" (%s) and \"%s\" (%s) write different values at %s+%#x; the later write wins\n",
                other->name, other->file, cur->name, cur->file, m->name, w->addr - m->base);
            break;
        }
    }
}
#endif
