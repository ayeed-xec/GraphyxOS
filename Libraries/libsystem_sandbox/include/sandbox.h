/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <sandbox.h> for libsystem_sandbox: the process-sandbox entry points
 * declared by Apple's sandbox_init(3) manual page and called from the
 * Frameworks/Security sources. See Docs/spec/libsystem_sandbox.md.
 */

#ifndef _SANDBOX_H_
#define _SANDBOX_H_

#include <mach/message.h>
#include <stdint.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

int sandbox_init(const char *profile, uint64_t flags, char **errorbuf);
int sandbox_init_with_parameters(const char *profile, uint64_t flags,
                                 const char *const parameters[], char **errorbuf);
void sandbox_free_error(char *errorbuf);

char *sandbox_extension_issue_file(const char *extension_class, const char *path, uint32_t flags);

int sandbox_check(pid_t pid, const char *operation, int type, ...);
int sandbox_check_by_audit_token(audit_token_t audit_token, const char *operation, int type, ...);

__END_DECLS

#endif /* _SANDBOX_H_ */
