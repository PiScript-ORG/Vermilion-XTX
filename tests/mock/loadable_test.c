/* SPDX-License-Identifier: MIT */
/* loadable_test.c: which files the plugin may load code from when the environment names them (nvmtl_loadable.h), on a made-up
 * file system. Run by tests/mock/loadable_test.sh. */
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
static int fake_lstat(const char *p, struct stat *st);
#define NVMTL_LSTAT fake_lstat
#include "nvmtl_loadable.h"

static struct { const char *path; mode_t mode; uid_t uid; } fs[] = {
    {"/", S_IFDIR | 0755, 0}, {"/Library", S_IFDIR | 0755, 0}, {"/Library/G", S_IFDIR | 0755, 0}, {"/Library/G/good.dylib", S_IFREG | 0644, 0},
    {"/Library/G/users.dylib", S_IFREG | 0644, 501}, {"/Library/G/group.dylib", S_IFREG | 0664, 0}, {"/Library/G/world.dylib", S_IFREG | 0646, 0},
    {"/Library/G/link.dylib", S_IFLNK | 0755, 0}, {"/Library/G/fifo.dylib", S_IFIFO | 0644, 0},
    {"/Users", S_IFDIR | 0755, 0}, {"/Users/u", S_IFDIR | 0755, 501}, {"/Users/u/d", S_IFDIR | 0755, 0}, {"/Users/u/d/roots.dylib", S_IFREG | 0644, 0}, {"/Users/u/evil.dylib", S_IFREG | 0644, 501},
    {"/tmp", S_IFDIR | 01777, 0}, {"/tmp/d", S_IFDIR | 0755, 0}, {"/tmp/d/x.dylib", S_IFREG | 0644, 0}, {"/tmp/y.dylib", S_IFREG | 0644, 0},
    {"/grp", S_IFDIR | 0775, 0}, {"/grp/d", S_IFDIR | 0755, 0}, {"/grp/d/x.dylib", S_IFREG | 0644, 0},
    {"rel.dylib", S_IFREG | 0644, 0}, {"/ln", S_IFLNK | 0755, 0}, {"/ln/x.dylib", S_IFREG | 0644, 0}, {"/top.dylib", S_IFREG | 0644, 0},
    {"/Library/G/..", S_IFDIR | 0755, 0}, {"/Library/G/../G", S_IFDIR | 0755, 0}, {"/Library/G/../G/good.dylib", S_IFREG | 0644, 0},
};
static int fake_lstat(const char *p, struct stat *st)
{
    memset(st, 0, sizeof *st);
    for (unsigned i = 0; i < sizeof fs / sizeof *fs; i++) if (!strcmp(fs[i].path, p)) { st->st_mode = fs[i].mode; st->st_uid = fs[i].uid; return 0; }
    errno = ENOENT;
    return -1;
}
static int passed, failed;
static void ok(const char *what, int c) { if (c) passed++; else { failed++; printf("FAIL  %s\n", what); } }
int main(void)
{
    ok("root's file in root's folders", nvmtl_loadable_root_only("/Library/G/good.dylib") && nvmtl_loadable_root_only("/top.dylib"));
    ok("somebody else's file", !nvmtl_loadable_root_only("/Library/G/users.dylib") && !nvmtl_loadable_root_only("/Users/u/evil.dylib"));
    ok("a file others may write", !nvmtl_loadable_root_only("/Library/G/group.dylib") && !nvmtl_loadable_root_only("/Library/G/world.dylib"));
    ok("not a plain file", !nvmtl_loadable_root_only("/Library/G/link.dylib") && !nvmtl_loadable_root_only("/Library/G/fifo.dylib") && !nvmtl_loadable_root_only("/Library/G"));
    ok("a folder further up that is not root's", !nvmtl_loadable_root_only("/Users/u/d/roots.dylib"));
    ok("a folder further up others may write", !nvmtl_loadable_root_only("/tmp/d/x.dylib") && !nvmtl_loadable_root_only("/tmp/y.dylib") && !nvmtl_loadable_root_only("/grp/d/x.dylib"));
    ok("a link on the way", !nvmtl_loadable_root_only("/ln/x.dylib")); ok("dots on the way", !nvmtl_loadable_root_only("/Library/G/../G/good.dylib"));
    ok("no full path", !nvmtl_loadable_root_only("good.dylib") && !nvmtl_loadable_root_only("rel.dylib") && !nvmtl_loadable_root_only("") && !nvmtl_loadable_root_only(NULL) && !nvmtl_loadable_root_only("/Library/G/none.dylib"));
    char big[3000]; memset(big, 'a', sizeof big); big[0] = '/'; big[2999] = 0; ok("a path without end", !nvmtl_loadable_root_only(big));
    fs[0].mode = S_IFDIR | 0777; ok("a disk anybody may write at the top", !nvmtl_loadable_root_only("/Library/G/good.dylib") && !nvmtl_loadable_root_only("/top.dylib")); fs[0].mode = S_IFDIR | 0755;
    unsetenv("T"); ok("not set", !nvmtl_env_lib("T") && !nvmtl_env_dir("T"));
    setenv("T", "/Library/G/good.dylib", 1); ok("set to a good one", nvmtl_env_lib("T") && !strcmp(nvmtl_env_lib("T"), "/Library/G/good.dylib") && !nvmtl_env_dir("T"));
    setenv("T", "/Users/u/evil.dylib", 1); ok("set to a bad one", !nvmtl_env_lib("T"));
    setenv("T", "/Library/G", 1); ok("a folder", nvmtl_env_dir("T") && !nvmtl_env_lib("T")); setenv("T", "/Users/u", 1); ok("a user's folder", !nvmtl_env_dir("T"));
    printf("RESULT: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
