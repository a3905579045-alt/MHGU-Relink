// SPDX-License-Identifier: MIT
// PC cloud saves: the native counterpart of Android's CloudActivity. See runtime/cloud.h for the Rust API.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void cloud_prepare(void);  // load cloud.ini for the Settings page
void cloud_draw_contents(void);  // inside the Settings menu's Cloud page (no window of its own)

#ifdef __cplusplus
}
#endif
