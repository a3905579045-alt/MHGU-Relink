#pragma once
#include <stdbool.h>

typedef struct Dir Dir;

#ifdef MHGU_NO_PARTIAL_ARC
static inline Dir *romfs_partial_take(Dir *mod) { (void)mod; return 0; }
static inline void romfs_partial_apply(Dir *root, Dir *p, const char *mod) { (void)root; (void)p; (void)mod; }
static inline bool romfs_partial_skip_plugin(const char *title) { (void)title; return false; }
#else
Dir *romfs_partial_take(Dir *mod);
void romfs_partial_apply(Dir *root, Dir *p, const char *mod);
bool romfs_partial_skip_plugin(const char *title);
#endif
