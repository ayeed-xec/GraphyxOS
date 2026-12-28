/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <vproc_priv.h>: the vproc_gsk_t keys and vproc_swap_integer()
 * that dyld queries through launchd, and what nohup calls. Docs/spec/vproc-priv.md records the
 * interface and its sources (Apple's open-source launchd).
 */
#ifndef _VPROC_PRIV_H_
#define _VPROC_PRIV_H_

#include <stdint.h>
#include <vproc.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t vproc_flags_t;

/* The name of the session that work without a user interface runs in. */
#define VPROCMGR_SESSION_BACKGROUND "Background"

typedef enum {
    VPROC_GSK_ZERO,
    VPROC_GSK_LAST_EXIT_STATUS,
    VPROC_GSK_GLOBAL_ON_DEMAND,
    VPROC_GSK_MGR_UID,
    VPROC_GSK_MGR_PID,
    VPROC_GSK_IS_MANAGED,
    VPROC_GSK_MGR_NAME,
    VPROC_GSK_BASIC_KEEPALIVE,
    VPROC_GSK_START_INTERVAL,
    VPROC_GSK_IDLE_TIMEOUT,
    VPROC_GSK_EXIT_TIMEOUT,
    VPROC_GSK_ENVIRONMENT,
    VPROC_GSK_ALLJOBS,
    VPROC_GSK_GLOBAL_LOG_MASK,
    VPROC_GSK_GLOBAL_UMASK,
    VPROC_GSK_ABANDON_PROCESS_GROUP,
    VPROC_GSK_TRANSACTIONS_ENABLED,
    VPROC_GSK_WEIRD_BOOTSTRAP,
    VPROC_GSK_WAITFORDEBUGGER,
    VPROC_GSK_SECURITYSESSION,
    VPROC_GSK_SHUTDOWN_DEBUGGING,
    VPROC_GSK_VERBOSE_BOOT,
    VPROC_GSK_PERUSER_SUSPEND,
    VPROC_GSK_PERUSER_RESUME,
    VPROC_GSK_JOB_OVERRIDES_DB,
    VPROC_GSK_JOB_CACHE_DB,
    VPROC_GSK_EMBEDDEDROOTEQUIVALENT,
} vproc_gsk_t;

vproc_err_t vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *inval, int64_t *outval);
vproc_err_t _vprocmgr_detach_from_console(vproc_flags_t flags);

#ifdef __cplusplus
}
#endif

#endif /* _VPROC_PRIV_H_ */
