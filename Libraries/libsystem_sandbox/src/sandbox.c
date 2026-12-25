/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libsystem_sandbox: applies no sandbox because this kernel has no sandbox
 * policy. Every request that would install a sandbox or issue an extension
 * fails; queries report the value an unsandboxed process gets. The reason
 * and the per-function results are ADR-149 and Docs/spec/libsystem_sandbox.md.
 */

#include <sandbox.h>

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static const char sandbox_no_policy[] = "sandbox: this kernel has no sandbox policy";

static int sandbox_refuse(char **errorbuf)
{
    errno = ENOTSUP;
    if (errorbuf != NULL) {
        *errorbuf = strdup(sandbox_no_policy);
        if (*errorbuf == NULL)
            errno = ENOMEM;
    }
    return -1;
}

int sandbox_init(const char *profile, uint64_t flags, char **errorbuf)
{
    (void)profile;
    (void)flags;
    return sandbox_refuse(errorbuf);
}

int sandbox_init_with_parameters(const char *profile, uint64_t flags,
                                 const char *const parameters[], char **errorbuf)
{
    (void)profile;
    (void)flags;
    (void)parameters;
    return sandbox_refuse(errorbuf);
}

void sandbox_free_error(char *errorbuf)
{
    free(errorbuf);
}

char *sandbox_extension_issue_file(const char *extension_class, const char *path, uint32_t flags)
{
    (void)extension_class;
    (void)path;
    (void)flags;
    errno = ENOTSUP;
    return NULL;
}

int sandbox_check(pid_t pid, const char *operation, int type, ...)
{
    (void)pid;
    (void)operation;
    (void)type;
    return 0;
}

int sandbox_check_by_audit_token(audit_token_t audit_token, const char *operation, int type, ...)
{
    (void)audit_token;
    (void)operation;
    (void)type;
    return 0;
}
