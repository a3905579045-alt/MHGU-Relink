// SPDX-License-Identifier: MIT
// The player's save slot: Saves/ under the app's files folder (the default), or the folder chosen in
// [Android] SaveFolder / [Application] SaveLocation. The old MHGURecomp/save/save_0 is copied there once.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Once g_save_dir is known (runtime/ui.c, after the settings): migrates an old save and selects the slot.
// custom: the player chose a save folder; then that folder/save_0 is used and nothing is migrated.
void save_layout_init(const char *save_dir, bool custom);
// The host folder for a file-system mount. save_0 is Saves/ by default; the other mounts stay under save_dir.
void save_layout_slot(const char *sub, char *out, size_t size);
// Applies a cloud restore downloaded to <slot>/.cloud-pending before the game starts.
void save_layout_apply_cloud(void);
// The default Saves directory, or "" when a custom folder or MHGU_SAVE_DIR is in use.
const char *save_layout_saves(void);

#ifdef __cplusplus
}
#endif
