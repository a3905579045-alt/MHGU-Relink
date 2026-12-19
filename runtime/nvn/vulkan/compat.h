#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

// Optional features with working slower fallback paths in the renderer.
typedef struct {
    bool enabled, no_astc, no_custom_border, fences, no_int64, robustness2;
} VkCompatPolicy;

static inline bool vk_compat_switch(const char *value, bool fallback) {
    if (value && !strcmp(value, "0")) return false;
    if (value && !strcmp(value, "1")) return true;
    return fallback;
}

static inline VkCompatPolicy vk_compat_policy(bool saved) {
    bool on = vk_compat_switch(getenv("MHGU_COMPAT"), saved);
    return (VkCompatPolicy){on, vk_compat_switch(getenv("MHGU_VK_NO_ASTC"), on),
        vk_compat_switch(getenv("MHGU_VK_NO_CUSTOM_BORDER"), on), vk_compat_switch(getenv("MHGU_VK_FENCES"), on),
        vk_compat_switch(getenv("MHGU_VK_NO_INT64"), on), vk_compat_switch(getenv("MHGU_VK_ROBUST2"), on)};
}

static inline bool vk_compat_no_int64(VkCompatPolicy policy, bool supported) {
    return vk_compat_switch(getenv("MHGU_VK_NO_INT64"), policy.no_int64 || !supported);
}
