/*
 * MHGU Encyclopedia - a standalone Forge plugin.
 *
 * The data (EPDB1001 v2) is embedded by build.sh (objcopy -> plugin_data.o).
 * There is no game hook and no runtime configuration: forge_onLoad reports
 * Forge 1.5.1 compatibility, F8 opens/closes the window, and the ImGui entry
 * points read only the plugin's own image.
 *
 * v2 layout (little endian):
 *   header 80: magic "EPDB1001", u32 version=2, cats, entries, icon_w, icon_h,
 *              icon_count, cat_off, ent_off, group_off, group_count,
 *              names_off, names_len, details_off, details_len,
 *              icon_z_off, icon_z_len, rect_off, rect_len
 *   category 24: id, first, count, name_en_off, name_zh_off, reserved
 *   entry 40: cat, id, name_en_off, name_zh_off, icon, color,
 *             group, detail_off, detail_len, reserved
 *   group 12: off, len, raw_len (off/len relative to details_off, raw DEFLATE)
 *   entry detail_off/len are relative to the decompressed group payload:
 *   detail_en bytes, one NUL, detail_zh bytes (no trailing NUL).
 *
 * No libc allocation and no libc: the module is linked -nostdlib. puff.c is
 * patched to report out-of-input with a flag instead of setjmp/longjmp.
 */
#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include "cimgui.h"
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "puff.h"

/* ------------------------------------------------------------------ freestanding C library bits */
/* GCC can turn struct copies and loops into calls to these; the plugin must
 * not import the host's libc. Exported (default visibility) is harmless: the
 * loader resolves the plugin's own definitions first. */
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dst;
}
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n, s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}
void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}
size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) a++, b++, n--;
    return n ? (int)(unsigned char)*a - (int)(unsigned char)*b : 0;
}

/* ------------------------------------------------------------------ Forge ABI */
typedef struct {
    uint16_t major, minor, patch;
    char name[64];
} ForgeInitParam;

extern void forge_log(int level, const char *fmt, ...);
extern bool forge_input_isKeyPressed(int key);  /* ForgeKey, SDL scancode values */

enum { FORGE_KEY_F8 = 65 };  /* ForgeKey_F8 / SDL_SCANCODE_F8 */

static int g_open;
static int g_lang;  /* 0 English, 1 Chinese */

/* switch32.ld redirects DT_INIT/DT_FINI here; the loader would otherwise use a null address. */
void init(void) {}
void fini(void) {}

void forge_onLoad(ForgeInitParam *p) {
    static const char name[] = "MHGU Encyclopedia";
    p->major = 1, p->minor = 5, p->patch = 1;  /* Forge 1.5.1 */
    for (unsigned i = 0; i < sizeof name && i < sizeof p->name; i++) p->name[i] = name[i];
}

void forge_onUpdate(float dt) {
    (void)dt;
    if (forge_input_isKeyPressed(FORGE_KEY_F8)) g_open = !g_open;
}

/* ------------------------------------------------------------------ embedded EPDB1001 v2 */
#define ENC_HEADER_SIZE 80u
#define ENC_CAT_SIZE 24u
#define ENC_ENTRY_SIZE 40u
#define ENC_GROUP_SIZE 12u
#define ENC_GROUP_MAX (2u * 1024u * 1024u)  /* real maximum is 1,622,888 */
#define ENC_TEXT_MAX 131072u                /* the largest entry payload is 98,882 */
#define ENC_MAX_ENTRIES 32768u
#define ENC_NO_ICON 0xFFFFu

typedef struct {
    uint32_t id, first, count, name_en_off, name_zh_off, reserved;
} EncCategory;

typedef struct {
    uint32_t cat, id, name_en_off, name_zh_off, icon, color, group, detail_off, detail_len, reserved;
} EncEntry;

typedef struct {
    uint32_t off, len, raw_len;
} EncGroup;

typedef struct {
    uint32_t version, cats, entries, icon_w, icon_h, icon_count;
    uint32_t cat_off, ent_off, group_off, group_count;
    uint32_t names_off, names_len, details_off, details_len;
    uint32_t icon_z_off, icon_z_len, rect_off, rect_len;
} EncHeader;

extern const unsigned char _binary_plugin_data_bin_start[];
extern const unsigned char _binary_plugin_data_bin_end[];

static const uint8_t *g_data;
static uint32_t g_size;
static EncHeader g_h;
static const EncCategory *g_cats;
static const EncEntry *g_entries;
static const EncGroup *g_groups;
static const char *g_names;
static const int16_t *g_rects;
static const char *g_error;
static int g_parsed;

static uint8_t g_group[ENC_GROUP_MAX + 1];
static uint32_t g_group_index = 0xFFFFFFFFu;
static uint32_t g_group_len;

static char g_text[ENC_TEXT_MAX + 1];
static char g_line[8192];
static uint32_t g_text_entry = 0xFFFFFFFFu;
static int g_text_ok;
static const char *g_text_en = "";
static const char *g_text_zh = "";
static const char *g_detail_error;

static uint32_t g_filtered[ENC_MAX_ENTRIES];
static uint32_t g_filtered_count;
static int g_selected;
static int g_cat;
static char g_query[96];
static int g_cache_cat = -1, g_cache_lang = -1;
static char g_cache_query[96];

static ImTextureData *g_icon_tex;
static ImTextureRef_c g_icon_ref;
static void *g_icon_ctx;

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int parse_fail(const char *what) {
    g_error = what;
    forge_log(3, "[encyclopedia] data error: %s", what);
    return 0;
}

static int valid_name(uint32_t off) {
    if (off >= g_h.names_len) return 0;
    const char *p = g_names + off;
    uint32_t left = g_h.names_len - off;
    while (left && *p) p++, left--;
    return left != 0;  /* the NUL was inside the blob */
}

static const char *name_at(uint32_t off) {
    return off < g_h.names_len ? g_names + off : "";
}

static int parse_data(void) {
    uintptr_t start = (uintptr_t)_binary_plugin_data_bin_start;
    uintptr_t end = (uintptr_t)_binary_plugin_data_bin_end;
    if (end <= start) return parse_fail("embedded data is empty");
    g_size = (uint32_t)(end - start);
    g_data = _binary_plugin_data_bin_start;
    if (g_size < ENC_HEADER_SIZE || memcmp(g_data, "EPDB1001", 8) != 0)
        return parse_fail("not an EPDB1001 file");
    g_h.version = rd32(g_data + 8);
    g_h.cats = rd32(g_data + 12);
    g_h.entries = rd32(g_data + 16);
    g_h.icon_w = rd32(g_data + 20);
    g_h.icon_h = rd32(g_data + 24);
    g_h.icon_count = rd32(g_data + 28);
    g_h.cat_off = rd32(g_data + 32);
    g_h.ent_off = rd32(g_data + 36);
    g_h.group_off = rd32(g_data + 40);
    g_h.group_count = rd32(g_data + 44);
    g_h.names_off = rd32(g_data + 48);
    g_h.names_len = rd32(g_data + 52);
    g_h.details_off = rd32(g_data + 56);
    g_h.details_len = rd32(g_data + 60);
    g_h.icon_z_off = rd32(g_data + 64);
    g_h.icon_z_len = rd32(g_data + 68);
    g_h.rect_off = rd32(g_data + 72);
    g_h.rect_len = rd32(g_data + 76);
    if (g_h.version != 2) return parse_fail("unsupported EPDB version (need 2)");
    if (!g_h.cats || !g_h.entries || g_h.entries > ENC_MAX_ENTRIES)
        return parse_fail("bad category/entry count");
    if (!g_h.group_count || g_h.group_count > g_h.entries)
        return parse_fail("bad group count");
    uint64_t cat_end = (uint64_t)g_h.cat_off + (uint64_t)g_h.cats * ENC_CAT_SIZE;
    uint64_t ent_end = (uint64_t)g_h.ent_off + (uint64_t)g_h.entries * ENC_ENTRY_SIZE;
    uint64_t grp_end = (uint64_t)g_h.group_off + (uint64_t)g_h.group_count * ENC_GROUP_SIZE;
    uint64_t name_end = (uint64_t)g_h.names_off + g_h.names_len;
    uint64_t det_end = (uint64_t)g_h.details_off + g_h.details_len;
    uint64_t icon_end = (uint64_t)g_h.icon_z_off + g_h.icon_z_len;
    uint64_t rect_end = (uint64_t)g_h.rect_off + g_h.rect_len;
    if (g_h.cat_off < ENC_HEADER_SIZE || g_h.ent_off < ENC_HEADER_SIZE || g_h.group_off < ENC_HEADER_SIZE ||
        g_h.names_off < ENC_HEADER_SIZE || g_h.details_off < ENC_HEADER_SIZE || g_h.icon_z_off < ENC_HEADER_SIZE ||
        g_h.rect_off < ENC_HEADER_SIZE)
        return parse_fail("table offset inside the header");
    if (cat_end > g_size || ent_end > g_size || grp_end > g_size || name_end > g_size || det_end > g_size ||
        icon_end > g_size || rect_end > g_size)
        return parse_fail("table or blob outside the file");
    if ((g_h.cat_off & 3) || (g_h.ent_off & 3) || (g_h.group_off & 3) || (g_h.rect_off & 1))
        return parse_fail("unaligned table");
    if (g_h.icon_count > 0xFFFFu) return parse_fail("too many icons");
    if (g_h.icon_count) {
        if (!g_h.icon_w || !g_h.icon_h || g_h.icon_w > 8192 || g_h.icon_h > 8192)
            return parse_fail("bad icon atlas size");
        uint64_t pixels = (uint64_t)g_h.icon_w * g_h.icon_h * 4;
        if (pixels > 128u * 1024u * 1024u) return parse_fail("icon atlas too large");
        if (g_h.rect_len < (uint64_t)g_h.icon_count * 8) return parse_fail("icon rect table too small");
    }
    g_cats = (const EncCategory *)(g_data + g_h.cat_off);
    g_entries = (const EncEntry *)(g_data + g_h.ent_off);
    g_groups = (const EncGroup *)(g_data + g_h.group_off);
    g_names = (const char *)(g_data + g_h.names_off);
    g_rects = (const int16_t *)(g_data + g_h.rect_off);

    for (uint32_t i = 0; i < g_h.group_count; i++) {
        const EncGroup *g = &g_groups[i];
        if ((uint64_t)g->off + g->len > g_h.details_len || g->raw_len > ENC_GROUP_MAX)
            return parse_fail("group outside the detail blob");
    }
    for (uint32_t i = 0; i < g_h.cats; i++) {
        const EncCategory *c = &g_cats[i];
        if (c->first > g_h.entries || c->count > g_h.entries - c->first)
            return parse_fail("category range outside the entries");
        if (!valid_name(c->name_en_off) || !valid_name(c->name_zh_off))
            return parse_fail("category name outside the name blob");
    }
    for (uint32_t i = 0; i < g_h.entries; i++) {
        const EncEntry *e = &g_entries[i];
        if (e->cat >= g_h.cats || e->group >= g_h.group_count)
            return parse_fail("entry category or group out of range");
        if (e->icon != ENC_NO_ICON && e->icon >= g_h.icon_count)
            return parse_fail("entry icon out of range");
        const EncGroup *g = &g_groups[e->group];
        if ((uint64_t)e->detail_off + e->detail_len > g->raw_len)
            return parse_fail("entry detail outside its group");
        if (!valid_name(e->name_en_off) || !valid_name(e->name_zh_off))
            return parse_fail("entry name outside the name blob");
    }
    if (g_h.icon_count) {
        for (uint32_t i = 0; i < g_h.icon_count; i++) {
            const int16_t *r = &g_rects[i * 4];
            int x = r[0], y = r[1], w = r[2], h = r[3];
            if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > (int)g_h.icon_w || y + h > (int)g_h.icon_h)
                return parse_fail("icon rect outside the atlas");
        }
    }
    g_parsed = 1;
    forge_log(2, "[encyclopedia] loaded %u categories, %u entries, %u icons, %u groups (%u bytes)",
              g_h.cats, g_h.entries, g_h.icon_count, g_h.group_count, g_size);
    return 1;
}

static int load_group(uint32_t group) {
    if (group == g_group_index) return 1;
    const EncGroup *g = &g_groups[group];
    unsigned long destlen = g->raw_len;
    unsigned long srclen = g->len;
    int r = puff(g_group, &destlen, g_data + g_h.details_off + g->off, &srclen);
    if (r != 0 || destlen != g->raw_len) {
        g_group_index = 0xFFFFFFFFu;
        g_detail_error = "This entry's detail could not be decompressed.";
        forge_log(3, "[encyclopedia] group %u: puff returned %d (%lu/%lu)", group, r, destlen, srclen);
        return 0;
    }
    g_group_index = group;
    g_group_len = (uint32_t)destlen;
    g_group[g_group_len] = 0;
    return 1;
}

static const char *detail_en(void) { return g_text_ok ? g_text_en : ""; }
static const char *detail_zh(void) { return g_text_ok ? g_text_zh : ""; }

/* entry: the global entry index (category first + local) */
static void prepare_text(uint32_t entry) {
    if (entry == g_text_entry) return;
    g_text_entry = entry;  /* remember even a failure: retrying every frame would only log it again */
    g_text_ok = 0;
    g_text_en = g_text_zh = "";
    g_detail_error = 0;
    if (entry >= g_h.entries) return;
    const EncEntry *e = &g_entries[entry];
    if (!load_group(e->group)) return;
    uint32_t len = e->detail_len;
    if (len > ENC_TEXT_MAX) len = ENC_TEXT_MAX;
    if ((uint64_t)e->detail_off + len > g_group_len) {
        g_detail_error = "This entry's detail is outside its group.";
        return;
    }
    memcpy(g_text, g_group + e->detail_off, len);
    g_text[len] = 0;
    char *nul = 0;
    for (uint32_t i = 0; i < len; i++)
        if (!g_text[i]) { nul = g_text + i; break; }
    g_text_en = g_text;
    g_text_zh = nul ? nul + 1 : g_text;
    g_text_ok = 1;
}

/* ------------------------------------------------------------------ icon texture */
static uint32_t col32(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    return r | g << 8 | b << 16 | a << 24;  /* IM_COL32 order */
}
static ImU32 entry_color(uint32_t rgb) {
    return col32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
}

static void create_icon_texture(void *ctx) {
    if (!g_parsed) return;
    if (g_icon_ctx != ctx) {  /* a new ImGui context: the old texture belongs to the old one */
        g_icon_tex = 0;
        g_icon_ctx = ctx;
        g_icon_ref._TexData = 0;
        g_icon_ref._TexID = 0;
    }
    if (g_icon_tex || !g_h.icon_count) return;
    uint32_t pixels = (uint32_t)((uint64_t)g_h.icon_w * g_h.icon_h * 4);
    ImTextureData *tex = ImTextureData_ImTextureData();
    if (!tex) {
        forge_log(3, "[encyclopedia] no ImTextureData for the icon atlas");
        return;
    }
    ImTextureData_Create(tex, ImTextureFormat_RGBA32, (int)g_h.icon_w, (int)g_h.icon_h);
    unsigned char *out = (unsigned char *)ImTextureData_GetPixels(tex);
    if (!out) {
        ImTextureData_destroy(tex);
        forge_log(3, "[encyclopedia] no guest pixel buffer for the icon atlas");
        return;
    }
    unsigned long destlen = pixels, srclen = g_h.icon_z_len;
    int r = puff(out, &destlen, g_data + g_h.icon_z_off, &srclen);
    if (r != 0 || destlen != pixels) {
        ImTextureData_destroy(tex);
        forge_log(3, "[encyclopedia] icon atlas: puff returned %d (%lu/%lu)", r, destlen, srclen);
        return;
    }
    igRegisterUserTexture(tex);
    g_icon_tex = tex;
    g_icon_ref = ImTextureData_GetTexRef(tex);
    forge_log(2, "[encyclopedia] icon atlas %ux%u (%u bytes)", g_h.icon_w, g_h.icon_h, pixels);
}

/* ------------------------------------------------------------------ text helpers */
static const char *L(const char *en, const char *zh) { return g_lang ? zh : en; }

static int ci_lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }
static int contains_ci(const char *hay, const char *needle) {
    if (!needle[0]) return 1;
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < n) {
            int a = (unsigned char)p[i], b = (unsigned char)needle[i];
            if (!a) break;
            if (ci_lower(a) != ci_lower(b)) break;
            i++;
        }
        if (i == n) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ filtering */
static int cmp_names(uint32_t a, uint32_t b) {  /* a, b: local indices in the current category */
    uint32_t first = g_cats[g_cat].first;
    const EncEntry *ea = &g_entries[first + a], *eb = &g_entries[first + b];
    const char *na = name_at(g_lang ? ea->name_zh_off : ea->name_en_off);
    const char *nb = name_at(g_lang ? eb->name_zh_off : eb->name_en_off);
    int c = strcmp(na, nb);
    return c ? c : (a < b ? -1 : a > b);
}

static void sift_down(uint32_t start, uint32_t end) {
    uint32_t root = start;
    while (root * 2 + 1 <= end) {
        uint32_t child = root * 2 + 1, swap = root;
        if (cmp_names(g_filtered[swap], g_filtered[child]) < 0) swap = child;
        if (child + 1 <= end && cmp_names(g_filtered[swap], g_filtered[child + 1]) < 0) swap = child + 1;
        if (swap == root) return;
        uint32_t t = g_filtered[root];
        g_filtered[root] = g_filtered[swap];
        g_filtered[swap] = t;
        root = swap;
    }
}

static void sort_filtered(void) {
    uint32_t n = g_filtered_count;
    if (n < 2) return;
    for (uint32_t i = n / 2; i-- > 0;) sift_down(i, n - 1);
    for (uint32_t end = n - 1; end > 0; end--) {
        uint32_t t = g_filtered[0];
        g_filtered[0] = g_filtered[end];
        g_filtered[end] = t;
        sift_down(0, end - 1);
    }
}

static void rebuild_filter(void) {
    if (g_cache_cat == g_cat && g_cache_lang == g_lang && strcmp(g_cache_query, g_query) == 0)
        return;
    g_cache_cat = g_cat;
    g_cache_lang = g_lang;
    for (unsigned i = 0; i < sizeof g_cache_query; i++) {
        g_cache_query[i] = g_query[i];
        if (!g_query[i]) break;
    }
    g_filtered_count = 0;
    if (g_cat < 0 || (uint32_t)g_cat >= g_h.cats) {
        g_selected = 0;
        return;
    }
    const EncCategory *c = &g_cats[g_cat];
    for (uint32_t i = 0; i < c->count && g_filtered_count < ENC_MAX_ENTRIES; i++) {
        const EncEntry *e = &g_entries[c->first + i];
        const char *en = name_at(e->name_en_off), *zh = name_at(e->name_zh_off);
        if (!g_query[0] || contains_ci(en, g_query) || contains_ci(zh, g_query))
            g_filtered[g_filtered_count++] = i;
    }
    if (!g_query[0]) sort_filtered();
    if (g_selected >= (int)g_filtered_count) g_selected = (int)g_filtered_count - 1;
    if (g_selected < 0) g_selected = 0;
}

/* ------------------------------------------------------------------ drawing */
static void draw_icon(ImDrawList *dl, uint32_t icon, float x, float y, float size, uint32_t color) {
    if (!g_icon_tex || icon == ENC_NO_ICON || icon >= g_h.icon_count) return;
    const int16_t *r = &g_rects[icon * 4];
    if (r[2] <= 0 || r[3] <= 0 || !g_h.icon_w || !g_h.icon_h) return;
    ImVec2_c p0 = {x, y}, p1 = {x + size, y + size};
    ImVec2_c uv0 = {(float)r[0] / (float)g_h.icon_w, (float)r[1] / (float)g_h.icon_h};
    ImVec2_c uv1 = {(float)(r[0] + r[2]) / (float)g_h.icon_w, (float)(r[1] + r[3]) / (float)g_h.icon_h};
    ImDrawList_AddImage(dl, g_icon_ref, p0, p1, uv0, uv1, entry_color(color));
}

static int append(char *b, int cap, int n, const char *s) {
    while (*s && n < cap - 1) b[n++] = *s++;
    b[n] = 0;
    return n;
}
static int append_u32(char *b, int cap, int n, uint32_t v) {
    char tmp[12];
    int k = 0;
    do { tmp[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k && n < cap - 1) b[n++] = tmp[--k];
    b[n] = 0;
    return n;
}

static void draw_categories(void) {
    if (igBeginChild_Str("##categories", (ImVec2_c){170, 0}, ImGuiChildFlags_Borders, 0)) {
        igTextDisabled("%s", L("CATEGORIES", "分类"));
        for (uint32_t i = 0; i < g_h.cats; i++) {
            igPushID_Int((int)i);
            const char *name = name_at(g_lang ? g_cats[i].name_zh_off : g_cats[i].name_en_off);
            if (igSelectable_Bool(name, (int)i == g_cat, 0, (ImVec2_c){0, 0})) {
                g_cat = (int)i;
                g_selected = 0;
                g_cache_cat = -1;
                rebuild_filter();  /* the entry list drawn below must not use the old category */
            }
            igPopID();
        }
    }
    igEndChild();
}

static void draw_entries(void) {
    if (igBeginChild_Str("##entries", (ImVec2_c){300, 0}, ImGuiChildFlags_Borders, 0)) {
        if (!g_filtered_count) {
            igTextDisabled("%s", L("No entries match the search.", "没有匹配的条目。"));
        } else {
            float row_h = igGetTextLineHeight() + 4.0f;
            ImGuiListClipper *clipper = ImGuiListClipper_ImGuiListClipper();
            if (clipper) {
                ImGuiListClipper_Begin(clipper, (int)g_filtered_count, row_h);
                while (ImGuiListClipper_Step(clipper)) {
                    for (int row = clipper->DisplayStart; row < clipper->DisplayEnd; row++) {
                        const EncCategory *c = &g_cats[g_cat];
                        uint32_t eidx = c->first + g_filtered[row];
                        const EncEntry *e = &g_entries[eidx];
                        ImVec2_c at = igGetCursorScreenPos();
                        float font = igGetFontSize();
                        float icon_size = font + 4.0f;
                        igPushID_Int(row);
                        if (igSelectable_Bool("##row", row == g_selected, 0,
                                              (ImVec2_c){igGetContentRegionAvail().x, row_h}))
                            g_selected = row;
                        ImDrawList *dl = igGetWindowDrawList();
                        draw_icon(dl, e->icon, at.x + 3, at.y + (row_h - icon_size) * 0.5f, icon_size, e->color);
                        float text_x = at.x + (g_icon_tex && e->icon != ENC_NO_ICON ? icon_size + 7 : 3);
                        ImDrawList_AddText_FontPtr(
                            dl, igGetFont(), font,
                            (ImVec2_c){text_x, at.y + (row_h - igGetTextLineHeight()) * 0.5f},
                            igGetColorU32_Col(ImGuiCol_Text, 1.0f),
                            name_at(g_lang ? e->name_zh_off : e->name_en_off), 0, 0.0f, 0);
                        igPopID();
                    }
                }
                ImGuiListClipper_End(clipper);
                ImGuiListClipper_destroy(clipper);
            }
        }
    }
    igEndChild();
}

static void draw_text_lines(const char *text);

static void draw_detail(void) {
    if (igBeginChild_Str("##detail", (ImVec2_c){0, 0}, ImGuiChildFlags_Borders, 0)) {
        if (!g_filtered_count) {
            igTextDisabled("%s", L("No entries match the search.", "没有匹配的条目。"));
        } else {
            if (g_selected < 0) g_selected = 0;
            if (g_selected >= (int)g_filtered_count) g_selected = (int)g_filtered_count - 1;
            const EncCategory *c = &g_cats[g_cat];
            uint32_t eidx = c->first + g_filtered[g_selected];
            const EncEntry *e = &g_entries[eidx];
            prepare_text(eidx);
            float font = igGetFontSize();
            float icon_size = font * 1.35f;
            ImVec2_c at = igGetCursorScreenPos();
            if (g_icon_tex && e->icon != ENC_NO_ICON) {
                draw_icon(igGetWindowDrawList(), e->icon, at.x, at.y, icon_size, e->color);
                igSetCursorScreenPos((ImVec2_c){at.x + icon_size + 8, at.y});
            }
            igTextWrapped("%s", name_at(g_lang ? e->name_zh_off : e->name_en_off));
            igSeparator();
            const char *text = g_lang ? detail_zh() : detail_en();
            if (g_lang && (!text || !text[0])) text = detail_en();  /* empty Chinese: show English */
            if (!text || !text[0]) text = g_detail_error ? g_detail_error : L("(no description)", "（无说明）");
            igPushTextWrapPos(0.0f);
            draw_text_lines(text);
            igPopTextWrapPos();
        }
    }
    igEndChild();
}

/* igTextWrapped goes through Forge's 16 KiB printf buffer. Draw one line (or
 * one 8 KiB chunk of an unusually long line) per call so long details survive. */
static void draw_text_lines(const char *text) {
    if (!text) return;
    while (*text) {
        const char *end = text;
        while (*end && *end != '\n') end++;
        size_t n = (size_t)(end - text);
        if (!n) {
            igSpacing();
        } else {
            while (n) {
                size_t take = n < sizeof g_line ? n : sizeof g_line - 1;
                memcpy(g_line, text, take);
                g_line[take] = 0;
                igTextWrapped("%s", g_line);
                text += take;
                n -= take;
            }
        }
        text = *end == '\n' ? end + 1 : end;
    }
}

static void draw_error_window(void) {
    bool keep = true;
    igSetNextWindowSize((ImVec2_c){620, 180}, ImGuiCond_FirstUseEver);
    if (igBegin("MHGU Encyclopedia###encyclopedia_error", &keep,
                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        igTextWrapped("%s", L("The embedded encyclopedia data could not be read.",
                             "内置百科数据读取失败。"));
        if (g_error) igTextWrapped("%s", g_error);
    }
    igEnd();
    if (!keep) g_open = 0;
}

/* ------------------------------------------------------------------ Forge ImGui entry points */
static int g_drawn_frame = -1;

static void draw_window(void) {
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        g_open = 0;
        return;
    }
    if (!g_parsed) {
        draw_error_window();
        g_drawn_frame = igGetFrameCount();
        return;
    }
    if (g_cat >= (int)g_h.cats) g_cat = 0;
    rebuild_filter();

    ImGuiViewport *vp = igGetMainViewport();
    float w = vp && vp->WorkSize.x > 0 ? vp->WorkSize.x * 0.94f : 1100.0f;
    float h = vp && vp->WorkSize.y > 0 ? vp->WorkSize.y * 0.90f : 650.0f;
    if (w > 1220.0f) w = 1220.0f;
    if (h > 700.0f) h = 700.0f;
    if (w < 700.0f) w = 700.0f;
    if (h < 460.0f) h = 460.0f;
    if (vp) igSetNextWindowPos((ImVec2_c){vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                         vp->WorkPos.y + vp->WorkSize.y * 0.5f},
                               ImGuiCond_FirstUseEver, (ImVec2_c){0.5f, 0.5f});
    igSetNextWindowSize((ImVec2_c){w, h}, ImGuiCond_FirstUseEver);

    bool keep = true;
    if (igBegin("MHGU Encyclopedia###encyclopedia", &keep,
                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        igTextUnformatted(L("MHGU Encyclopedia", "MHGU 百科"), 0);
        igSameLine(0.0f, 12.0f);
        if (igSmallButton(g_lang ? "English" : "中文")) {
            g_lang ^= 1;
            g_cache_lang = -1;
            g_selected = 0;
            rebuild_filter();
        }
        igSameLine(0.0f, 12.0f);
        igTextDisabled("%s", L("F8 or Esc closes this window", "F8 或 Esc 关闭窗口"));
        igSeparator();

        char count[96];
        int n = append(count, (int)sizeof count, 0, L("Entries: ", "条目："));
        n = append_u32(count, (int)sizeof count, n, g_filtered_count);
        n = append(count, (int)sizeof count, n, " / ");
        append_u32(count, (int)sizeof count, n, g_cats[g_cat].count);
        igTextDisabled("%s", count);

        igSetNextItemWidth(-1);
        if (igInputTextWithHint("##search",
                                L("Search English or Chinese names", "搜索中文或英文名称"),
                                g_query, sizeof g_query, 0, 0, 0)) {
            g_cache_cat = -1;
            rebuild_filter();
        }
        igTextDisabled("%s", L("Names only", "仅名称"));
        igSeparator();

        draw_categories();
        igSameLine(0.0f, 8.0f);
        draw_entries();
        igSameLine(0.0f, 8.0f);
        draw_detail();
    }
    igEnd();
    g_drawn_frame = igGetFrameCount();
    if (!keep) g_open = 0;
}

void forge_onImGuiInit(void *ctx, void *alloc, void *freefn) {
    (void)alloc;
    (void)freefn;
    if (!g_parsed && !parse_data() && !g_error) g_error = "invalid data";
    create_icon_texture(ctx);
}

/* Forge's menu calls this under "Plugin UI". Kept as the normal entry point. */
void forge_onImGuiRender(void) {
    if (!g_open) return;
    if (igGetFrameCount() == g_drawn_frame) return;
    draw_window();
}

/* FreeRender runs every frame, so F8 also works with Forge's menu closed.
 * The same window must not be begun twice in one ImGui frame. */
void forge_onImGuiFreeRender(void) {
    if (!g_open) return;
    if (igGetFrameCount() == g_drawn_frame) return;
    draw_window();
}
