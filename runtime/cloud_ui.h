// PC cloud saves: the native counterpart of Android's CloudActivity. See runtime/cloud.h for the Rust API.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void cloud_show(void);
void cloud_hide(void);
bool cloud_visible(void);
void cloud_draw(float width, float height);

#ifdef __cplusplus
}
#endif
