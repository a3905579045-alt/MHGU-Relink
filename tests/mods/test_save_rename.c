// Reuse the actual pending table and commit, with ordinary temporary host files.
#include "../../runtime/services/fs.c"
#include "test_guest_pages.h"

// The other services are not exercised; PE's HLE registrations keep their symbols alive.
const char *g_game_dir;
void rt_fatal_trace(void) { abort(); }
void rt_blame(int n) { (void)n; abort(); }
Service *service_new(const char *n, ServiceHandler f, void *state) { (void)n; (void)f; (void)state; abort(); }
void ipc_return_object(IpcResp *r, Service *s) { (void)r; (void)s; abort(); }
RomfsImage *dlc_image(uint64_t id) { (void)id; abort(); }
int mods_romfs_layers(const char **p, int n) { (void)p; (void)n; abort(); }
bool romfs_open(const char *p, const char *const *ls, int n) { (void)p; (void)ls; (void)n; abort(); }
uint64_t romfs_image_size(const RomfsImage *i) { (void)i; abort(); }
uint64_t romfs_image_read(const RomfsImage *i, uint8_t *d, uint64_t o, uint64_t n) { (void)i; (void)d; (void)o; (void)n; abort(); }
uint64_t romfs_size(void) { abort(); }
uint64_t romfs_read(uint8_t *d, uint64_t o, uint64_t n) { (void)d; (void)o; (void)n; abort(); }
const char *romfs_file_at(uint64_t o) { (void)o; abort(); }
void save_layout_slot(const char *sub, char *out, size_t n) { (void)sub; (void)n; *out = 0; }
void bonus_fill(const char *p) { (void)p; abort(); }
int config_live_save_backups(void) { return 0; }
bool plat_plain_entry(const char *p, bool d) { (void)p; (void)d; abort(); }

ssize_t plat_pread(int fd, void *buf, size_t n, off_t off) {
    return lseek(fd, off, SEEK_SET) < 0 ? -1 : read(fd, buf, n);
}
#ifdef _WIN32
ssize_t pwrite(int fd, const void *buf, size_t n, off_t off) {
    return lseek(fd, off, SEEK_SET) < 0 ? -1 : write(fd, buf, n);
}
#endif

static void put(const char *path, int c) {
    FILE *f = fopen(path, "wb");
    assert(f && fputc(c, f) == c && !fclose(f));
}
static int get(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int c = fgetc(f);
    fclose(f);
    return c;
}

static uint32_t command(HostFs *fs, uint32_t cmd, const char *from, const char *to) {
    char *a = G2H(MAIN_BASE), *b = G2H(MAIN_BASE + 512);
    strcpy(a, from);
    strcpy(b, to);
    IpcReq req = {.cmd = cmd, .nx = 2, .x = {{H2G(a), 512}, {H2G(b), 512}}};
    Service s = {.state = fs};
    IpcResp resp = {0};
    filesystem(&s, &req, &resp);
    return resp.result;
}

int main(void) {
    test_guest_map(MAIN_BASE, 4096);
    HostFs fs = {.root = "slot", .journal = true};
    assert(!mkdir(fs.root, 0755));
    Pending *fresh = pending_add(&fs, "slot/config.tmp");
    fresh->created = true;
    put("slot/config.tmp" TMP_EXT, 'J');
#ifdef MHGU_NO_SAVE_RENAME
    assert(command(&fs, 5, "/config.tmp", "/config.json") == FS_PATH_NOT_FOUND);
    fs_discard(&fs);
    put("slot/real", 'R');
    assert(!command(&fs, 5, "/real", "/legacy") && get("slot/legacy") == 'R' && !fs_writing());
    puts("PASS: save rename opt-out retains direct host rename");
#else
    assert(!command(&fs, 5, "/config.tmp", "/config.json"));
    assert(!fresh->created && get("slot/config.tmp" TMP_EXT) < 0 && get("slot/config.json") < 0);
    assert(fs_writing() && !command(&fs, 10, "", "") && !fs_writing());
    assert(get("slot/config.json") == 'J');

    put("slot/old", 'S');
    assert(command(&fs, 5, "/old", "/config.json") == FS_PATH_EXISTS && !fs_writing());
    assert(command(&fs, 5, "/old", "/../outside") == FS_PATH_NOT_FOUND && !fs_writing());
    assert(!command(&fs, 5, "/old", "/new") && get("slot/old") == 'S');
    fs_discard(&fs);
    assert(get("slot/old") == 'S' && get("slot/new" TMP_EXT) < 0 && !fs_writing());

    assert(!command(&fs, 5, "/old", "/new"));
    assert(!command(&fs, 5, "/new", "/final"));
    assert(fs_commit(&fs));
    assert(get("slot/old") < 0 && get("slot/new") < 0 && get("slot/final") == 'S');

    assert(!command(&fs, 5, "/final", "/new"));
    assert(command(&fs, 7, "/final", "") == FS_PATH_NOT_FOUND && !command(&fs, 7, "/new", ""));
    put("slot/other", 'Y');
    assert(command(&fs, 0, "/final", "") == FS_PATH_EXISTS);
    assert(command(&fs, 5, "/other", "/final") == FS_PATH_EXISTS);
    put("slot/new", 'X');  // Host path became occupied after the guest scheduled the rename.
    assert(!fs_commit(&fs) && !fs_writing());
    assert(get("slot/final") == 'S' && get("slot/new") == 'X');
    assert(get("slot/new" COMMIT_EXT) < 0 && get("slot/new" TMP_EXT) < 0);
    Pending *del = pending_add(&fs, "slot/new");
    del->deleted = true;
    assert(!command(&fs, 5, "/final", "/new"));
    assert(fs_commit(&fs) && get("slot/final") < 0 && get("slot/new") == 'S');

    for (int i = 0; i < MAX_PENDING - 1; ++i) {
        char path[32];
        snprintf(path, sizeof path, "slot/capacity-%d", i);
        assert(pending_add(&fs, path));
    }
    assert(command(&fs, 5, "/new", "/no-room") != 0 && fs.npending == MAX_PENDING - 1);
    assert(get("slot/new") == 'S' && get("slot/no-room" TMP_EXT) < 0);
    fs_discard(&fs);
    fs.journal = false;
    assert(!command(&fs, 5, "/new", "/sd") && get("slot/sd") == 'S' && !fs_writing());
    fs.journal = true;
    assert(!mkdir("slot/dir", 0755) && !command(&fs, 6, "/dir", "/new-dir") && !fs_writing());
    puts("PASS: Forge save rename, rollback, chains, conflicts, commit failure without source loss");
#endif
}
