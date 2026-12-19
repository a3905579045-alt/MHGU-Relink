#include <assert.h>
#include <math.h>
#include "../runtime/hle/camera_controls.h"
#include "../runtime/stick_filter.h"

int main(void) {
    int x = 5000, y = 600;
    stick_filter(&x, &y, 39);
    assert(x == 0 && y == 0);
    x = 5000, y = 600;
    stick_filter(&x, &y, 10);
    assert(x > 12900 && y > 0 && fabsf((float)y / x - .12f) < .001f);
    x = -32768;
    stick_filter(&x, &y, 90);
    assert(fabsf(hypotf((float)x, (float)y) - 32767) < 1);
    x = y = 0;
    stick_filter(&x, &y, 0);
    assert(x == 0 && y == 0);

    float yaw, pitch;
    camera_key_delta(5, 160, .10f, &yaw, &pitch);
    assert(yaw == 16 && pitch == 6);
    camera_key_delta(15, 160, .10f, &yaw, &pitch);
    assert(yaw == 0 && pitch == 0);
    assert(camera_angle_delta(0xfff0, 0x20) == 0x30);
    assert(camera_angle_delta(0x20, 0xfff0) == -0x30);
}
