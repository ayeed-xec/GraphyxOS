/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <sandbox/private.h>: the private sandbox_check() dyld calls.
 * Clean-room header from the published dyld sources; see
 * Docs/spec/sandbox-private.md.
 */
#ifndef _SANDBOX_PRIVATE_H_
#define _SANDBOX_PRIVATE_H_

#ifdef __cplusplus
extern "C" {
#endif

enum sandbox_filter_type {
    SANDBOX_FILTER_NONE = 0,
    SANDBOX_FILTER_PATH = 1,
    SANDBOX_FILTER_SYSCALL_NUMBER = 10,
};

#define SANDBOX_CHECK_NO_REPORT (1 << 8)

/* The pid argument is pid_t (int on Darwin); int avoids a sys/types.h include. */
int sandbox_check(int pid, const char *operation, enum sandbox_filter_type type, ...);

#ifdef __cplusplus
}
#endif

#endif /* _SANDBOX_PRIVATE_H_ */
