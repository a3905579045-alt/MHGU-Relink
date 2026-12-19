// Real recorder with tiny synthetic buffers; verify both guest and host record chains.
#include "test_guest_pages.h"
#include "../../runtime/nvn/cmdbuf.c"

enum { OBJ = MAIN_BASE, POOL = MAIN_BASE + 0x100, MEM = MAIN_BASE + 0x200 };
#define SMALL (sizeof(CmdRec) * 3 + 8)
static int callbacks;
static bool supply;
static void add(Cpu *c, unsigned off) {
    nvn_impl_nvnCommandBufferAddCommandMemory(c, &(NvnArgs){.x = {OBJ, POOL, off, SMALL}});
}
void guest_call(Cpu *c, uint32_t addr) {
    assert(addr == 1 && c->r[0] == OBJ && c->r[1] == 0 && c->r[2] > sizeof(CmdRec));
    ++callbacks;
    if (supply) add(c, 512);
}
void rt_fatal_trace(void) { exit(77); }

static uint64_t finish(Cpu *c, NvnArgs *args) {
    nvn_impl_nvnCommandBufferEndRecording(c, args);
    return (uint64_t)c->r[1] << 32 | c->r[0];
}
static unsigned draw_count(uint64_t at) {
    unsigned count = 0;
    for (int guard = 0; guard < 12; ++guard) {
        CmdRec *r = nvn_cmd_at(at);
        assert(r && r->size >= sizeof *r);
        if (r->op == CMD_END) return count;
        if (r->op == CMD_JUMP) { at = r->x[0]; continue; }
        if (r->op == CMD_DRAW_ARRAYS) ++count;
        at += r->size;
    }
    abort();
}

int main(int argc, char **argv) {
    (void)argv;
    test_guest_map(MAIN_BASE, 4096);
    Cpu c = {0};
    NvnPool pool = {.storage = MEM, .size = 2048};
    SET_HOST(POOL, &pool);
    NvnArgs args = {.x = {OBJ}};
    nvn_impl_nvnCommandBufferInitialize(&c, &args);
    NvnCmdBuf *cb = cb_of(OBJ);
    cb->callback = 1;
    add(&c, 0);
    nvn_impl_nvnCommandBufferBeginRecording(&c, &args);
    rec(&c, cb, CMD_DRAW_ARRAYS, 0);
    supply = argc == 1;
    assert(draw_count(finish(&c, &args)) == 1);
    assert(callbacks == 1 && !(cb->mem >> 32)); // guest callback always wins when it provides memory
    add(&c, 0);
    supply = false;
    callbacks = 0;
    nvn_impl_nvnCommandBufferBeginRecording(&c, &args);
    rec(&c, cb, CMD_DRAW_ARRAYS, 0);
    rec(&c, cb, CMD_DRAW_ARRAYS, 0); // goes to the bounded extra chunk (or original fatal path when disabled)
#ifndef MHGU_NO_NVNCMD_OVERFLOW
    assert(callbacks == 2 && cb->mem >> 32 && nvn_cmd_at(MEM + 2 * sizeof(CmdRec))->op == CMD_JUMP);
    uint64_t extra = cb->mem, first = finish(&c, &args);
    assert(first == MEM && draw_count(first) == 2);
    nvn_impl_nvnCommandBufferBeginRecording(&c, &args);
    uint64_t second = finish(&c, &args);
    assert(second >> 32 && draw_count(second) == 0 && draw_count(first) == 2);
    assert(!nvn_cmd_overflow(cb, 80) && !nvn_cmd_at(extra + CMD_EXTRA_SIZE) && !nvn_cmd_at(9ull << 32));
    add(&c, 0);
    assert(!nvn_cmd_overflow(cb, CMD_EXTRA_SIZE));
    assert(nvn_cmd_overflow(cb, 80) == extra);
    nvn_impl_nvnCommandBufferFinalize(&c, &args);
    assert(!nvn_cmd_at(extra));
    puts("PASS: NVN overflow across recordings, guest callback priority, cap, reset and release");
#endif
}
