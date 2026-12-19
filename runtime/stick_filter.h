#pragma once
#include <math.h>

// The game already ignores a round ~39% tilt; restore that threshold after applying the user's dead zone.
static inline void stick_filter(int *x, int *y, int percent) {
    const float full = 32767.0f, native_min = 0.395f;
    const float m = hypotf((float)*x, (float)*y), dead = (float)percent / 100;
    if (m <= full * dead) {
        *x = *y = 0;
        return;
    }
    float tilt = native_min + (1 - native_min) * (fminf(m / full, 1) - dead) / (1 - dead);
    float scale = tilt * full / m;
    *x = (int)lrintf((float)*x * scale);
    *y = (int)lrintf((float)*y * scale);
}
