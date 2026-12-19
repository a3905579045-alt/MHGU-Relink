// Calls from interpreted code share the same hooks as calls from recompiled code.
#pragma once
#include "rt.h"

#ifdef MHGU_NO_INTERP_HOOK_ROUTING
#define INTERP_HOOK_BRANCH_PC 0
static inline bool interp_hook_dispatch(uint32_t next, int link, uint32_t from) {
    (void)next; (void)link; (void)from;
    return false;
}
#else
#define INTERP_HOOK_BRANCH_PC 1
bool fnhook_diverts(uint32_t addr, uint32_t from);
static inline bool interp_hook_dispatch(uint32_t next, int link, uint32_t from) {
    if (next >= HLE_BASE || !(__atomic_load_n(&g_fnhook[next >> 5], __ATOMIC_ACQUIRE) & (1u << ((next >> 2) & 7))) ||
        !fnhook_diverts(next, from)) return false;
    uint32_t end;
    return link || from >= HLE_BASE || dispatch_function_at(from, &end) != next;
}
#endif
