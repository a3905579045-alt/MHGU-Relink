// Real dispatch + ARM interpreter/JIT, using three tiny functions instead of any game code.
#include <stdlib.h>
#include "test_guest_pages.h"
#include "gamelib.h"
#include "interp.h"
#include "rt.h"

void dispatch_thread_init(Cpu *c);
void dispatch_thread_done(Cpu *c);

enum { TARGET = MAIN_BASE, CALLER = MAIN_BASE + 0x40, TAIL = MAIN_BASE + 0x80 };
static uint32_t original;
static int hooks, outers;

static void target_aot(Cpu *c) { FN_ENTER(TARGET); abort(); }
static void caller_aot(Cpu *c) { FN_ENTER(CALLER); abort(); }
static void tail_aot(Cpu *c) { FN_ENTER(TAIL); abort(); }
static void detour(Cpu *c) {
    ++hooks;
    assert(hooks < 100);  // A stub must not come through this same hook again.
    c->pc = original;
    rt_dispatch(c);
    c->r[0] += 10;
}
static void outer(Cpu *c) { ++outers; fnhook_call_next(c, TARGET); }
const GameLibTables *gamelib_tables(void) {
    static const uint32_t entries[] = {TARGET, CALLER, TAIL}, sdk = SDK_BASE, n = 3, one = 1;
    static const GuestFn funcs[] = {target_aot, caller_aot, tail_aot}, sdk_fn = NULL;
    static const GameLibTables t = {1, "test", entries, &sdk, funcs, &sdk_fn, &n, &one};
    return &t;
}

void plat_commit(uint64_t addr, uint64_t size) { test_guest_map((uint32_t)(addr - GUEST_BASE), (size_t)size); }
uint64_t plat_now_ns(void) { return 0; }
void plat_print_backtrace(void) {}
void plat_fatal_notice(void) {}
void rt_unwind_point(void) {}
uint32_t loader_find_symbol(const char *name) { (void)name; abort(); }
const char *plat_symbol(uint64_t pc, uint64_t *off) { (void)pc; (void)off; return NULL; }
void engine_modules_report(void) {}
int rt_blame_host(uint64_t pc) { (void)pc; return EXIT_CRASH_RECOMP; }
void plat_crash_handler_install(void) {}
int kernel_stack_callers(uint32_t sp, char *line, size_t size) { (void)sp; if (size) line[0] = 0; return 0; }
uint32_t kernel_current_thread_handle(void) { return 0; }
void rt_blame(int code) { (void)code; }
int rt_blamed(void) { return 0; }
int rt_blame_guest(uint32_t a, int code) { (void)a; return code; }
const char *rt_exit_meaning(int c) { (void)c; return "test fail"; }
Cpu *kernel_current_cpu(void) { return NULL; }
const char *loader_symbol_at(uint32_t addr, uint32_t *off) { (void)addr; *off = 0; return NULL; }
bool mods_jump_note(uint32_t pc, char *s, size_t n) { (void)pc; (void)s; (void)n; return false; }
bool mods_code_word(uint32_t pc, uint32_t *w) { (void)pc; (void)w; return false; }
bool kernel_mapped(uint64_t a, uint32_t n) { (void)a; (void)n; return true; }
uint32_t kernel_heap_size(void) { return 0; }
uint64_t rt_ticks(void) { return 0; }
void rt_svc(Cpu *c, uint32_t imm, uint32_t pc) { (void)c; (void)imm; (void)pc; abort(); }
void forge_guest_fault(uint32_t pc, uint32_t a, int n, int w, const char *why) {
    (void)pc; (void)a; (void)n; (void)w; (void)why; abort();
}

static uint32_t branch(uint32_t at, uint32_t to, uint32_t op) { return op | ((to - at - 8) >> 2 & 0xffffffu); }
static unsigned run(Cpu *c, uint32_t at) {
    c->r[0] = 3;
    c->r[14] = 0;
    c->pc = at;
    rt_dispatch(c);
    return c->r[0];
}

int main(void) {
    test_guest_map(MAIN_BASE, 4096);
    ST32(TARGET, 0xe2500001);    // subs r0, r0, #1
    ST32(TARGET + 4, branch(TARGET + 4, TARGET, 0x1a000000)); // bne to own entry
    ST32(TARGET + 8, 0xe12fff1e); // bx lr
    ST32(CALLER, 0xe1a0400e);    // mov r4, lr
    ST32(CALLER + 4, branch(CALLER + 4, TARGET, 0xeb000000)); // bl
    ST32(CALLER + 8, 0xe2800001); // add r0, r0, #1
    ST32(CALLER + 12, 0xe12fff14); // bx r4
    ST32(TAIL, branch(TAIL, TARGET, 0xea000000)); // b (other function's entry)
    dispatch_init();
    assert(dispatch_interpret(TARGET, TARGET + 12) == 1);
    assert(dispatch_interpret(CALLER, CALLER + 16) == 1);
    assert(dispatch_interpret(TAIL, TAIL + 4) == 1);
    original = fnhook_get(TARGET);
    assert(original);
    Cpu c = {0};
    dispatch_thread_init(&c);
    for (int i = 0; i < 3; ++i) assert(run(&c, CALLER) == 1); // warm direct branches before installing the hooks
    uint32_t hook = hle_register("test.detour", detour);
    fnhook_keep_entry(TARGET, LD32(TARGET), LD32(TARGET + 4));
    ST32(TARGET, 0xe51ff004);
    ST32(TARGET + 4, hook);
    assert(fnhook_set(TARGET, hook));
    assert(fnhook_set_outer(TARGET, hle_register("test.outer", outer)));
    assert(run(&c, TARGET) == 10 && hooks == 1 && outers == 1);
#ifdef MHGU_NO_INTERP_HOOK_ROUTING
    assert(run(&c, CALLER) == 1 && run(&c, TAIL) == 0 && hooks == 1);
#else
    for (int i = 0; i < 3; ++i) {
        assert(run(&c, CALLER) == 11 && run(&c, TAIL) == 10);
        assert(hooks == i * 2 + 3 && outers == hooks);
    }
#endif
    assert(run(&c, original) == 0); // preserved original stub bypasses both hooks
    dispatch_thread_done(&c);
    puts("PASS: interpreted BL/tail call routing, stub/original and loops to own entry");
}
