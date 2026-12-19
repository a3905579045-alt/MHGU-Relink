// SPDX-License-Identifier: MIT
// PC local save import: pick a system file (MHGU or 3DS MHXX), stage it, and apply it before the next start.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void save_import_choose(void);   // open the system file picker (PC)
void save_import_apply(void);    // once, before the game starts

#ifdef __cplusplus
}
#endif
