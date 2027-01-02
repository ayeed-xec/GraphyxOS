/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Who sent a message, from the audit token that the kernel puts at its end.
 * macOS has this function in libbsm, which the system does not have yet.
 */

#ifndef AUDIT_TOKEN_H
#define AUDIT_TOKEN_H

#include <mach/message.h>
#include <sys/types.h>

/* Any pointer may be NULL. */
static inline void audit_token_to_au32(audit_token_t token, uid_t *auid, uid_t *euid, gid_t *egid,
                                       uid_t *ruid, gid_t *rgid, pid_t *pid, pid_t *asid, void *tid)
{
    /* In the order of set_security_token_task_internal() of the kernel. */
    if (auid != NULL)
        *auid = token.val[0];
    if (euid != NULL)
        *euid = token.val[1];
    if (egid != NULL)
        *egid = token.val[2];
    if (ruid != NULL)
        *ruid = token.val[3];
    if (rgid != NULL)
        *rgid = token.val[4];
    if (pid != NULL)
        *pid = (pid_t)token.val[5];
    if (asid != NULL)
        *asid = (pid_t)token.val[6];
    (void)tid;
}

#endif
