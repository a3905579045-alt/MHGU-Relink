#pragma once
#include "arcmerge.h"
#include <stdint.h>
#include <sys/stat.h>

#ifdef MHGU_NO_ARC_CHECK_CACHE
static inline uint64_t arc_check_key(const char *path, const struct stat *st) { (void)path; (void)st; return 0; }
static inline void arc_check_begin(void) {}
static inline bool arc_check_partial(const char *orig, uint64_t orig_key, const char *mod, uint64_t mod_key) {
    (void)orig_key; (void)mod_key; return arc_partial(orig, mod);
}
static inline void arc_check_finish(void) {}
#else
#include "arc_file_key.h"
static inline uint64_t arc_check_key(const char *path, const struct stat *st) { return arc_file_key(path, st); }
void arc_check_begin(void);
bool arc_check_partial(const char *orig, uint64_t orig_key, const char *mod, uint64_t mod_key);
void arc_check_finish(void);
#endif
