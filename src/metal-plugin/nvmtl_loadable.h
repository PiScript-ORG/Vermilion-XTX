/* SPDX-License-Identifier: MIT
 * nvmtl_loadable.h: which files the plugin and the video decoder may load code from. Both live inside other people's programs,
 * some of which may use the camera or read private folders. Whoever starts such a program chooses its environment, so a
 * library named there would run with that program's rights. A name from the environment therefore counts only when nobody but
 * root could have put the file there: a plain file, root's, writable by nobody else, and the same for every directory above
 * it, without a symbolic link on the way. Plain C, tests/mock/loadable_test.sh runs it.
 */
#ifndef NVMTL_LOADABLE_H
#define NVMTL_LOADABLE_H
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef NVMTL_LSTAT
#define NVMTL_LSTAT lstat      /* the test has its own */
#endif

static inline bool nvmtl_root_only_kind(const char *path, bool dir) {
    char p[1024];
    struct stat st;
    const size_t n = path ? strlen(path) : 0;
    if (!n || n >= sizeof p || path[0] != '/') return false;
    memcpy(p, path, n + 1);
    if (NVMTL_LSTAT(p, &st) != 0 || !(dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)) || st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH))) return false;
    for (;;) {
        char *cut = strrchr(p, '/');
        if (!strcmp(cut, "/..") || !strcmp(cut, "/.")) return false;
        if (cut == p) break;
        *cut = 0;
        if (NVMTL_LSTAT(p, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH))) return false;
    }
    return NVMTL_LSTAT("/", &st) == 0 && st.st_uid == 0 && !(st.st_mode & (S_IWGRP | S_IWOTH));
}
static inline bool nvmtl_loadable_root_only(const char *path) { return nvmtl_root_only_kind(path, false); }
/* The value of the variable when it names such a file (a directory: nvmtl_env_dir), else NULL = as if it were not set. */
static inline const char *nvmtl_env_lib(const char *name) { const char *v = getenv(name); return nvmtl_root_only_kind(v, false) ? v : NULL; }
static inline const char *nvmtl_env_dir(const char *name) { const char *v = getenv(name); return nvmtl_root_only_kind(v, true) ? v : NULL; }
#endif
