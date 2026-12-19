// Test the actual lookup hook with a stub GU 1.4.0 selector and guest calls, not a game save.
#include "rt.h"
#include <assert.h>

_Alignas(16) static uint8_t guest[0x2330000];
#undef G2H
#define G2H(a) ((void *)(guest + (uint32_t)(a)))
#include "../runtime/hle/villagehub.c"

static const uint32_t select_at = 0x1000, list_at = 0x2000, resource = 0x5000;
static bool enabled = true, allowed = true, unlocked = true, list_done = true, visible = true;
static uint32_t filter_type, loads, released;

int config_live_village_in_hub(void) { return enabled; }
uint64_t plat_now_ns(void) { return 0; }
void plat_sleep_until_ns(uint64_t until) { (void)until; assert(false); }
uint32_t hle_alloc(uint32_t n) { (void)n; return 0x4000; }
uint32_t hle_register(const char *name, HostFn fn) { (void)name; (void)fn; return 1; }
bool fnhook_set(uint32_t fn, uint32_t hook) { (void)fn; (void)hook; return true; }
void input_get(uint64_t *buttons, int32_t sticks[4]) { *buttons = 0; memset(sticks, 0, 4 * sizeof *sticks); }

void guest_call(Cpu *c, uint32_t fn) {
    switch (fn) {
    case FN_LIST_DONE: c->r[0] = list_done; break;
    case FN_QUEST_UNLOCKED: c->r[0] = unlocked; break;
    case FN_RES_RELEASE: assert(c->r[0] == resource); ++released; break;
    case 0x500: assert(c->r[1] == DTI_QUESTDATA); ++loads; c->r[0] = resource; break;
    default: assert(false);
    }
}

static uint32_t lookup(uint32_t q) {
    Cpu c = {0};
    c.r[0] = select_at;
    c.r[1] = q;
    quest_lookup(&c);
    return c.r[0];
}

void fnhook_call_original(Cpu *c, uint32_t fn) {
    switch (fn) {
    case FN_CATEGORY_BUILD:
        assert(category_depth && !lookup(c->r[1]));
        break;
    case FN_QUEST_FILTER:
        filter_type = c->r[2];
        c->r[0] = allowed;
        break;
    case FN_QUEST_LOOKUP:
        c->r[0] = visible && LD32(select_at + SEL_COUNT) ? resource : 0;
        break;
    default: assert(false);
    }
}

int main(void) {
    ST32(G_GAMECONTROL, 0x800);
    ST32(G_RESOURCES, 0x900);
    ST32(0x900, 0xa00);
    ST32(0xa30, 0x500);
    ST32(select_at + SEL_LIST, list_at);
    g_path = hle_alloc(64);
    ST8(0x800 + GC_AREA_TYPE, AREA_HUB);
    allowed = false;
    assert(!lookup(12101) && filter_type == AREA_HUB && !loads);
    allowed = true;
    unlocked = false;
    assert(!lookup(101) && filter_type == AREA_VILLAGE && !loads);
    unlocked = true;
    Cpu c = {0}; c.r[0] = select_at; c.r[1] = 101;
    category_build(&c);
    assert(!category_depth && !loads);
    list_done = false;
    assert(!lookup(101) && !loads);
    list_done = true;
    enabled = false;
    assert(!lookup(101) && !loads);
    enabled = true;
    assert(lookup(101) == resource && loads == 1 && LD32(list_at) == resource && LD32(select_at + SEL_COUNT) == 1);
    assert(lookup(101) == resource && loads == 1); // Reuse the original lookup result.
    visible = false;
    assert(!lookup(101) && loads == 2 && released == 1 && LD32(select_at + SEL_COUNT) == 1);
    ST8(0x800 + GC_AREA_TYPE, AREA_PUB);
    assert(!lookup(12101) && filter_type == AREA_PUB);
    puts("village hub: own counter rules, unlock check, category guard, job wait and duplicate release OK");
}
