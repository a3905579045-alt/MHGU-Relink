#pragma once
#include <stdint.h>

static inline void camera_key_delta(unsigned keys, float speed, float seconds, float *yaw, float *pitch) {
    float step = speed * seconds;
    *yaw = (!!(keys & 1u) - !!(keys & 2u)) * step;
    *pitch = (!!(keys & 4u) - !!(keys & 8u)) * step * 0.375f;  // match the stock stick's lower vertical speed
}

static inline int camera_angle_delta(uint32_t before, uint32_t after) {
    return (int16_t)(uint16_t)(after - before);
}
