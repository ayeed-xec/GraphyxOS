/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test for libsystem_coreservices: compiles src/dirhelper.c with the
 * host compiler and checks the paths, creation and errors of Behavior 2-3
 * under a temporary $HOME (Docs/spec/libsystem_coreservices.md).
 */

#include <dirhelper_priv.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int failures;
static char home[256];

#define CHECK(cond, what)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL: %s\n", what);                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static int is_dir(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int main(void)
{
    char path[256];
    char expected[256];
    struct stat st;

    if (snprintf(home, sizeof(home), "%s/host-home",
                 getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") >= (int)sizeof(home)) {
        fprintf(stderr, "home path too long\n");
        return 1;
    }
    setenv("HOME", home, 1);

    CHECK(_set_user_dir_suffix("com.apple.example") == true, "set suffix");
    CHECK(_set_user_dir_suffix(NULL) == false, "reject NULL suffix");
    CHECK(_set_user_dir_suffix("") == false, "reject empty suffix");
    CHECK(_set_user_dir_suffix("a/b") == false, "reject slash suffix");
    CHECK(_set_user_dir_suffix("..") == false, "reject dot-dot suffix");

    CHECK(_dirhelper(DIRHELPER_USER_LOCAL, path, sizeof(path)) == path, "local returns path");
    snprintf(expected, sizeof(expected), "%s/.dirhelper/0", home);
    CHECK(strcmp(path, expected) == 0, "local path");
    CHECK(is_dir(path), "local directory created");
    CHECK((stat(path, &st) == 0 && (st.st_mode & 0777) == 0700), "local directory mode 0700");

    CHECK(_dirhelper(DIRHELPER_USER_LOCAL_TEMP, path, sizeof(path)) == path, "temp returns path");
    snprintf(expected, sizeof(expected), "%s/.dirhelper/T/com.apple.example", home);
    CHECK(strcmp(path, expected) == 0, "temp path with suffix");
    CHECK(is_dir(path), "temp directory created");

    CHECK(_dirhelper(DIRHELPER_USER_LOCAL_CACHE, path, sizeof(path)) == path, "cache returns path");
    snprintf(expected, sizeof(expected), "%s/.dirhelper/C/com.apple.example", home);
    CHECK(strcmp(path, expected) == 0, "cache path with suffix");
    CHECK(is_dir(path), "cache directory created");

    errno = 0;
    CHECK(_dirhelper((dirhelper_which_t)99, path, sizeof(path)) == NULL && errno == EINVAL,
          "bad which returns EINVAL");
    errno = 0;
    CHECK(_dirhelper(DIRHELPER_USER_LOCAL, path, 4) == NULL && errno == ERANGE,
          "short buffer returns ERANGE");
    _libcoreservices_fork_child();

    if (failures != 0) {
        fprintf(stderr, "libsystem_coreservices host: %d failures\n", failures);
        return 1;
    }
    printf("libsystem_coreservices host: ok\n");
    return 0;
}
