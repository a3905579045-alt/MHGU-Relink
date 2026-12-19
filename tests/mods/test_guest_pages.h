#pragma once
#include <assert.h>
#include <stdint.h>
#include "cpu.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

static void test_guest_map(uint32_t addr, size_t size) {
#ifdef _WIN32
    void *p = VirtualAlloc(G2H(addr), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *p = mmap(G2H(addr), size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#endif
    assert(p == G2H(addr));
}
