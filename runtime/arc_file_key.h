#pragma once
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#endif

static inline uint64_t arc_hash(uint64_t h, const void *p, size_t n) {
    for (const uint8_t *b = p; n--; ++b) h = (h ^ *b) * UINT64_C(1099511628211);
    return h;
}

// shortcut: track ordinary file changes, not hostile edits preserving file metadata; hash contents if that is needed.
static inline uint64_t arc_file_key(const char *path, const struct stat *known) {
    uint64_t h = arc_hash(UINT64_C(14695981039346656037), path, strlen(path) + 1);
#ifdef _WIN32
    (void)known;
    HANDLE f = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    FILE_BASIC_INFO times;
    BY_HANDLE_FILE_INFORMATION info;
    BOOL ok = GetFileInformationByHandleEx(f, FileBasicInfo, &times, sizeof times) && GetFileInformationByHandle(f, &info);
    CloseHandle(f);
    if (!ok || !times.ChangeTime.QuadPart) return 0;
    uint64_t v[] = {times.LastWriteTime.QuadPart, times.ChangeTime.QuadPart, times.CreationTime.QuadPart,
                    info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow, info.nFileSizeHigh, info.nFileSizeLow};
#else
    struct stat st;
    if (!known) {
        if (stat(path, &st)) return 0;
        known = &st;
    }
#if defined(__APPLE__)
    struct timespec mt = known->st_mtimespec, ct = known->st_ctimespec;
#else
    struct timespec mt = known->st_mtim, ct = known->st_ctim;
#endif
    uint64_t v[] = {mt.tv_sec, mt.tv_nsec, ct.tv_sec, ct.tv_nsec, known->st_ino, known->st_dev, known->st_size};
#endif
    return arc_hash(h, v, sizeof v);
}
