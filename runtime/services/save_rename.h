// Private to fs.c: RenameFile on a save mount stages a new name without touching the original.
#pragma once

#ifdef MHGU_NO_SAVE_RENAME
static inline bool save_rename_deferred(const Pending *q) { (void)q; return false; }
#else
static bool save_rename_deferred(const Pending *q) { return q && q->rename_to != 0; }

static bool save_rename_path(const HostFs *fs, const char *guest, char path[1100]) {
    if (*guest == '/') ++guest;
    if (strpbrk(guest, "\\:")) return false;
    for (const char *part = guest;;) {
        size_t len = strcspn(part, "/");
        if (!len || part[len - 1] == '.' || part[len - 1] == ' ') return false;
        if (!part[len]) break;
        part += len + 1;
    }
    if (has_ext(guest, TMP_EXT) || has_ext(guest, COMMIT_EXT)) return false;
    int len = snprintf(path, 1100, "%s/%s", fs->root, guest);
    return len > 0 && len < 1100;
}

static uint32_t save_rename_file(HostFs *fs, const char *from_guest, const char *to_guest) {
    char from[1100], to[1100], old_tmp[1200], new_tmp[1200];
    if (!save_rename_path(fs, from_guest, from) || !save_rename_path(fs, to_guest, to)) return FS_PATH_NOT_FOUND;
    Pending *src = pending(fs, from), *dst = pending(fs, to);
    struct stat st;
    bool real = !stat(from, &st) && S_ISREG(st.st_mode);
    if (!(src && src->created) && (!real || (src && src->deleted))) return FS_PATH_NOT_FOUND;
    if (!strcmp(from, to) || (dst && dst->created) || save_rename_deferred(dst)) return FS_PATH_EXISTS;
    if (!stat(to, &st) && (!S_ISREG(st.st_mode) || !dst || !dst->deleted)) return FS_PATH_EXISTS;
    if (fs->npending + !src + !dst > MAX_PENDING) return MAKE_RESULT(2, 4000);

    tmp_path(from, TMP_EXT, old_tmp, sizeof old_tmp);
    tmp_path(to, TMP_EXT, new_tmp, sizeof new_tmp);
    bool staged = src && src->created;
    if (staged) {
        if (!stat(new_tmp, &st)) return FS_PATH_EXISTS;
        if (rename(old_tmp, new_tmp)) return errno_result();
    } else if (!copy_file(from, new_tmp, O_EXCL)) return errno_result();

    src = pending_add(fs, from), dst = pending_add(fs, to);
    int old_slot = (int)(src - fs->pending) + 1, new_slot = (int)(dst - fs->pending) + 1;
    for (int i = 0; i < fs->npending; ++i)
        if (fs->pending[i].rename_to == old_slot) fs->pending[i].rename_to = new_slot;
    src->created = false, src->deleted = real, src->rename_to = real ? new_slot : 0;
    dst->created = dst->renamed_here = true;
    return 0;
}

// Publish before removing the source. A failed rename must not leave a .mhgu-commit that
// recovery could replay over a file put at the destination since the request.
static bool save_rename_publish(const Pending *q, const char *tmp) {
    int fd = open(tmp, O_RDWR | O_BINARY);
    if (fd < 0) return false;
    int flushed = fsync(fd), err = errno;
    if (close(fd) || flushed) { if (flushed) errno = err; return false; }
#ifdef _WIN32
    if (MoveFileExA(tmp, q->path, MOVEFILE_WRITE_THROUGH | (q->deleted ? MOVEFILE_REPLACE_EXISTING : 0))) return true;
    DWORD error = GetLastError();
    errno = error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS ? EEXIST : EIO;
    return false;
#else
    if (q->deleted) return rename(tmp, q->path) == 0;
    if (link(tmp, q->path) && (errno == EEXIST || !copy_file(tmp, q->path, O_EXCL))) return false;
    unlink(tmp);
    return true;
#endif
}

static bool save_rename_commit(const HostFs *fs, const bool *published) {
    bool ok = true;
    for (int i = 0; i < fs->npending; ++i) {
        const Pending *src = &fs->pending[i];
        if (src->created || !src->deleted || !save_rename_deferred(src)) continue;
        int dst = src->rename_to - 1;
        if (fs->pending[dst].created && !published[dst]) { ok = false; continue; }
        if (unlink(src->path) && errno != ENOENT) {
            LOG("[fs] commit rename: keeping %s (%s)\n", src->path, strerror(errno));
            ok = false;
        }
    }
    return ok;
}
#endif
