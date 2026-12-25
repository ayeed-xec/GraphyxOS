/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libsystem_coreservices: per-user directory lookup for confstr(3) and
 * Framework/Security callers. The directories live under
 * ~/.dirhelper/{0,T,C}; an optional suffix set by
 * _set_user_dir_suffix adds T/<suffix> and C/<suffix>. There is no
 * dirhelper daemon, so the directories are created on demand with mode 0700
 * (Docs/spec/libsystem_coreservices.md, ADR-150).
 */

#include <dirhelper_priv.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char user_dir_suffix[128];

static int mkdir_p(const char *path, mode_t mode)
{
    char buf[PATH_MAX];
    size_t len = strlen(path);
    char *p;

    if (len == 0 || len >= sizeof(buf)) {
        errno = len == 0 ? EINVAL : ENAMETOOLONG;
        return -1;
    }
    memcpy(buf, path, len + 1);
    for (p = buf + 1; *p != '\0'; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(buf, mode) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(buf, mode) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

static int user_base(char *out, size_t len)
{
    const char *home = getenv("HOME");

    if (home == NULL || home[0] == '\0') {
        errno = ENOENT;
        return -1;
    }
    if (snprintf(out, len, "%s/.dirhelper", home) >= (int)len) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

char *_dirhelper(dirhelper_which_t which, char *path, size_t pathlen)
{
    const char *sub;
    char base[PATH_MAX];
    char full[PATH_MAX];
    int n;

    if (path == NULL || pathlen == 0) {
        errno = EINVAL;
        return NULL;
    }
    switch (which) {
    case DIRHELPER_USER_LOCAL:
        sub = "0";
        break;
    case DIRHELPER_USER_LOCAL_TEMP:
        sub = "T";
        break;
    case DIRHELPER_USER_LOCAL_CACHE:
        sub = "C";
        break;
    default:
        errno = EINVAL;
        return NULL;
    }
    if (user_base(base, sizeof(base)) != 0)
        return NULL;
    if (which != DIRHELPER_USER_LOCAL && user_dir_suffix[0] != '\0')
        n = snprintf(full, sizeof(full), "%s/%s/%s", base, sub, user_dir_suffix);
    else
        n = snprintf(full, sizeof(full), "%s/%s", base, sub);
    if (n < 0 || n >= (int)sizeof(full)) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    if ((size_t)n + 1 > pathlen) {
        errno = ERANGE;
        return NULL;
    }
    if (mkdir_p(base, 0700) != 0 || mkdir_p(full, 0700) != 0)
        return NULL;
    memcpy(path, full, (size_t)n + 1);
    return path;
}

bool _set_user_dir_suffix(const char *suffix)
{
    const char *s = suffix;

    if (s == NULL || s[0] == '\0') {
        errno = EINVAL;
        return false;
    }
    if (strlen(s) >= sizeof(user_dir_suffix) || strchr(s, '/') != NULL || strcmp(s, ".") == 0 ||
        strcmp(s, "..") == 0) {
        errno = EINVAL;
        return false;
    }
    memcpy(user_dir_suffix, s, strlen(s) + 1);
    return true;
}

void _libcoreservices_fork_child(void) {}
