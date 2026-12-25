/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test for libsystem_sandbox: compiles src/sandbox.c with the host
 * compiler and checks the return value and errno of every entry point
 * (Docs/spec/libsystem_sandbox.md, Behavior 1-4).
 */

#include <sandbox.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond, what)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL: %s\n", what);                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

int main(void)
{
    char *error = NULL;
    const char *parameters[] = {"HOME", "/tmp", NULL};
    audit_token_t token;
    int ret;

    memset(&token, 0, sizeof(token));

    errno = 0;
    ret = sandbox_init("com.apple.example", 0, &error);
    CHECK(ret == -1, "sandbox_init returns -1");
    CHECK(errno == ENOTSUP, "sandbox_init sets ENOTSUP");
    CHECK(error != NULL && strstr(error, "no sandbox policy") != NULL,
          "sandbox_init stores the reason");
    sandbox_free_error(error);
    sandbox_free_error(NULL);

    error = NULL;
    errno = 0;
    ret = sandbox_init_with_parameters("com.apple.example", 0, parameters, &error);
    CHECK(ret == -1, "sandbox_init_with_parameters returns -1");
    CHECK(errno == ENOTSUP, "sandbox_init_with_parameters sets ENOTSUP");
    CHECK(error != NULL, "sandbox_init_with_parameters stores the reason");
    sandbox_free_error(error);

    errno = 0;
    CHECK(sandbox_extension_issue_file("com.apple.security.foo", "/tmp", 0) == NULL,
          "sandbox_extension_issue_file returns NULL");
    CHECK(errno == ENOTSUP, "sandbox_extension_issue_file sets ENOTSUP");

    CHECK(sandbox_check(0, "file-read-data", 0, "/tmp") == 0, "sandbox_check permits");
    CHECK(sandbox_check_by_audit_token(token, "file-read-data", 0, "/tmp") == 0,
          "sandbox_check_by_audit_token permits");

    if (failures != 0) {
        fprintf(stderr, "libsystem_sandbox host: %d failures\n", failures);
        return 1;
    }
    printf("libsystem_sandbox host: ok\n");
    return 0;
}
