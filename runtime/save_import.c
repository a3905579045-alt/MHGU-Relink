// SPDX-License-Identifier: MIT
// PC local save import (runtime/save_import.h). Android has SaveImportActivity; this is the desktop counterpart.
#ifdef __ANDROID__
#include "save_import.h"
void save_import_choose(void) {}
void save_import_apply(void) {}
#else
#include "save_import.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <SDL3/SDL.h>

#include "cloud.h"
#include "config.h"
#include "overlay.h"
#include "rt.h"
#include "save_layout.h"
#include "settings_locale.h"

#define GU_SIZE 5159100
#define XX_SIZE 4726152
#define MARK_AT 0x14
#define PENDING ".import-pending"
#define CONVERTED ".import-converted"

static const unsigned char gu_mark[4] = {0x74, 0xee, 0xb2, 0x36};

static const char *T(const char *english) { return settings_text(config_language(), english); }

static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && (st.st_mode & S_IFDIR);
}

static void mkdirs(const char *path) {
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *q = tmp + 1; *q; q++)
        if (*q == '/' || *q == '\\') {
            char c = *q;
            *q = 0;
            mkdir(tmp, 0755);
            *q = c;
        }
    mkdir(tmp, 0755);
}

static void slot_dir(char *out, size_t size) { save_layout_slot("save_0", out, size); }

static bool read_file(const char *path, unsigned char **data, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    if (n < 0 || n > GU_SIZE + 1) { fclose(f); return false; }
    rewind(f);
    unsigned char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return false; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) { free(buf); return false; }
    *data = buf;
    *size = got;
    return true;
}

static bool valid_gu(const unsigned char *data, size_t size) {
    return size == GU_SIZE && !memcmp(data + MARK_AT, gu_mark, sizeof gu_mark);
}

static bool write_atomic(const char *path, const unsigned char *data, size_t size) {
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    if (fflush(f) || fsync(fileno(f))) ok = false;
    if (fclose(f)) ok = false;
#ifdef _WIN32
    if (ok) ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (ok) ok = rename(tmp, path) == 0;
#endif
    if (!ok) remove(tmp);
    return ok;
}

static void notice(const char *what, const char *text) {
    overlay_notice(what, text);
    LOG("[save import] %s: %s\n", what, text);
}

static void stage_file(const char *path) {
    unsigned char *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size)) {
        notice(T("Save import"), T("That file could not be read."));
        return;
    }
    if (!valid_gu(data, size) && size != XX_SIZE) {
        free(data);
        notice(T("Save import"), T("Choose an MHGU system file (5,159,100 bytes) or a 3DS MHXX system file (4,726,152 bytes)."));
        return;
    }
    char slot[1200], pending[1300];
    slot_dir(slot, sizeof slot);
    mkdirs(slot);
    snprintf(pending, sizeof pending, "%s/%s", slot, PENDING);
    bool ok = write_atomic(pending, data, size);
    free(data);
    notice(T("Save import"), ok ? T("The save is staged. Restart the game to apply it.")
                                : T("The staged save could not be written."));
}

static void picked(void *unused, const char *const *files, int filter) {
    (void)unused;
    (void)filter;
    if (files && files[0]) stage_file(files[0]);
}

void save_import_choose(void) {
    const SDL_DialogFileFilter filters[] = {
        {T("Save files (system)"), "system"},
        {T("All files"), "*"},
    };
    SDL_ShowOpenFileDialog(picked, NULL, ui_window(), filters, 2, NULL, false);
}

static bool backup_current(const char *slot) {
    char keep[1400], stamp[64], from[1300], to[1400];
    time_t now = time(NULL);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &tm);
    snprintf(keep, sizeof keep, "%s/../save_backups/import-%s", slot, stamp);
    mkdirs(keep);
    for (int i = 0; i < 2; i++) {
        const char *name = i ? "system_backup" : "system";
        snprintf(from, sizeof from, "%s/%s", slot, name);
        FILE *in = fopen(from, "rb");
        if (!in) continue;
        snprintf(to, sizeof to, "%s/%s", keep, name);
        FILE *out = fopen(to, "wb");
        bool ok = out != NULL;
        if (ok) {
            char buf[1 << 16];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, in)) > 0)
                if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
            if (fflush(out) || fsync(fileno(out))) ok = false;
        }
        if (out && fclose(out)) ok = false;
        fclose(in);
        if (!ok) return false;
    }
    return true;
}

void save_import_apply(void) {
    char slot[1200], pending[1300];
    slot_dir(slot, sizeof slot);
    snprintf(pending, sizeof pending, "%s/%s", slot, PENDING);
    if (!is_dir(slot)) return;
    FILE *test = fopen(pending, "rb");
    if (!test) return;
    fclose(test);

    unsigned char *raw = NULL;
    size_t raw_size = 0;
    if (!read_file(pending, &raw, &raw_size)) {
        notice(T("Save import"), T("The staged save could not be read."));
        return;
    }
    unsigned char *gu = NULL;
    size_t gu_size = 0;
    if (raw_size == XX_SIZE) {
        char template[1300], converted[1300], why[512] = "";
        snprintf(template, sizeof template, "%s/system", slot);
        snprintf(converted, sizeof converted, "%s/%s", slot, CONVERTED);
        if (save_convert_xx_to_gu(pending, template, converted, why, sizeof why) != 0) {
            free(raw);
            notice(T("Save import"), why[0] ? why : T("The 3DS save could not be converted."));
            return;
        }
        if (!read_file(converted, &gu, &gu_size)) {
            remove(converted);
            free(raw);
            notice(T("Save import"), T("The converted save could not be read."));
            return;
        }
        remove(converted);
    } else {
        gu = raw;
        gu_size = raw_size;
        raw = NULL;
    }
    if (!valid_gu(gu, gu_size)) {
        free(gu);
        free(raw);
        notice(T("Save import"), T("That file is not a valid MHGU save."));
        return;
    }
    if (!backup_current(slot)) {
        free(gu);
        free(raw);
        notice(T("Save import"), T("The current save could not be backed up; nothing was changed."));
        return;
    }
    char system[1300], backup[1300];
    snprintf(system, sizeof system, "%s/system", slot);
    snprintf(backup, sizeof backup, "%s/system_backup", slot);
    bool ok = write_atomic(system, gu, gu_size) && write_atomic(backup, gu, gu_size);
    if (ok) remove(pending);
    free(gu);
    free(raw);
    notice(T("Save import"), ok ? T("The save was imported. Start the game.")
                                : T("The save could not be written."));
}
#endif
