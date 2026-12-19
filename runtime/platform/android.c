// Android host layer (runtime/platform.h): linux.c adapted to bionic on arm64.
//
// - The app's files live in MHGU_HOME (the activity sets it: the app's external files folder); plat_exe_path
//   answers a path inside it, so everything the runtime keeps "beside the executable" (data/, mods/, cache/,
//   pipelines.list, log.txt) lands there. The game code library comes from MHGU_GAME_LIB (the APK's lib folder).
// - Faults: arm64's ucontext (pc, sp, x30; the ESR record tells writes from reads).
// - No execinfo: backtraces through the unwinder. The log is also mirrored to logcat (tag MHGU).
//
// The guest window is reserved PROT_NONE up front and pages are backed on their first touch by the SIGSEGV handler
// below (64 KB at a time), exactly as windows.c does with MEM_RESERVE + MEM_COMMIT.
//
// Differences from Windows worth knowing:
// - No GetWriteWatch: plat_written_pages() makes the pages it is asked about read-only and the fault handler notes the
//   writes ("page write tracking" below). The kernel can't take those faults: a read() into a watched page fails with
//   EFAULT, so file reads into guest memory go through plat_pread and host writes are announced with plat_commit.
// - Signal handlers are process-wide, so one SIGSEGV handler does both jobs: back a guest page, or report the fault.
//   It is installed by plat_reserve_guest(), i.e. from main.c's constructor, before any guest code can run.
// - No console to keep or free: with stderr not a terminal nobody is watching, so the log goes to log.txt.
#define _GNU_SOURCE
#include "../log.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <android/api-level.h>
#include <android/log.h>
#include <jni.h>
#include <sys/system_properties.h>
#include <SDL3/SDL_messagebox.h>
#include "../settings_locale.h"
#include <unwind.h>
#include <pthread.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>

bool plat_plain_entry(const char *path, bool dir) {
    struct stat st;
    return lstat(path, &st) == 0 && (dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode));
}
#include <sys/ucontext.h>
#include <asm/sigcontext.h>
#include <time.h>
#include <unistd.h>

#include "../android_files.h"
#include "../platform.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#include "linux_guest.inc"

// ---- time
uint64_t plat_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void plat_sleep_until_ns(uint64_t t) {
    // A 1 us timer slack (50 us by default) ends the sleep close to t, so the spin at the end can be short: spinning
    // keeps a big core awake, which costs battery and thermal headroom on a phone.
    static __thread bool slack_set;
    if (!slack_set) { prctl(PR_SET_TIMERSLACK, 1UL, 0, 0, 0); slack_set = true; }
    for (;;) {
        uint64_t now = plat_now_ns();
        if (now >= t) return;
        uint64_t left = t - now;
        if (left < 50000) { sched_yield(); continue; }  // (the last bit: spinning beats a syscall)
        // Asleep until 50 us before t (an absolute time on plat_now_ns's clock). (It was given the time left as if it
        // were absolute: long past, so it returned at once and every sleep was a busy loop of syscalls.)
        uint64_t wake = t - 50000;
        struct timespec due = {(time_t)(wake / 1000000000ull), (long)(wake % 1000000000ull)};
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &due, NULL);  // (EINTR: the loop re-reads the clock)
    }
}

// ---- process
void plat_init(void) {
    // send() on a dropped Local Play connection gives EPIPE here instead of killing the process: Windows reports
    // WSAEPIPE to the caller, which is what nn::socket expects.
    signal(SIGPIPE, SIG_IGN);
#ifdef HAVE_UFFD_WP
    ww_start_late();
#endif
    wt_decide();
}

unsigned long plat_process_id(void) { return (unsigned long)getpid(); }
bool plat_wait_process(unsigned long pid) {
    struct timespec pause = {0, 10000000};
    for (int i = 0; i < 3000; ++i) {
        if (kill((pid_t)pid, 0) < 0) return errno == ESRCH;
        nanosleep(&pause, NULL);
    }
    return false;
}

bool plat_exe_path(char *buf, size_t size) {
    const char *home = getenv("MHGU_HOME");
    if (!home || !*home) return false;
    return snprintf(buf, size, "%s/mhgu-relink", home) < (int)size;
}

// ------------------------------------------------------------------ the app's files folder
// The app's own folder (Android/data/<package>/files): always there, and where files-folder.txt says which folder the
// app's files are in when the player chose one (android/app: FilesFolder.java reads it too). MHGU_HOME is set by
// runtime/main.c before this (android_env), from SDL's external storage path.
static const char *app_folder(void) {
    static char dir[1024];
    if (!dir[0]) {
        const char *home = getenv("MHGU_HOME");
        snprintf(dir, sizeof dir, "%s", home && *home ? home : ".");
    }
    return dir;
}

static char chosen_note[1200];  // (a chosen files folder that can't be used now: why, for the log and the settings)
static char home_dir[1024];     // (android_home's answer, once worked out)

// The files folder: the one chosen (files-folder.txt) while the app can write to it ("All files access"), else the
// app's own.
const char *android_home(void) {
    if (home_dir[0]) return home_dir;
    snprintf(home_dir, sizeof home_dir, "%s", app_folder());
    chosen_note[0] = 0;
    char ptr[1100], line[1024] = "";
    snprintf(ptr, sizeof ptr, "%s/files-folder.txt", app_folder());
    FILE *f = fopen(ptr, "r");
    if (f) {
        if (!fgets(line, sizeof line, f)) line[0] = 0;
        fclose(f);
        line[strcspn(line, "\r\n")] = 0;
    }
    if (line[0] == '/') {  // (not made here if it's missing: moved or deleted, an empty one would pass for it)
        struct stat st;
        int err = 0;
        if (access(line, W_OK | X_OK) != 0) err = errno;
        else if (stat(line, &st) != 0) err = errno;
        else if (!S_ISDIR(st.st_mode)) err = ENOTDIR;
        if (!err) snprintf(home_dir, sizeof home_dir, "%s", line);
        else snprintf(chosen_note, sizeof chosen_note, "The app's files folder, %s, can't be used now (%s): \"All files access\" "
                      "turned off, the folder moved or deleted, or its drive or SD card gone?", line, strerror(err));
    }
    return home_dir;
}

// For the settings' Android tab: the files folder chosen ("" the app's own), and why it isn't used if it isn't
const char *android_files_folder(void) { return strcmp(android_home(), app_folder()) ? android_home() : ""; }
const char *android_files_folder_problem(void) { return chosen_note; }

// Started on its own: run in the executable's folder (MHGU_HOME: in that folder instead); with nobody watching stderr (a launcher, a .desktop entry, `&`)
// the log goes to log.txt and plat_fatal_notice then points the player at it.
static bool g_own_log;

static void *log_tee(void *arg) {
    struct { int fd; FILE *log; } *t = arg;
    char buf[4096], line[4096];
    size_t n = 0;
    for (;;) {
        ssize_t r = read(t->fd, buf, sizeof buf);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; break; }
        fwrite(buf, 1, (size_t)r, t->log);
        fflush(t->log);
        for (ssize_t i = 0; i < r; i++) {
            if (buf[i] == '\n' || n == sizeof line - 1) {
                line[n] = 0;
                __android_log_write(ANDROID_LOG_INFO, "MHGU", line);
                n = 0;
                if (buf[i] == '\n') continue;
            }
            line[n++] = buf[i];
        }
    }
    return NULL;
}

void plat_standalone(void) {
    char exe[PATH_MAX];
    const char *app = app_folder();  // (worked out before MHGU_HOME follows the files folder below)
    const char *own = getenv("MHGU_HOME");
    const char *home = own && *own ? android_home() : NULL;  // (files-folder.txt: the player's choice, or the app's own)
    if (home) {
        mkdir(home, 0755);
        if (chdir(home) != 0) { /* the folder we are in will do */ }
        // The files folder from now on: plat_exe_path (and the settings beside it), the log, and the save
        setenv("MHGU_HOME", home, 1);
        setenv("XDG_DATA_HOME", home, 1);
        // The game files stay where they are. A chosen files folder without data/ of its own uses the app's own (unless
        // a game folder of the player's is set already: runtime/main.c read game_folder.txt before this).
        if (!getenv("MHGU_DATA_DIR") && strcmp(home, app) != 0) {
            char mine[1200], theirs[1200];
            snprintf(mine, sizeof mine, "%s/data/exefs/main", app);
            snprintf(theirs, sizeof theirs, "%s/data/exefs/main", home);
            if (access(mine, R_OK) == 0 && access(theirs, R_OK) != 0) {
                char data[1100];
                snprintf(data, sizeof data, "%s/data", app);
                setenv("MHGU_DATA_DIR", data, 1);
            }
        }
    } else if (plat_exe_path(exe, sizeof exe)) {
        char *s = strrchr(exe, '/');
        if (s) { *s = 0; if (chdir(exe) != 0) { /* the folder we are in will do */ } }
    }
    // log.txt in the home folder, and every line to logcat as well (adb logcat -s MHGU): stderr goes to a pipe a
    // thread reads, writing each line to both.
    int fds[2];
    rename("log.txt", "log_prev.txt");  // (kept: after a crash the share screen sends both)
    FILE *log = fopen("log.txt", "w");
    if (log && pipe(fds) == 0) {
        setvbuf(log, NULL, _IOLBF, 0);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        static struct { int fd; FILE *log; } tee;
        tee.fd = fds[0], tee.log = log;
        pthread_t th;
        pthread_create(&th, NULL, log_tee, &tee);
        pthread_detach(th);
        setvbuf(stderr, NULL, _IONBF, 0);
        g_own_log = true;
    } else if (log) {
        fclose(log);
        if (freopen("log.txt", "w", stderr)) { setvbuf(stderr, NULL, _IONBF, 0); g_own_log = true; }
    }
}

// $XDG_DATA_HOME/MHGURecomp, else ~/.local/share/MHGURecomp (docs/DEVELOPMENT.md, runtime/platform.h).
static bool mkdir_p(const char *path) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *s = buf + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        if (mkdir(buf, 0777) != 0 && errno != EEXIST) return false;
        *s = '/';
    }
    return mkdir(buf, 0777) == 0 || errno == EEXIST;
}

bool plat_user_dir(char *buf, size_t size) {
    const char *base = getenv("XDG_DATA_HOME");
    char fallback[PATH_MAX];
    if (!base || !*base) {
        const char *home = getenv("HOME");
        if (!home || !*home) return false;
        snprintf(fallback, sizeof fallback, "%s/.local/share", home);
        base = fallback;
    }
    char dir[PATH_MAX];
    if (snprintf(dir, sizeof dir, "%s/MHGURecomp", base) >= (int)sizeof dir) return false;
    if (!mkdir_p(dir)) return false;
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    snprintf(buf, size, "%s", dir);
    return true;
}

static int count_files(const char *dir, int depth) {
    DIR *dd = depth > 32 ? NULL : opendir(dir);
    if (!dd) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(dd))) {
        if (e->d_name[0] == '.') continue;
        char sub[PATH_MAX];
        if (snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name) >= (int)sizeof sub) continue;
        int type = e->d_type;
        if (type == DT_UNKNOWN || type == DT_LNK) {  // (file systems without types; links: what they point at)
            struct stat st;
            type = stat(sub, &st) != 0 ? DT_UNKNOWN : S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_UNKNOWN;
        }
        if (type == DT_DIR) n += count_files(sub, depth + 1);
        else if (type == DT_REG) n++;
    }
    closedir(dd);
    return n;
}
int plat_count_files(const char *dir) { return count_files(dir, 0); }

void plat_error_box(const char *msg) {
    rt_log("\n*** %s\n", msg);
    __android_log_write(ANDROID_LOG_ERROR, "MHGU", msg);
    // SDL's message box (an Android dialog over the activity), looked up at run time: the platform layer does not link
    // to SDL. In the game's window colours: wine-dark, cream text, a bronze button.
    typedef bool (*Box)(const SDL_MessageBoxData *, int *);
    Box box = (Box)dlsym(RTLD_DEFAULT, "SDL_ShowMessageBox");
    if (!box) return;
    static const SDL_MessageBoxColorScheme look = {{{38, 18, 14}, {240, 228, 200}, {196, 150, 70}, {62, 38, 22}, {112, 76, 28}}};
    const SDL_MessageBoxButtonData ok = {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "OK"};
    const SDL_MessageBoxData data = {SDL_MESSAGEBOX_ERROR, NULL, "MHGU", msg, 1, &ok, &look};
    int pressed;
    box(&data, &pressed);
}

// The game's error screen, in a process of its own (LogShareActivity): this one is about to end, and sharing the log
// must outlive it. SDL looked up at run time, as in plat_error_box.
static bool crash_screen(void) {
    int config_language(void);
    typedef void *(*Get)(void);
    Get get_env = (Get)dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"), get_act = (Get)dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity");
    JNIEnv *env = get_env ? (JNIEnv *)get_env() : NULL;
    jobject act = env && get_act ? (jobject)get_act() : NULL;
    if (!act) return false;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = cls ? (*env)->GetStaticMethodID(env, cls, "crashReport", "(I)V") : NULL;
    if (m) (*env)->CallStaticVoidMethod(env, cls, m, (jint)config_language());
    bool ok = m && !(*env)->ExceptionCheck(env);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (cls) (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return ok;
}

void plat_fatal_notice(void) {
    int config_language(void);
    if (!g_own_log) return;
    char msg[1400];
    snprintf(msg, sizeof msg, settings_text(config_language(), "The game stopped because of an error. The details are in "
             "log.txt, in %s."), android_home());
    if (crash_screen()) {
        rt_log("\n*** %s\n", msg);
        usleep(300000);  // (the log's last lines on their way to the file: stderr is a pipe, log_tee)
        return;
    }
    plat_error_box(msg);
}

// Which phone, for a log someone else reads (not everyone who sends one knows its chip)
void plat_log_device(void) {
    char maker[PROP_VALUE_MAX] = "", model[PROP_VALUE_MAX] = "", soc[PROP_VALUE_MAX] = "", hw[PROP_VALUE_MAX] = "", ver[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.manufacturer", maker);
    __system_property_get("ro.product.model", model);
    __system_property_get("ro.soc.model", soc);
    __system_property_get("ro.hardware", hw);
    __system_property_get("ro.build.version.release", ver);
    extern bool gamelib_cpu_lse(void);
    rt_log("[device] %s %s, Android %s (API %d), chip %s (%s), %ld CPUs, %lld MB, LSE atomics %s\n", maker, model, ver,
            android_get_device_api_level(), soc[0] ? soc : "?", hw, sysconf(_SC_NPROCESSORS_CONF),
            (long long)sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE) >> 20, gamelib_cpu_lse() ? "yes" : "no");
}

// ---- diagnostics
const char *plat_symbol(uint64_t pc, uint64_t *offset) {
    static __thread char name[PATH_MAX], exe[PATH_MAX];
    Dl_info di;
    if (!dladdr((void *)(uintptr_t)pc, &di) || !di.dli_fname) return NULL;
    if (!exe[0] && !plat_exe_path(exe, sizeof exe)) snprintf(exe, sizeof exe, "-");
    if (!strcmp(di.dli_fname, exe)) return NULL;  // (the caller prints "mhgu-relink+<off>" for the executable itself)
    const char *slash = strrchr(di.dli_fname, '/');
    snprintf(name, sizeof name, "%s", slash ? slash + 1 : di.dli_fname);
    if (offset) *offset = pc - (uint64_t)(uintptr_t)di.dli_fbase;
    return name;
}

const char *rt_host_fn_name(uint64_t pc, uint64_t *offset);  // runtime/dispatch.c

typedef struct { void **bt; int n, max; } BtState;
static _Unwind_Reason_Code bt_step(struct _Unwind_Context *ctx, void *arg) {
    BtState *s = arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && s->n < s->max) s->bt[s->n++] = (void *)pc;
    return s->n < s->max ? _URC_NO_REASON : _URC_END_OF_STACK;
}

void plat_print_backtrace(void) {
    void *bt[64];
    BtState st = {bt, 0, 64};
    _Unwind_Backtrace(bt_step, &st);
    int n = st.n;
    Dl_info self;
    uint64_t exe = dladdr((void *)(uintptr_t)&plat_print_backtrace, &self) ? (uint64_t)(uintptr_t)self.dli_fbase : 0;
    for (int i = 0; i < n; i++) {
        uint64_t pc = (uint64_t)(uintptr_t)bt[i], off = 0;
        const char *s = rt_host_fn_name(pc, &off);
        if (!s) s = plat_symbol(pc, &off);
        if (s) rt_log("  #%-2d %016llx %s+%llx\n", i, (unsigned long long)pc, s, (unsigned long long)off);
        else rt_log("  #%-2d %016llx mhgu-relink+%llx\n", i, (unsigned long long)pc,
                     (unsigned long long)(exe ? pc - exe : 0));
    }
}

static const char *sig_name(int sig) {
    switch (sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS: return "SIGBUS";
    case SIGFPE: return "SIGFPE";
    case SIGILL: return "SIGILL";
    default: return "signal";
    }
}

// 1 write, 0 read, -1 unknown
#if defined(__aarch64__)
// (the ESR record the kernel puts in the signal frame: data abort, WnR is bit 6)
static int fault_is_write(ucontext_t *ctx) {
    struct _aarch64_ctx *h = (struct _aarch64_ctx *)(void *)ctx->uc_mcontext.__reserved;
    for (int i = 0; i < 64 && h->magic; i++) {
        if (h->magic == ESR_MAGIC) return (((struct esr_context *)h)->esr >> 6) & 1;
        if (!h->size) break;
        h = (struct _aarch64_ctx *)((char *)h + h->size);
    }
    return -1;
}
#define FAULT_PC(ctx) ((uint64_t)(ctx)->uc_mcontext.pc)
#define FAULT_LR(ctx) ((uint64_t)(ctx)->uc_mcontext.regs[30])
#else  // x86_64 (the emulator)
static int fault_is_write(ucontext_t *ctx) { return (ctx->uc_mcontext.gregs[REG_ERR] & 2) != 0; }
#define FAULT_PC(ctx) ((uint64_t)(ctx)->uc_mcontext.gregs[REG_RIP])
static uint64_t fault_lr(ucontext_t *ctx) {
    uint64_t sp = (uint64_t)ctx->uc_mcontext.gregs[REG_RSP], end = 0;
    return plat_committed(sp, &end) && end - sp >= 8 ? *(const uint64_t *)(uintptr_t)sp : 0;
}
#define FAULT_LR(ctx) fault_lr(ctx)
#endif

static void fault_handler(int sig, siginfo_t *si, void *uc) {
    ucontext_t *ctx = (ucontext_t *)uc;
    uint64_t fa = si && si->si_addr ? (uint64_t)(uintptr_t)si->si_addr : 0;
    int saved_errno = errno;  // (the interrupted code may be between a call and its errno check)
    // A write to a block the renderer watches. Before lazy_commit: that one resumes any fault in a backed chunk, and a
    // read-only page would fault again forever.
    if (sig == SIGSEGV && wt_fault(fa)) { errno = saved_errno; return; }
    if ((sig == SIGSEGV || sig == SIGBUS) && !wt_protected(fa) && lazy_commit(fa)) {  // (a guest page first touched: back it, resume)
        if (plat_touch_hook) plat_touch_hook(fa - g_lo, fault_is_write(ctx));
        errno = saved_errno;
        return;
    }
    uint64_t pc = FAULT_PC(ctx);
    uint64_t lr = FAULT_LR(ctx);
    char what[80];
    snprintf(what, sizeof what, "%s (code %d, addr %llx)", sig_name(sig), si ? si->si_code : 0,
             (unsigned long long)fa);
    rt_fault_report(what, fa, pc, lr);
    _exit(139);  // (rt_fault_report does not return)
}

void plat_crash_handler_install(void) {
    // A guard page under an exhausted stack faults with no room left to run a handler, so run it on its own stack.
    // Signal stacks are per thread: this covers the calling thread, guest threads keep theirs.
    // Signal stacks are per thread, and guest threads fault into fresh pages all the time: each gets its own (bionic's
    // default one is small for the fault report).
    static __thread void *altstack;
    stack_t old;
    if (!altstack && sigaltstack(NULL, &old) == 0 && !(old.ss_flags & SS_ONSTACK)) {
        size_t size = 256 * 1024;
        void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) {
            stack_t ss = {.ss_sp = p, .ss_size = size};
            if (sigaltstack(&ss, NULL) == 0) altstack = p;
            else munmap(p, size);
        }
    }
    struct sigaction sa = {0};
    sa.sa_sigaction = fault_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
}

#include <fcntl.h>
#include <sys/file.h>
bool plat_lock_file(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return true;
    if (!flock(fd, LOCK_EX | LOCK_NB)) return true;  // (fd stays open: the lock goes with the process)
    int e = errno;
    close(fd);
    return e != EWOULDBLOCK;
}

bool plat_memory_status(uint64_t *ram, uint64_t *ram_free, uint64_t *commit_free) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return false;
    unsigned long long total = 0, avail = 0, swap = 0, v;
    char l[128];
    while (fgets(l, sizeof l, f)) {
        if (sscanf(l, "MemTotal: %llu", &v) == 1) total = v;
        else if (sscanf(l, "MemAvailable: %llu", &v) == 1) avail = v;
        else if (sscanf(l, "SwapFree: %llu", &v) == 1) swap = v;
    }
    fclose(f);
    *ram = total << 10, *ram_free = avail << 10, *commit_free = (avail + swap) << 10;
    return total != 0;
}

const char *plat_utf8_path(const char *path, char *buf, size_t size) {
    snprintf(buf, size, "%s", path);
    return buf;
}
