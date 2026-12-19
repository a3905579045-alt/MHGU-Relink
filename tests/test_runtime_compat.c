#include <assert.h>
#include <stdio.h>
#include "../runtime/nvn/vulkan/compat.h"
#include "../runtime/hle/rumble_timeout.h"

static void set_env(const char *key, const char *value) {
#ifdef _WIN32
    assert(_putenv_s(key, value ? value : "") == 0);
#else
    assert((value ? setenv(key, value, 1) : unsetenv(key)) == 0);
#endif
}

int main(void) {
    static const char *keys[] = {"MHGU_COMPAT", "MHGU_VK_NO_ASTC", "MHGU_VK_NO_CUSTOM_BORDER", "MHGU_VK_FENCES",
                                "MHGU_VK_NO_INT64", "MHGU_VK_ROBUST2"};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) set_env(keys[i], NULL);
    VkCompatPolicy c = vk_compat_policy(false);
    assert(!c.enabled && !c.no_astc && !c.no_custom_border && !c.fences && !c.no_int64 && !c.robustness2);
    c = vk_compat_policy(true);
    assert(c.enabled && c.no_astc && c.no_custom_border && c.fences && c.no_int64 && c.robustness2);
    set_env(keys[0], "0");
    set_env(keys[3], "1");
    c = vk_compat_policy(true);
    assert(!c.enabled && c.fences && !c.no_int64);
    set_env(keys[0], "typo");
    set_env(keys[4], "0");
    assert(vk_compat_policy(true).no_astc && !vk_compat_policy(true).no_int64);

    assert(!vk_compat_no_int64(vk_compat_policy(true), false));  // explicit 0 wins
    set_env(keys[4], NULL);
    assert(vk_compat_no_int64(vk_compat_policy(false), false));
    assert(!vk_compat_no_int64(vk_compat_policy(false), true));
    set_env(keys[4], "1");
    assert(vk_compat_no_int64(vk_compat_policy(false), true));

    uint64_t sample = (UINT64_C(0xfffffff0) << 32) | 0x23450123;
    assert(rumble_recent(sample, UINT32_C(0xfffffff0)) == 0x23450123);
    assert(rumble_recent(sample, 233) == 0x23450123);
    assert(!rumble_recent(sample, 234));
    assert(!rumble_recent(0, 1));
    puts("Vulkan compatibility overrides and wrapping rumble timeout OK");
}
