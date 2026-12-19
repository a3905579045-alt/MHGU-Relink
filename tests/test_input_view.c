// Run the input hook against a guest player record, with no game executable.
#include "rt.h"
#include <assert.h>

static uint8_t guest[0x2000];
#undef G2H
#define G2H(a) ((void *)(guest + (uint32_t)(a)))
#include "../runtime/hle/input_view.c"

static uint64_t now;
uint64_t plat_now_ns(void) { return now; }
uint32_t hle_register(const char *name, HostFn fn) { (void)name; (void)fn; assert(false); return 0; }
bool fnhook_set_outer(uint32_t a, uint32_t h) { (void)a; (void)h; assert(false); return false; }
void fnhook_call_next(Cpu *c, uint32_t a) { (void)c; (void)a; assert(false); }
void guest_call(Cpu *c, uint32_t a) { (void)c; (void)a; assert(false); }
void input_act_latch(ActSnap *out) { (void)out; assert(false); }

int main(void) {
    const uint32_t pl = 0x100, dash = 0x40, aim = ACT_VBIT_WEAPON_R, other = 1;
    uint32_t held = aim | other;
    g_on = g_split = true;
    g_weapon_pub = CLS_PROWLER;
    assert(input_view_weapon_held(pl, held) == held); // Leave remote pads alone.
    ST8(pl + PL_LOCAL_FLAG, 1);
    assert(input_view_weapon_held(pl, held) == (dash | other));
    assert(input_view_weapon_held(pl, dash | other) == other); // Dash alone doesn't aim.
    g_kc_real = 0x800;
    assert(input_view_weapon_held(pl, held) == (0x800 | other));
    g_weapon_pub = 0;
    assert(input_view_weapon_held(pl, held) == held); // Hunter is sheathed.
    ST8(pl + PL_DRAWN, 1);
    assert(input_view_weapon_held(pl, held) == (0x800 | other));
    g_split = false;
    assert(input_view_weapon_held(pl, held) == held);

    g_snap.hold[0] = 1ull << ACT_CAM_LEFT | 1ull << ACT_DODGE;
    g_snap.pulse[0] = 1ull << ACT_CAM_DOWN;
    assert(input_view_camera_keys() == 9);
    g_hunt_menu_ns = 1;
    now = g_hunt_menu_ns + HUNT_MENU_STALE_NS + 1;
    assert(input_view_camera_keys() == 0);
    g_hunt_menu_ns = 0;
    g_on = false;
    assert(input_view_camera_keys() == 0);
    puts("input view: Prowler hold timer, R/ZR roles and camera keys OK");
}
