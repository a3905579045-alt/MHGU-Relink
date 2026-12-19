// Public RomFS lookups, real scanners and on-disk caches; each run starts a fresh process.
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "romfs.h"
#include "romfs_partial.h"
#include "rt.h"

uint64_t plat_now_ns(void) { return 0; }
#ifdef _WIN32
ssize_t pread(int fd, void *buf, size_t n, off_t off) {
    return lseek(fd, off, SEEK_SET) < 0 ? -1 : read(fd, buf, n);
}
#else
ssize_t plat_pread(int fd, void *buf, size_t n, off_t off) {
    return pread(fd, buf, n, off);
}
#endif

int main(void) {
    const char *mod[] = {"old", "new", "last"};
    assert(romfs_prepare_base("base") == 2);
    assert(romfs_open("base", mod, 3));
    const char *paths[] = {"mesh/legacy.arc", "mesh/mixed.arc", "added.arc", "partial/A/mesh/mixed.arc", "missing.arc"};
    for (unsigned i = 0; i < sizeof paths / sizeof *paths; ++i) {
        char path[256];
        snprintf(path, sizeof path, "nativeNX/%s", paths[i]);
        const char *host = romfs_host_path(path);
        printf("%s\t%s\n", paths[i], host ? host : "-");
    }
    printf("skip\t%d\n", romfs_partial_skip_plugin("Partial Archives"));
    assert(!romfs_partial_skip_plugin("Unrelated Forge plugin"));
}
