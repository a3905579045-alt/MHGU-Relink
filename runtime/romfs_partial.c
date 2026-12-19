// Native support for packages laid out for the emulators' Partial Archives Forge plugin.
#include "romfs_partial.h"
#ifndef MHGU_NO_PARTIAL_ARC
#include "romfs_tree.h"
#include "rt.h"
#include <stdlib.h>

static bool native_partial(void) {
    const char *e = getenv("MHGU_FORGE_PARTIAL");
    return !(e && *e == '1');
}

bool romfs_partial_skip_plugin(const char *title) { return native_partial() && title && !strcmp(title, "Partial Archives"); }

static Dir *child(Dir *d, const char *name) {
    for (int i = 0; d && i < d->ndirs; ++i)
        if (!strcasecmp(d->dirs[i]->name, name)) return d->dirs[i];
    return NULL;
}

Dir *romfs_partial_take(Dir *mod) {
    if (!native_partial()) return NULL;
    Dir *nx = child(mod, "nativeNX");
    for (int i = 0; nx && i < nx->ndirs; ++i) {
        if (strcasecmp(nx->dirs[i]->name, "partial")) continue;
        Dir *p = nx->dirs[i];
        --nx->ndirs;
        memmove(nx->dirs + i, nx->dirs + i + 1, (size_t)(nx->ndirs - i) * sizeof *nx->dirs);
        return p;
    }
    return NULL;
}

static int group_order(const void *a, const void *b) {
    const char *x = (*(Dir *const *)a)->name, *y = (*(Dir *const *)b)->name;
    int order = strcasecmp(x, y);
    return order ? order : strcmp(x, y);
}

static int apply(Dir *dst, const Dir *src, int *skipped) {
    int merged = 0;
    for (int i = 0; i < src->nfiles; ++i) {
        File *mod = src->files[i];
        File *base = NULL;
        for (int k = 0; dst && k < dst->nfiles; ++k) {
            File *d = dst->files[k];
            if (d->game_arc && !strcasecmp(d->name, mod->name)) { base = d; break; }
        }
        if (base && romfs_merge_arc(base, mod)) ++merged;
        else if (++*skipped <= 3)
            LOG("[mods] %s: partial ARC ignored (no matching game archive, or merge failed)\n", mod->path);
    }
    for (int i = 0; i < src->ndirs; ++i)
        merged += apply(child(dst, src->dirs[i]->name), src->dirs[i], skipped);
    return merged;
}

void romfs_partial_apply(Dir *root, Dir *p, const char *mod) {
    if (!p) return;
    Dir *nx = child(root, "nativeNX");
    if (p->ndirs > 1) qsort(p->dirs, p->ndirs, sizeof *p->dirs, group_order);
    if (p->nfiles) LOG("[mods] %s: ignored %d file(s) directly in nativeNX/partial; a group folder is required\n", mod, p->nfiles);
    for (int i = 0; i < p->ndirs; ++i) {
        int skipped = 0;
        int merged = apply(nx, p->dirs[i], &skipped);
        LOG("[mods] %s: partial/%s: %d archive(s) merged, %d ignored\n", mod, p->dirs[i]->name, merged, skipped);
    }
}
#endif
