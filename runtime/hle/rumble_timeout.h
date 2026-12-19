#pragma once
#include <stdint.h>

// The game normally refreshes its mixer every 5 ms. A missing zero must not renew either the pad or phone rumble.
static inline uint32_t rumble_recent(uint64_t sample, uint32_t now_ms) {
    return now_ms - (uint32_t)(sample >> 32) < 250 ? (uint32_t)sample : 0;
}
