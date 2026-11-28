// PC cloud saves (JianguoYun WebDAV). The Rust crate crates/mhgu-cloud does the network, TLS and ZIP work;
// this is the C surface used by the settings/cloud window. All calls are synchronous and may block.
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CLOUD_NAME_MAX 256
#define CLOUD_DATE_MAX 64

typedef struct {
    char name[CLOUD_NAME_MAX];
    char modified[CLOUD_DATE_MAX];
    long long size;
} CloudItem;

// 0 ok, -1 error (why, NUL terminated). The server is fixed: https://dav.jianguoyun.com/dav/,
// the folder /MH存档/MHGU.
int cloud_test(const char *user, const char *password, char *why, size_t why_size);
// Newest first, at most max. *count gets the number written.
int cloud_list(const char *user, const char *password, CloudItem *items, int max, int *count, char *why, size_t why_size);
// Packs save_path (the game's system file) as system inside a ZIP and uploads it under name. Never overwrites.
int cloud_upload(const char *user, const char *password, const char *save_path, const char *name, char *why, size_t why_size);
// Downloads remote_name, validates its ZIP and system, and replaces save_path atomically. The caller backs up.
int cloud_download(const char *user, const char *password, const char *remote_name, const char *save_path, char *why, size_t why_size);
// Free a string returned by the Rust library (not used by the functions above, reserved for errors/lists).
void cloud_free(char *p);

#ifdef __cplusplus
}
#endif
