#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <strings.h>
#include <string.h>

// Private to the RomFS loader and its optional overlay modules.
typedef struct Dir Dir;
typedef struct {
    char *name, *path, *orig;  // orig: the first file this overlay replaced
    uint64_t size, data_off, arc_key;
    uint32_t off;
    Dir *parent;
    char *rpath;
    bool game_arc;
    int8_t partial;  // old-layout detection: 1 yes, 2 no, 0 not checked ahead
} File;
struct Dir {
    char *name;
    Dir *parent;
    Dir **dirs;
    File **files;
    int ndirs, nfiles, cdirs, cfiles;
    uint32_t off;
};

static inline bool romfs_is_arc(const char *name) {
    size_t len = strlen(name);
    return len > 4 && !strcasecmp(name + len - 4, ".arc");
}

// Updates the destination only after a successful merge. Never replaces it with invalid input.
bool romfs_merge_arc(File *dst, const File *src);
