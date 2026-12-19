// Shared by linux.c and android.c: guest backing, dirty page tracking and safe file reads.
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#if defined(__has_include)
#if __has_include(<linux/userfaultfd.h>)
#include <linux/userfaultfd.h>
#if defined(UFFDIO_WRITEPROTECT_MODE_WP) && defined(UFFD_USER_MODE_ONLY) && defined(__NR_userfaultfd)
#define HAVE_UFFD_WP 1     // synchronous write protection (headers from 5.11 on)
#if __has_include(<linux/fs.h>)
#include <linux/fs.h>
#endif
#if defined(PAGEMAP_SCAN) && defined(UFFD_FEATURE_WP_ASYNC) && defined(UFFD_FEATURE_WP_UNPOPULATED)
#define HAVE_UFFD_ASYNC 1  // asynchronous, read with PAGEMAP_SCAN (headers from 6.7 on)
#endif
#endif
#endif
#endif

// ---- guest address space
static uint64_t g_lo, g_hi;
#define COMMIT_CHUNK 0x10000ull
#define MAX_CHUNKS ((0x100000000ull + COMMIT_CHUNK - 1) / COMMIT_CHUNK)

// Per-chunk state, so the fault handler can tell "not backed yet" (back it and resume) from a real fault in backed
// memory (report it) without a lock: a signal handler may not take one, and several guest threads faulting into the
// same fresh chunk is the normal case. 0 not backed, 1 somebody is backing it, 2 backed.
enum { CHUNK_FREE = 0, CHUNK_BUSY, CHUNK_READY };
static _Atomic unsigned char g_chunk[MAX_CHUNKS];

// ---- page write tracking (plat_written_pages): every backed chunk is registered with a userfaultfd for write
// protection. Two ways, the first this kernel has:
// - Asynchronous (6.7+): PAGEMAP_SCAN lists the pages written since they were last protected (PAGE_IS_WRITTEN) and
//   protects them again in the same call; the kernel itself lifts the protection at the next write (no fault handler,
//   no thread), kernel writes included (read() into guest memory).
// - Synchronous (5.7+; Android phones): a write to a protected page stops its thread until ww_thread, reading the
//   userfaultfd, has set the page's bit in g_dirty and lifted the protection. A query reports the set bits, protects
//   those pages again and clears them. g_ww_lock keeps that apart from the thread: an unprotected page always has its
//   bit set, so no write goes unseen. Before 6.4 a page never touched can't be protected (no page table entry to mark)
//   and would take writes unseen: chunks are then backed whole (g_ww_populate). The kernel's own writes into a
//   protected page fail (the userfaultfd takes user-mode faults only, as unprivileged processes may): file reads into
//   guest memory go through plat_pread.
// g_ww: 1 on, else why not (log.txt shows it): -2 off (MHGU_NO_WRITE_WATCH / MHGU_WRITE_WATCH=0), -3 no userfaultfd
// (blocked or not built in), -4 the kernel has no write protection for it (before 5.7), -5 setting up failed, -6 a
// chunk couldn't be registered, -7 built without the headers, -8 pages couldn't be protected again, -9 MHGU_WRITE_WATCH=
// mprotect, -10 Android without MHGU_WRITE_WATCH=sync (the synchronous way isn't trusted there: ww_init). Wherever it
// isn't 1 (and not -2), the mprotect tracking below takes over (g_wt).
static _Atomic int g_ww = -7;
#ifdef HAVE_UFFD_WP
static int g_uffd = -1;
static bool g_ww_sync, g_ww_populate;
static uint64_t g_pg;
static _Atomic uint64_t *g_dirty;  // (sync) a bit per page of the window: written since protected, or never protected
static pthread_mutex_t g_ww_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t g_ww_faults;
#ifdef HAVE_UFFD_ASYNC
static int g_pagemap = -1;
#endif

static uint64_t page_bit(uint64_t a, _Atomic uint64_t **w) {
    uint64_t i = (a - g_lo) / g_pg;
    *w = &g_dirty[i >> 6];
    return 1ull << (i & 63);
}
static bool dirty_get(uint64_t a) { _Atomic uint64_t *w; uint64_t b = page_bit(a, &w); return (atomic_load(w) & b) != 0; }
static void dirty_set(uint64_t a) { _Atomic uint64_t *w; uint64_t b = page_bit(a, &w); atomic_fetch_or(w, b); }
static void dirty_clear(uint64_t a) { _Atomic uint64_t *w; uint64_t b = page_bit(a, &w); atomic_fetch_and(w, ~b); }

static int uffd_open(void) {
    int fd = (int)syscall(__NR_userfaultfd, O_CLOEXEC | O_NONBLOCK | UFFD_USER_MODE_ONLY);
    if (fd < 0) fd = (int)syscall(__NR_userfaultfd, O_CLOEXEC | O_NONBLOCK);  // (kernels before 5.11: no such flag)
    return fd;
}

// (sync) The write faults: mark the page written, then lift its protection, which also lets the thread go on.
static void *ww_thread(void *arg) {
    (void)arg;
    struct uffd_msg m[32];
    struct pollfd p = {.fd = g_uffd, .events = POLLIN};
    for (;;) {
        if (poll(&p, 1, -1) <= 0) continue;
        ssize_t r = read(g_uffd, m, sizeof m);
        if (r <= 0) continue;
        for (ssize_t i = 0; i < r / (ssize_t)sizeof *m; i++) {
            if (m[i].event != UFFD_EVENT_PAGEFAULT) continue;
            uint64_t a = m[i].arg.pagefault.address & ~(g_pg - 1);
            pthread_mutex_lock(&g_ww_lock);
            if (a >= g_lo && a < g_hi) dirty_set(a);
            struct uffdio_writeprotect wp = {.range = {.start = a, .len = g_pg}, .mode = 0};
            if (ioctl(g_uffd, UFFDIO_WRITEPROTECT, &wp)) {
                struct uffdio_range w = {.start = a, .len = g_pg};
                ioctl(g_uffd, UFFDIO_WAKE, &w);
            }
            pthread_mutex_unlock(&g_ww_lock);
            atomic_fetch_add(&g_ww_faults, 1);
        }
    }
    return NULL;
}
#endif

static void ww_init(void) {
#ifdef HAVE_UFFD_WP
    // (MHGU_WRITE_WATCH, tests: 0 off, "sync" never the asynchronous way, "sync-old" also as a kernel before 6.4)
    const char *env = getenv("MHGU_WRITE_WATCH");
    if (getenv("MHGU_NO_WRITE_WATCH") || (env && !strcmp(env, "0"))) { g_ww = -2; return; }
    if (env && !strcmp(env, "mprotect")) { g_ww = -9; return; }  // (wt_decide's way instead, below)
    bool force_sync = env && !strncmp(env, "sync", 4), force_old = env && !strcmp(env, "sync-old");
    g_pg = (uint64_t)sysconf(_SC_PAGESIZE);
#ifdef __ANDROID__
    // Some Android app sandboxes terminate on userfaultfd instead of returning an error. Opt in only.
    if ((!env || strcmp(env, "async")) && !force_sync) { g_ww = -10; return; }
#endif
    if (g_pg != PLAT_PAGE) { g_ww = -4; return; }
    int fd = uffd_open();
    if (fd < 0) { g_ww = -3; return; }
    struct uffdio_api api = {.api = UFFD_API};  // (no features asked: it answers with what this kernel has)
    int bad = ioctl(fd, UFFDIO_API, &api);
    close(fd);
    if (bad) { g_ww = -4; return; }
    uint64_t have = api.features;
#ifdef HAVE_UFFD_ASYNC
    if (!force_sync && (have & UFFD_FEATURE_WP_ASYNC)) {
        int pm = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
        fd = pm >= 0 ? uffd_open() : -1;
        struct uffdio_api a = {.api = UFFD_API, .features = UFFD_FEATURE_WP_ASYNC | UFFD_FEATURE_WP_UNPOPULATED};
        if (fd >= 0 && !ioctl(fd, UFFDIO_API, &a)) { g_uffd = fd, g_pagemap = pm, g_ww = 1; return; }
        if (fd >= 0) close(fd);
        if (pm >= 0) close(pm);
    }
#endif
    if (!(have & UFFD_FEATURE_PAGEFAULT_FLAG_WP)) { g_ww = -4; return; }
#ifdef __ANDROID__
    // Android: not the synchronous way unless asked for (MHGU_WRITE_WATCH=sync / sync-old): the mprotect tracking below
    // instead. 0.21.0 on a Mali-G57 MC2 phone (Vulkan 1.1, a kernel before 6.4: "chunks backed whole") drew the Main
    // Menu's lower half as a UI texture sheet, some players only: a quad drawn with old vertex data, which the vertex
    // cache reuses while the tracking says its pages weren't written. Write protection by page table bit can be lost
    // on older kernels when a page is moved or swapped out (compaction, zram: phones with little RAM do both all the
    // time), and the writes after it go unseen; mprotect protects whole mappings and survives that.
    if (!force_sync) { g_ww = -10; return; }
#endif
    uint64_t want = UFFD_FEATURE_PAGEFAULT_FLAG_WP;
#ifdef UFFD_FEATURE_WP_UNPOPULATED
    if ((have & UFFD_FEATURE_WP_UNPOPULATED) && !force_old) want |= UFFD_FEATURE_WP_UNPOPULATED;
#endif
    g_ww_populate = want == UFFD_FEATURE_PAGEFAULT_FLAG_WP;
    size_t words = (size_t)(((g_hi - g_lo) / g_pg + 63) / 64);
    g_dirty = malloc(words * sizeof *g_dirty);
    if (!g_dirty) { g_ww = -5; return; }
    memset((void *)g_dirty, 0xff, words * sizeof *g_dirty);  // (nothing protected yet: all count as written)
    fd = uffd_open();
    struct uffdio_api a = {.api = UFFD_API, .features = want};
    if (fd < 0 || ioctl(fd, UFFDIO_API, &a)) { if (fd >= 0) close(fd); g_ww = -4; return; }
    g_uffd = fd;
    pthread_t t;
    if (pthread_create(&t, NULL, ww_thread, NULL)) { close(fd); g_uffd = -1; g_ww = -5; return; }
    pthread_detach(t);
    g_ww_sync = true, g_ww = 1;
#endif
}

static bool chunk_back(uint64_t base) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE;
#ifdef HAVE_UFFD_WP
    if (g_ww == 1 && g_ww_populate) flags |= MAP_POPULATE;  // (every page present, so every page can be protected)
#endif
    void *p = mmap((void *)(uintptr_t)base, COMMIT_CHUNK, PROT_READ | PROT_WRITE, flags, -1, 0);
    if (p != (void *)(uintptr_t)base) return false;
#ifdef HAVE_UFFD_WP
    // (a fresh mapping, not yet protected: its pages count as written until the first query, as with MEM_WRITE_WATCH)
    struct uffdio_register r = {.range = {.start = base, .len = COMMIT_CHUNK}, .mode = UFFDIO_REGISTER_MODE_WP};
    if (g_ww == 1 && ioctl(g_uffd, UFFDIO_REGISTER, &r)) g_ww = -6;  // (from then on: content checks)
#endif
    return true;
}

#if defined(__ANDROID__) && defined(HAVE_UFFD_WP)
// Android: env.txt (MHGU_NO_WRITE_WATCH...) is only read in plat_init, so the tracking starts there, and the chunks
// already backed by then are registered now (filled first where untouched pages can't be protected). No guest code
// runs yet; a chunk backed meanwhile registers itself (twice is harmless).
static void ww_start_late(void) {
    ww_init();
    if (g_ww != 1) return;
    for (uint64_t i = 0; i < MAX_CHUNKS && g_lo + i * COMMIT_CHUNK < g_hi; i++) {
        if (atomic_load(&g_chunk[i]) != CHUNK_READY) continue;
        uint64_t base = g_lo + i * COMMIT_CHUNK;
        if (g_ww_populate)
            for (uint64_t p = base; p < base + COMMIT_CHUNK; p += g_pg)  // (a write that changes nothing: page present)
                __atomic_fetch_or((uint8_t *)(uintptr_t)p, 0, __ATOMIC_RELAXED);
        struct uffdio_register r = {.range = {.start = base, .len = COMMIT_CHUNK}, .mode = UFFDIO_REGISTER_MODE_WP};
        if (ioctl(g_uffd, UFFDIO_REGISTER, &r)) { g_ww = -6; return; }
    }
}
#endif

// The faulting address is inside the window and its chunk is not backed: back it. True = resume the instruction.
static bool lazy_commit(uint64_t a) {
    if (a < g_lo || a >= g_hi) return false;
    uint64_t idx = (a - g_lo) / COMMIT_CHUNK;
    if (idx >= MAX_CHUNKS) return false;
    unsigned char expect = CHUNK_FREE;
    if (atomic_compare_exchange_strong(&g_chunk[idx], &expect, CHUNK_BUSY)) {
        bool ok = chunk_back(g_lo + idx * COMMIT_CHUNK);
        atomic_store(&g_chunk[idx], ok ? CHUNK_READY : CHUNK_FREE);
        return ok;
    }
    while (atomic_load(&g_chunk[idx]) == CHUNK_BUSY) atomic_thread_fence(memory_order_acquire);
    return atomic_load(&g_chunk[idx]) == CHUNK_READY;  // (whoever won it backed the page: resume)
}

// ---- page write tracking without userfaultfd: mprotect (g_wt), for the kernels and systems where userfaultfd is
// refused or lacks write protection.
// (g_ww < 0 above: SELinux, seccomp, kernels before 5.7) - every Android phone or handheld, any Linux.
// A query makes the blocks it reports read-only ("armed"); the first write to one faults into fault_handler, which
// makes it writable again and marks it written, and the next query over it reports it and arms it again. Blocks of
// 16 KB rather than 4 KB pages: a quarter of the faults, mprotect calls and map entries, and the same on a 16 KB-page
// kernel. Still reported as 4 KB pages (textures.c wants that granularity); a block a query covers only in part keeps
// its other pages' news for the queries that cover them (wt_pend), as GetWriteWatch resets only the range asked about.
//   untracked  never asked about (writable): all written, for all anyone knows
//   armed      read-only, not written since it was last reported
//   dirty      written since (writable again): reported, then armed again
//   hot        dirty at query after query (a dynamic buffer, a busy variable beside a vertex buffer): left writable and
//              reported every time, so its writers don't fault every frame; watched again after about a second
//              (staggered by block, a few dozen per query: not a burst of faults), twice as long each time it is hot
//              again straight away (up to ~8 s)
//   busy       changing: only the thread that made it busy changes its protection (a query arming it; a fault or a
//              host write making it writable)
//   off        plat_protect owns its protection: always reported, never armed
// Only blocks in backed chunks are armed (lazy_commit maps a chunk read-write over whatever was there), and only in the
// ranges the renderer asks about (heap textures and vertex buffers: not the stacks, TLS or the HLE heap). An armed
// block no query has covered for ~10 s (a buffer gone, a texture no longer drawn) is unwatched: writable, untracked.
// The kernel doesn't take these faults (a read() into an armed page fails with EFAULT), as with synchronous
// userfaultfd: file reads into guest memory go through plat_pread, and plat_commit disarms the buffers
// the host writes next (IPC buffers). Each read-only run can cost two of the process's vm.max_map_count entries (it
// splits a mapping): arming stops at a budget (the runs as last counted, + those armed and split since), and if
// mprotect runs out anyway (ENOMEM) where a write needs its page the tracking ends: every backed chunk writable again,
// every query "all written" (as without tracking: the renderer compares contents).
// MHGU_WRITE_WATCH=mprotect: this way even where userfaultfd works (tests). MHGU_WRITE_TRACKING_STATS=1 (or
// MHGU_VK_STATS): the counts in the log every 2 s.
#define WT_BLOCK 0x4000ull
#define WT_PAGES ((unsigned)(WT_BLOCK / PLAT_PAGE))
#define WT_ALL ((1u << WT_PAGES) - 1)
#define WT_BLOCKS (0x100000000ull / WT_BLOCK)
#define WT_STRIKES 4      // dirty at this many queries in a row, each within WT_COOL of the last: hot
#define WT_COOL 48        // in ticks of ~2 ms (plat_now_ns >> 21): ~100 ms
#define WT_REARM 512      // ticks a hot block stays unwatched: ~1 s, + 2 per (block number & 255) (staggered: up to ~1 s
                          // more), doubled each time it is hot again straight after a re-arm (WT_AGAIN)...
#define WT_BACKOFF 3      // ...this many times at most (~8.6 s)
#define WT_AGAIN 0x80     // (wt_back: re-armed from hot, not cool since)
#define WT_REARM_MAX 64   // hot blocks re-armed by one query at most (the others at the next ones)
#define WT_IDLE 10        // in ~1.07 s (plat_now_ns >> 30): an armed block no query has covered for longer is unwatched
enum { WT_UNTRACKED = 0, WT_ARMED, WT_DIRTY, WT_HOT, WT_BUSY, WT_OFF };
static _Atomic unsigned char wt_state[WT_BLOCKS];
static _Atomic unsigned char wt_pend[WT_BLOCKS];  // armed: its pages written before it was armed, not reported yet
static unsigned char wt_strikes[WT_BLOCKS];       // (these four, the run counts and the bounds: queries only, under
static uint16_t wt_time[WT_BLOCKS];               //  wt_qlock)
static unsigned char wt_back[WT_BLOCKS];          // (hot: the re-arm period's doublings, | WT_AGAIN)
static unsigned char wt_seen[WT_BLOCKS];          // (the last query over it, in ~1.07 s: WT_IDLE)
static _Atomic int g_wt;                          // 1 on (wt_decide: no userfaultfd tracking here), 0 off
static _Atomic int g_wt_full, g_wt_dead;          // full: arming failed (out of map entries), none since; dead: ended
static int wt_runs, wt_max_runs;                  // read-only runs (as last counted, + those armed since) / budget
static _Atomic int wt_splits;                     // armed blocks made writable since that count (each may split a run)
static uint64_t wt_lo_b = ~0ull, wt_hi_b;         // blocks ever queried: [lo, hi)
static _Atomic uint64_t wt_n_query, wt_n_armed, wt_n_fault, wt_n_host, wt_n_idle, wt_faults_total;
static pthread_mutex_t wt_qlock = PTHREAD_MUTEX_INITIALIZER;  // (queries: never taken in the fault handler)

static void wt_spin(int i) {
    if (i > 64) sched_yield();
    else atomic_thread_fence(memory_order_acquire);
}

// Out of map entries where a write needed its block writable: every block of every backed chunk read-write again
// (that only joins mappings: it can't run out itself) but plat_protect's (off: their protection is its caller's), and
// from now on every query answers "all written". Signal-safe.
static bool wt_give_up_block(uint64_t b) {
    return atomic_load(&g_chunk[b * WT_BLOCK / COMMIT_CHUNK]) == CHUNK_READY && atomic_load(&wt_state[b]) != WT_OFF;
}
static void wt_give_up(void) {
    atomic_store(&g_wt_dead, 1);
    uint64_t n = (g_hi - g_lo) / WT_BLOCK;
    if (n > WT_BLOCKS) n = WT_BLOCKS;
    for (uint64_t b = 0; b < n;) {
        uint64_t e = b;
        while (e < n && wt_give_up_block(e)) e++;
        if (e > b) mprotect((void *)(uintptr_t)(g_lo + b * WT_BLOCK), (e - b) * WT_BLOCK, PROT_READ | PROT_WRITE);
        b = e + 1;
    }
}

// Blocks [rb, re) read-write, one mprotect (the caller has them busy). Signal-safe.
static void wt_rw(uint64_t rb, uint64_t re) {
    void *p = (void *)(uintptr_t)(g_lo + rb * WT_BLOCK);
    if (mprotect(p, (re - rb) * WT_BLOCK, PROT_READ | PROT_WRITE) != 0) {  // (ENOMEM: splitting the mapping needs an entry)
        wt_give_up();
        mprotect(p, (re - rb) * WT_BLOCK, PROT_READ | PROT_WRITE);
    }
}

// Block b writable again. 1: it was armed (now dirty: a write is on its way); 2 (heal): it was dirty or hot and is made
// writable all the same - a fault there raced whoever disarmed it, or hit a run whose arming failed halfway (mprotect
// may change part of a range before it fails); 0: none of those, not ours. Signal-safe: atomics, mprotect, sched_yield.
static int wt_unprotect(uint64_t b, bool heal) {
    for (int i = 0;; i++) {
        unsigned char s = atomic_load(&wt_state[b]);
        if (s == WT_BUSY) { wt_spin(i); continue; }
        if (s != WT_ARMED && (!heal || (s != WT_DIRTY && s != WT_HOT))) return 0;
        if (!atomic_compare_exchange_weak(&wt_state[b], &s, WT_BUSY)) continue;
        wt_rw(b, b + 1);
        if (s == WT_ARMED) atomic_fetch_add_explicit(&wt_splits, 1, memory_order_relaxed);  // (its run split, maybe)
        atomic_store(&wt_state[b], s == WT_ARMED ? WT_DIRTY : s);
        return s == WT_ARMED ? 1 : 2;
    }
}

static bool wt_backed(uint64_t off) {  // (off: from g_lo, inside the window) its chunk is backed
    return atomic_load(&g_chunk[off / COMMIT_CHUNK]) == CHUNK_READY;
}

// A SIGSEGV at host address a: a write to a block a query armed? True: it is writable now, resume the instruction.
static bool wt_fault(uint64_t a) {
    if (atomic_load_explicit(&g_wt, memory_order_relaxed) <= 0 || a < g_lo || a >= g_hi) return false;
    uint64_t off = a - g_lo, b = off / WT_BLOCK, next = (b + 1) * WT_BLOCK;
    // (a chunk not backed yet is lazy_commit's: none of it is armed, and a heal of the next block below would resume a
    // fault only backing this chunk ends, forever)
    if (!wt_backed(off)) return false;
    int r = wt_unprotect(b, true), armed = r == 1;
    // (an access across a block's end may be reported at its first byte: the read-only part is then the next block -
    // if its chunk is backed, else nothing of it is armed)
    if (off % WT_BLOCK >= WT_BLOCK - 64 && g_lo + next < g_hi && wt_backed(next)) {
        int r2 = wt_unprotect(b + 1, true);
        armed += r2 == 1;
        r |= r2;
    }
    if (armed) {
        atomic_fetch_add_explicit(&wt_n_fault, (uint64_t)armed, memory_order_relaxed);
        atomic_fetch_add_explicit(&wt_faults_total, (uint64_t)armed, memory_order_relaxed);
    }
    return r != 0;
}

// The blocks host [addr, addr+size) touches inside the window: [*b0, *b1).
static bool wt_range(uint64_t addr, uint64_t size, uint64_t *b0, uint64_t *b1) {
    uint64_t end = addr + size;
    if (!size || end <= g_lo || addr >= g_hi) return false;
    if (addr < g_lo) addr = g_lo;
    if (end > g_hi) end = g_hi;
    *b0 = (addr - g_lo) / WT_BLOCK;
    *b1 = (end - g_lo + WT_BLOCK - 1) / WT_BLOCK;
    return true;
}

// Blocks [b0, b1): the armed ones writable again - claimed busy, then one mprotect per run of them, as arming does - and
// then `to`; the others `to` as well if all, else left as they are. The number that were armed.
static uint64_t wt_open(uint64_t b0, uint64_t b1, unsigned char to, bool all) {
    uint64_t rb = b0, re = b0, n = 0;  // claimed, still read-only: [rb, re)
    for (uint64_t b = b0; b <= b1; b++) {
        bool claim = false;
        for (int i = 0; b < b1; i++) {  // (busy: another thread's for a moment; claims go up, so none waits on ours)
            unsigned char s = atomic_load(&wt_state[b]);
            if (s == WT_BUSY) { wt_spin(i); continue; }
            if (s != WT_ARMED && (!all || s == to)) break;
            if (atomic_compare_exchange_weak(&wt_state[b], &s, s == WT_ARMED ? WT_BUSY : to)) { claim = s == WT_ARMED; break; }
        }
        if (claim) {
            if (re == rb) rb = b;
            re = b + 1;
        } else if (re > rb) {
            wt_rw(rb, re);
            atomic_fetch_add_explicit(&wt_splits, 1, memory_order_relaxed);  // (a run split, maybe)
            for (uint64_t k = rb; k < re; k++) atomic_store(&wt_state[k], to);
            n += re - rb;
            rb = re;
        }
    }
    return n;
}

// The host writes [addr, addr+size) next, maybe through the kernel (which can't take the fault): the armed blocks there
// writable again, as written.
static void wt_disarm(uint64_t addr, uint64_t size) {
    uint64_t b0, b1;
    if (atomic_load(&g_wt) <= 0 || !wt_range(addr, size, &b0, &b1)) return;
    uint64_t n = wt_open(b0, b1, WT_DIRTY, false);
    if (n) atomic_fetch_add_explicit(&wt_n_host, n, memory_order_relaxed);
}

// plat_protect: those blocks' protection is the caller's now. Armed ones writable first: the caller may change only
// part of a block, and a write to the rest of it would fault with nobody to take it.
// (also with the tracking off: wt_protected tells the fault handler which faults are real)
static void wt_forget(uint64_t addr, uint64_t size) {
    uint64_t b0, b1;
    if (wt_range(addr, size, &b0, &b1)) wt_open(b0, b1, WT_OFF, true);
}

// A fault at host address a in a block plat_protect made read-only or inaccessible: a real fault (the caller's
// protection did its job), not a page to back. lazy_commit would resume it - its chunk is backed - and the same access
// would fault again forever (the control file's "protect" hung instead of naming the writer). Signal-safe.
static bool wt_protected(uint64_t a) {
    if (a < g_lo || a >= g_hi || !wt_backed(a - g_lo)) return false;
    return atomic_load(&wt_state[(a - g_lo) / WT_BLOCK]) == WT_OFF;
}

static unsigned wt_in(uint64_t base, uint64_t lo, uint64_t hi) {  // the pages of the block at base inside [lo, hi)
    unsigned m = 0;
    for (unsigned p = 0; p < WT_PAGES; p++)
        if (base + p * PLAT_PAGE >= lo && base + (p + 1) * PLAT_PAGE <= hi) m |= 1u << p;
    return m;
}

// A query found block b dirty. True: it has been at query after query, and is hot now (left writable).
static bool wt_heat(uint64_t b, uint16_t t) {
    uint16_t d = (uint16_t)(t - wt_time[b]);
    if (!wt_strikes[b] || d > WT_COOL) wt_strikes[b] = 1, wt_time[b] = t, wt_back[b] = 0;  // (the first write in a while)
    else if (d >= 2 && wt_strikes[b] < WT_STRIKES) wt_strikes[b]++, wt_time[b] = t;  // (queries within ~4 ms: once)
    unsigned char e = WT_DIRTY;
    if (wt_strikes[b] < WT_STRIKES || !atomic_compare_exchange_strong(&wt_state[b], &e, WT_HOT)) return false;
    unsigned char k = wt_back[b] & ~WT_AGAIN;  // (hot again straight after its re-arm: left alone twice as long)
    wt_back[b] = (unsigned char)((wt_back[b] & WT_AGAIN) && k < WT_BACKOFF ? k + 1 : k);
    return true;
}

static unsigned wt_rearm_ticks(uint64_t b) {  // how long hot block b stays unwatched (staggered: not all at once)
    return ((unsigned)WT_REARM << (wt_back[b] & ~WT_AGAIN)) + (unsigned)(b & 255) * 2;
}

// Blocks [rb, re), busy (claimed by a query over host [lo, hi)): read-only together, armed. Their pages outside the query
// stay pending - written, for all anyone knows - until a query over them reports them.
static void wt_arm(uint64_t rb, uint64_t re, uint64_t lo, uint64_t hi) {
    bool dead = atomic_load(&g_wt_dead);
    bool ok = !dead && mprotect((void *)(uintptr_t)(g_lo + rb * WT_BLOCK), (re - rb) * WT_BLOCK, PROT_READ) == 0;
    int err = errno;  // (logged below, once the blocks are no longer busy: a fault on one waits for that)
    for (uint64_t b = rb; b < re; b++) {
        if (ok) atomic_store(&wt_pend[b], (unsigned char)(WT_ALL & ~wt_in(g_lo + b * WT_BLOCK, lo, hi)));
        atomic_store(&wt_state[b], ok ? WT_ARMED : WT_DIRTY);  // (failed: any part made read-only anyway heals on a fault)
    }
    if (ok) {
        wt_runs++;
        atomic_fetch_add_explicit(&wt_n_armed, re - rb, memory_order_relaxed);
    } else if (!dead && !atomic_exchange(&g_wt_full, 1)) {  // (ENOMEM: out of map entries; anything else: no use retrying)
        rt_log("[plat] write tracking: mprotect failed (%s) at ~%d read-only runs: no more blocks watched\n",
                strerror(err), wt_runs);
    }
}

// Once the userfaultfd tracking is settled (ww_init; Android: ww_start_late): this way where that isn't on.
static void wt_decide(void) {
    const char *env = getenv("MHGU_WRITE_WATCH");
    if (g_ww == 1 || g_ww == -2 || getenv("MHGU_NO_WRITE_WATCH") || (env && !strcmp(env, "0"))) return;
    int mmc = 65530;
    FILE *f = fopen("/proc/sys/vm/max_map_count", "r");
    if (f) {
        if (fscanf(f, "%d", &mmc) != 1) mmc = 65530;
        fclose(f);
    }
    // (two map entries per read-only run at worst; 25000 left for the rest: the GPU driver maps every allocation)
    wt_max_runs = (mmc - 25000) / 2;
    long pg = sysconf(_SC_PAGESIZE);
    if (pg <= 0 || (uint64_t)pg > WT_BLOCK || !g_lo || (g_lo & (WT_BLOCK - 1)) || g_hi - g_lo > WT_BLOCKS * WT_BLOCK)
        rt_log("[plat] page write tracking (mprotect) off: page size %ld\n", pg);
    else if (wt_max_runs < 1024)
        rt_log("[plat] page write tracking (mprotect) off: vm.max_map_count %d\n", mmc);
    else {
        rt_log("[plat] page write tracking with mprotect (userfaultfd: %d): 16 KB blocks, up to %d read-only "
                        "runs (vm.max_map_count %d)\n", g_ww, wt_max_runs, mmc);
        atomic_store(&g_wt, 1);
    }
}

static void wt_unwatch(uint64_t rb, uint64_t re) {  // (busy, armed, idle: writable and untracked again)
    wt_rw(rb, re);
    for (uint64_t b = rb; b < re; b++) atomic_store(&wt_state[b], WT_UNTRACKED);
    atomic_fetch_add_explicit(&wt_n_idle, re - rb, memory_order_relaxed);
}

// Now and then (from a query): the armed blocks no query has covered for WT_IDLE unwatched, the read-only runs counted
// afresh (faults split them, arming joins them; in between each new run and each split counts one), and with
// MHGU_WRITE_TRACKING_STATS / MHGU_VK_STATS the counts in the log every 2 s.
static void wt_tick(uint64_t now) {
    static uint64_t next, next_log;
    static int stats = -1, said_dead;
    if (now < next) return;
    next = now + 250000000ull;
    if (stats < 0) stats = getenv("MHGU_WRITE_TRACKING_STATS") || getenv("MHGU_VK_STATS");
    atomic_store(&wt_splits, 0);  // (before the count: a split while it runs is counted twice at worst, never missed)
    unsigned char g = (unsigned char)(now >> 30);
    int runs = 0, armed = 0, hot = 0, dirty = 0;
    bool ro = false;
    uint64_t ub = 0, ue = 0;  // idle armed blocks claimed (busy) to be unwatched: [ub, ue)
    for (uint64_t b = wt_lo_b; b < wt_hi_b; b++) {
        unsigned char s = atomic_load_explicit(&wt_state[b], memory_order_relaxed), e = WT_ARMED;
        if (s == WT_ARMED && (unsigned char)(g - wt_seen[b]) > WT_IDLE &&
            atomic_compare_exchange_strong(&wt_state[b], &e, WT_BUSY)) {
            if (ue == ub) ub = b;
            ue = b + 1;
            s = WT_UNTRACKED;  // (counted as it will be)
        } else if (ue > ub) {
            wt_unwatch(ub, ue);
            ub = ue;
        }
        bool r = s == WT_ARMED || s == WT_BUSY;
        runs += r && !ro;
        ro = r;
        armed += s == WT_ARMED;
        hot += s == WT_HOT;
        dirty += s == WT_DIRTY;
    }
    if (ue > ub) wt_unwatch(ub, ue);
    wt_runs = runs;
    if (atomic_load(&g_wt_dead) && !said_dead) {
        said_dead = 1;
        rt_log("[plat] write tracking: out of map entries (vm.max_map_count) where a write needed its page: "
                        "stopped, every page counts as written from now on\n");
    }
    if (!stats || now < next_log) return;
    next_log = now + 2000000000ull;
    rt_log("[plat] 2s write tracking: %llu queries, %llu blocks armed, %llu write faults, %llu host writes, "
                    "%llu unwatched (idle) | %d armed in %d runs (budget %d), %d hot, %d dirty%s%s\n",
            (unsigned long long)atomic_exchange(&wt_n_query, 0), (unsigned long long)atomic_exchange(&wt_n_armed, 0),
            (unsigned long long)atomic_exchange(&wt_n_fault, 0), (unsigned long long)atomic_exchange(&wt_n_host, 0),
            (unsigned long long)atomic_exchange(&wt_n_idle, 0), armed, runs, wt_max_runs, hot, dirty,
            atomic_load(&g_wt_full) ? ", arming stopped (mprotect failed)" : "",
            atomic_load(&g_wt_dead) ? ", STOPPED" : "");
}

// plat_written_pages the mprotect way: what GetWriteWatch would report, in 4 KB pages, and what it reports armed.
static int written_mprotect(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {
    if (addr < g_lo || addr > g_hi || size > g_hi - addr || max <= 0) return -1;
    *page = PLAT_PAGE;
    pthread_mutex_lock(&wt_qlock);
    uint64_t now = plat_now_ns();
    wt_tick(now);
    uint64_t lo = addr & ~(PLAT_PAGE - 1), hi = (addr + size + PLAT_PAGE - 1) & ~(PLAT_PAGE - 1);
    int n = 0;
    if (!size || atomic_load(&g_wt_dead)) {  // (the tracking ended: all of it written)
        for (uint64_t p = lo; p < hi && n < max; p += PLAT_PAGE) pages[n++] = p;
        pthread_mutex_unlock(&wt_qlock);
        return n;
    }
    atomic_fetch_add_explicit(&wt_n_query, 1, memory_order_relaxed);
    uint16_t t = (uint16_t)(now >> 21);
    unsigned char g = (unsigned char)(now >> 30);
    uint64_t b0 = (lo - g_lo) / WT_BLOCK, b1 = (hi - g_lo + WT_BLOCK - 1) / WT_BLOCK;
    if (b0 < wt_lo_b) wt_lo_b = b0;
    if (b1 > wt_hi_b) wt_hi_b = b1;
    uint64_t rb = 0, re = 0;  // blocks claimed for arming (busy) and not read-only yet: [rb, re), one mprotect
    int rearmed = 0;          // hot blocks re-armed (WT_REARM_MAX)
    bool over = false;        // arming held back by the map budget
    for (uint64_t b = b0; b < b1; b++) {
        uint64_t base = g_lo + b * WT_BLOCK;
        unsigned in = base >= lo && base + WT_BLOCK <= hi ? WT_ALL : wt_in(base, lo, hi), rep = 0;
        unsigned char s = WT_UNTRACKED;
        bool arm = false;
        if (atomic_load(&g_chunk[(base - g_lo) / COMMIT_CHUNK]) == CHUNK_READY) {  // (else never backed: zeros, unwritten)
            wt_seen[b] = g;
            s = atomic_load(&wt_state[b]);
            switch (s) {
            case WT_ARMED:  // (only what was written before it was armed and no query has reported yet)
                rep = atomic_load(&wt_pend[b]) & in;
                if (rep) atomic_fetch_and(&wt_pend[b], (unsigned char)~rep);
                break;
            case WT_UNTRACKED:
                rep = in, arm = true;
                wt_strikes[b] = 0, wt_time[b] = t, wt_back[b] = 0;
                break;
            case WT_DIRTY: rep = in, arm = !wt_heat(b, t); break;
            case WT_HOT:  // (its time is up: watched again, and hot again at its next dirty query)
                rep = in;
                arm = (uint16_t)(t - wt_time[b]) >= wt_rearm_ticks(b) && rearmed < WT_REARM_MAX;
                break;
            default: rep = in; break;  // (busy, off: written, for all anyone knows)
            }
        }
        for (unsigned p = 0; p < WT_PAGES; p++)  // (a full array: the caller takes the whole range as written)
            if (rep >> p & 1 && n < max) pages[n++] = base + p * PLAT_PAGE;
        bool claim = false;
        if (arm && !atomic_load(&g_wt_full)) {
            if (re > rb || wt_runs + atomic_load_explicit(&wt_splits, memory_order_relaxed) < wt_max_runs) {
                unsigned char e = s;
                claim = atomic_compare_exchange_strong(&wt_state[b], &e, WT_BUSY);
            } else {
                over = true;
            }
        }
        if (claim && s == WT_HOT) rearmed++, wt_strikes[b] = WT_STRIKES - 1, wt_time[b] = t, wt_back[b] |= WT_AGAIN;
        if (claim) {
            if (re == rb) rb = b;
            re = b + 1;
        } else if (re > rb) {
            wt_arm(rb, re, lo, hi);
            rb = re;
        }
    }
    if (re > rb) wt_arm(rb, re, lo, hi);
    static bool said_over;
    if (over && !said_over) {  // (here: no block busy)
        said_over = true;
        rt_log("[plat] write tracking: budget of %d read-only runs (vm.max_map_count) reached: more blocks are "
                        "armed only as others are written or go idle\n", wt_max_runs);
    }
    pthread_mutex_unlock(&wt_qlock);
    return n;
}

void (*plat_touch_hook)(uint64_t guest_addr, int write);
static void fault_handler(int sig, siginfo_t *si, void *uc);

bool plat_reserve_guest(uint64_t base, uint64_t size) {
    void *p = mmap((void *)(uintptr_t)base, size, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
    if (p != (void *)(uintptr_t)base) return false;
    g_lo = base;
    g_hi = base + size;
#ifndef __ANDROID__
    ww_init();  // (Android: ww_start_late, in plat_init)
    wt_decide();
#endif
    struct sigaction sa = {0};
    sa.sa_sigaction = fault_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    return true;
}

void plat_commit(uint64_t addr, uint64_t size) {
    if (!size) return;
    uint64_t a = addr & ~(COMMIT_CHUNK - 1), e = (addr + size + COMMIT_CHUNK - 1) & ~(COMMIT_CHUNK - 1);
    for (uint64_t c = a; c < e && c < g_hi; c += COMMIT_CHUNK) lazy_commit(c);
    if (e > g_hi)
        rt_log("[plat] commit %llx+%llx past the guest window\n", (unsigned long long)addr,
                (unsigned long long)size);
    wt_disarm(addr, size);  // (mprotect tracking: the host writes there next, maybe through the kernel)
}

#ifdef HAVE_UFFD_WP
// (sync) plat_written_pages: the set bits, then those pages protected again and their bits cleared, under g_ww_lock.
static int written_sync(uint64_t addr, uint64_t size, uint64_t *pages, int max) {
    const uint64_t pg = g_pg;
    uint64_t a0 = addr & ~(pg - 1), e = (addr + size + pg - 1) & ~(pg - 1);
    if (e > g_hi) e = g_hi;
    plat_commit(a0, e - a0);  // (backed = registered: protectable)
    pthread_mutex_lock(&g_ww_lock);
    int n = 0;
    for (uint64_t p = a0; p < e && n < max; p += pg)
        if (dirty_get(p)) pages[n++] = p;
    bool all = n >= max;  // (more than fit: all of the range is protected again, the caller takes all)
    bool ok = true;
    for (uint64_t p = a0; p < e && ok;) {
        if (!all && !dirty_get(p)) { p += pg; continue; }
        // a run of written pages, within one chunk (kernels before 6.x protect inside one mapping only)
        uint64_t q = p + pg, cend = (p & ~(COMMIT_CHUNK - 1)) + COMMIT_CHUNK;
        while (q < e && q < cend && (all || dirty_get(q))) q += pg;
        struct uffdio_writeprotect wp = {.range = {.start = p, .len = q - p}, .mode = UFFDIO_WRITEPROTECT_MODE_WP};
        if (ioctl(g_uffd, UFFDIO_WRITEPROTECT, &wp)) ok = false;
        else for (uint64_t c = p; c < q; c += pg) dirty_clear(c);
        p = q;
    }
    pthread_mutex_unlock(&g_ww_lock);
    if (!ok) { g_ww = -8; return -1; }  // (bits still set where it failed: those pages stay "written")
    return n;
}
#endif

// The pages of [addr, addr + size) written since the last call over them, which protects them again (GetWriteWatch
// with WRITE_WATCH_FLAG_RESET). max or more: the caller takes the whole range as written. < 0: no tracking (g_ww),
// or part of the range isn't backed / registered (PM_SCAN_CHECK_WPASYNC refuses it): that caller checks contents.
int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {
    if (atomic_load(&g_wt) > 0) return written_mprotect(addr, size, pages, max, page);
#ifdef HAVE_UFFD_WP
    if (g_ww != 1) return g_ww;
    if (addr < g_lo || addr >= g_hi || size > g_hi - addr || max <= 0 || !size) return -1;
    if (g_ww_sync) {
        *page = g_pg;
        return written_sync(addr, size, pages, max);
    }
#endif
#ifdef HAVE_UFFD_ASYNC
    struct page_region reg[64];
    struct pm_scan_arg a = {.size = sizeof a, .flags = PM_SCAN_WP_MATCHING | PM_SCAN_CHECK_WPASYNC, .start = addr,
                            .end = addr + size, .vec = (uint64_t)(uintptr_t)reg, .vec_len = 64,
                            .max_pages = (uint64_t)max, .category_mask = PAGE_IS_WRITTEN, .return_mask = PAGE_IS_WRITTEN};
    const uint64_t pg = g_pg;  // (16 KB on some ARM kernels: the renderer then declines tracking)
    int n = 0;
    bool backed = false;
    for (;;) {
        long r = ioctl(g_pagemap, PAGEMAP_SCAN, &a);
        if (r < 0 && errno == EPERM && !backed) {  // (a chunk not backed yet, so not registered: back it, once)
            plat_commit(a.start, addr + size - a.start);
            backed = true;
            continue;
        }
        if (r < 0) return -1;
        for (long i = 0; i < r; i++)
            for (uint64_t p = reg[i].start; p < reg[i].end && n < max; p += pg) pages[n++] = p;
        if (n >= max || a.walk_end >= addr + size) break;
        a.start = a.walk_end, a.max_pages = (uint64_t)(max - n);  // (the regions filled up: go on from there)
    }
    if (n >= max) {  // (more than fit, some still unprotected: protect the whole range, the caller takes all)
        struct uffdio_writeprotect wp = {.range = {.start = addr, .len = size}, .mode = UFFDIO_WRITEPROTECT_MODE_WP};
        ioctl(g_uffd, UFFDIO_WRITEPROTECT, &wp);
    }
    *page = pg;
    return n;
#else
    (void)addr; (void)size; (void)pages; (void)max; (void)page;
    return g_ww < 0 ? g_ww : -1;  // no write watching here: the renderer compares contents
#endif
}

const char *plat_write_watch_mode(void) {
    if (atomic_load(&g_wt) > 0) {  // (with why userfaultfd isn't doing it: g_ww's codes, above)
        const char *why = g_ww == -3   ? "userfaultfd refused"
                        : g_ww == -4   ? "no userfaultfd write protection"
                        : g_ww == -5   ? "userfaultfd setup failed"
                        : g_ww == -6   ? "userfaultfd registration failed"
                        : g_ww == -7   ? "built without userfaultfd"
                        : g_ww == -8   ? "userfaultfd protection failed"
                        : g_ww == -9   ? "MHGU_WRITE_WATCH=mprotect"
                        : g_ww == -10  ? "Android: prefer mprotect"
                                       : "userfaultfd off";
        static char mode[96];
        snprintf(mode, sizeof mode, "mprotect, 16 KB blocks (%s, %d)", why, g_ww);
        return mode;
    }
#ifdef HAVE_UFFD_WP
    if (g_ww == 1)
        return !g_ww_sync ? "userfaultfd, asynchronous" : g_ww_populate ? "userfaultfd, synchronous, chunks backed whole"
                                                                        : "userfaultfd, synchronous";
#endif
    return "none";
}

uint64_t plat_write_watch_faults(void) {
    if (atomic_load(&g_wt) > 0) return atomic_load(&wt_faults_total);
#ifdef HAVE_UFFD_WP
    return atomic_load(&g_ww_faults);
#else
    return 0;
#endif
}

// pread for buffers that may be guest memory: an armed page there makes the kernel fail (EFAULT) or stop short where a
// store would just fault, so the range is disarmed first and again on EFAULT (a query may arm it meanwhile), and a short
// read goes on (only the end of the file stops it). Refused again and again: through a buffer of ours, whose copy into
// guest memory faults like any store - only into guest memory: anywhere else EFAULT is a bad pointer, the caller's.
ssize_t plat_pread(int fd, void *buf, size_t n, off_t off) {
    uint64_t a = (uint64_t)(uintptr_t)buf;
    bool guarded = atomic_load(&g_wt) > 0;
#ifdef HAVE_UFFD_WP
    guarded = guarded || g_ww_sync;
#endif
    if (!guarded || a >= g_hi || (a < g_lo && n <= g_lo - a)) return pread(fd, buf, n, off);
    size_t done = 0;
    for (int refused = 0; done < n;) {
        wt_disarm(a + done, n - done);
        ssize_t r = pread(fd, (char *)buf + done, n - done, off + (off_t)done);
        if (r > 0) { done += (size_t)r; refused = 0; continue; }
        if (r == 0) break;
        if (errno == EINTR) continue;
        if (errno != EFAULT) return done ? (ssize_t)done : -1;
        if (++refused < 8 && atomic_load(&g_wt)) continue;
        char tmp[4096];
        uint64_t d = a + done;
        size_t len = n - done < sizeof tmp ? n - done : sizeof tmp;
        if (d < g_lo || d >= g_hi) { errno = EFAULT; return done ? (ssize_t)done : -1; }
        if (len > g_hi - d) len = (size_t)(g_hi - d);  // (up to the window's end: past it, not ours)
        r = pread(fd, tmp, len, off + (off_t)done);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return done ? (ssize_t)done : r;
        memcpy((char *)buf + done, tmp, (size_t)r);
        done += (size_t)r;
        refused = 0;
    }
    return (ssize_t)done;
}

bool plat_committed(uint64_t addr, uint64_t *end) {
    if (!g_lo || addr < g_lo || addr >= g_hi) { *end = addr + PLAT_PAGE; return false; }
    uint64_t idx = (addr - g_lo) / COMMIT_CHUNK;
    if (atomic_load(&g_chunk[idx]) != CHUNK_READY) {
        *end = g_lo + (idx + 1) * COMMIT_CHUNK;
        return false;
    }
    uint64_t n = idx;
    while (n + 1 < MAX_CHUNKS && n - idx < 4096 && atomic_load(&g_chunk[n + 1]) == CHUNK_READY) n++;
    *end = g_lo + (n + 1) * COMMIT_CHUNK;
    return true;
}

int plat_protect(uint64_t addr, uint64_t size, int prot) {
    int p = prot == PLAT_PROT_NONE ? PROT_NONE : prot == PLAT_PROT_READ ? PROT_READ : PROT_READ | PROT_WRITE;
    if (addr >= g_lo && addr < g_hi) {
        plat_commit(addr, size);
        wt_forget(addr, size);  // (mprotect tracking: those blocks' protection is the caller's from now on)
    }
    return mprotect((void *)(uintptr_t)addr, size, p) == 0 ? 0 : -1;
}

