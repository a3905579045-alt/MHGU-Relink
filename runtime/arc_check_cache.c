// Advisory cache for old-layout ARC classification. Does not cache or modify mod bytes.
#include "arc_check_cache.h"
#ifndef MHGU_NO_ARC_CHECK_CACHE
#include "rt.h"
#include "arc_file_key.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define SLOTS (1u << 16)
#define LIMIT (SLOTS * 3 / 4)
#define CACHE_PATH "cache/arccheck-relink-v1.bin"

static const char magic[8] = "RLARC01";
typedef struct { uint64_t orig, mod; uint32_t result, check; } Entry;
_Static_assert(sizeof(Entry) == 24, "archive-check cache record");
static Entry *table;
static size_t used, hits;
static bool dirty;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t pair_hash(uint64_t orig, uint64_t mod) { return arc_hash(orig, &mod, sizeof mod); }
static uint32_t check(Entry e) {
    uint64_t h = pair_hash(e.orig, e.mod);
    return (uint32_t)(h ^ (h >> 32)) ^ (e.result * UINT32_C(0x9e3779b9));
}

static Entry *slot(uint64_t orig, uint64_t mod) {
    unsigned i = (unsigned)pair_hash(orig, mod) & (SLOTS - 1);
    while (table[i].result && (table[i].orig != orig || table[i].mod != mod)) i = (i + 1) & (SLOTS - 1);
    return &table[i];
}

void arc_check_begin(void) {
    table = calloc(SLOTS, sizeof *table);
    if (!table) return;
    used = hits = 0;
    dirty = false;
    FILE *f = fopen(CACHE_PATH, "rb");
    if (!f) return;
    char header[sizeof magic];
    if (fread(header, sizeof header, 1, f) == 1 && !memcmp(header, magic, sizeof magic)) {
        for (unsigned n = 0; n < LIMIT; ++n) {
            Entry e;
            if (fread(&e, sizeof e, 1, f) != 1) break;
            if (!e.orig || !e.mod || e.result < ARC_WHOLE || e.result > ARC_PARTIAL || e.check != check(e)) continue;
            Entry *p = slot(e.orig, e.mod);
            if (!p->result) ++used;
            *p = e;
        }
    }
    fclose(f);
}

bool arc_check_partial(const char *orig, uint64_t orig_key, const char *mod, uint64_t mod_key) {
    if (!table || !orig_key || !mod_key) return arc_partial(orig, mod);
    pthread_mutex_lock(&lock);
    uint32_t result = slot(orig_key, mod_key)->result;
    if (result) ++hits;
    pthread_mutex_unlock(&lock);
    if (result) return result == ARC_PARTIAL;
    ArcKind kind = arc_classify(orig, mod);
    if (kind != ARC_UNKNOWN) {
        pthread_mutex_lock(&lock);
        Entry *p = slot(orig_key, mod_key);
        if (!p->result && used < LIMIT) {
            *p = (Entry){orig_key, mod_key, (uint32_t)kind, 0};
            p->check = check(*p);
            ++used;
            dirty = true;
        }
        pthread_mutex_unlock(&lock);
    }
    return kind == ARC_PARTIAL;
}

void arc_check_finish(void) {
    if (!table) return;
    if (dirty) {
#ifdef _WIN32
        unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
        unsigned long pid = (unsigned long)getpid();
#endif
        mkdir("cache", 0755);
        char tmp[96];
        snprintf(tmp, sizeof tmp, "%s.%lu.tmp", CACHE_PATH, pid);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            bool ok = fwrite(magic, sizeof magic, 1, f) == 1;
            for (unsigned i = 0; ok && i < SLOTS; ++i)
                if (table[i].result) ok = fwrite(&table[i], sizeof table[i], 1, f) == 1;
            ok = fclose(f) == 0 && ok;
#ifdef _WIN32
            if (ok) ok = MoveFileExA(tmp, CACHE_PATH, MOVEFILE_REPLACE_EXISTING) != 0;
#else
            if (ok) ok = rename(tmp, CACHE_PATH) == 0;
#endif
            if (!ok) remove(tmp);
        }
    }
    LOG("[mods] archive checks: %zu cached hit(s)\n", hits);
    free(table);
    table = NULL;
}
#endif
