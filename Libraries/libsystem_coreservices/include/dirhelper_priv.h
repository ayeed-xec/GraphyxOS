/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <dirhelper_priv.h> for libsystem_coreservices: the per-user directory
 * entry points declared by their callers and Apple's dirhelper(8) manual
 * page. See Docs/spec/libsystem_coreservices.md.
 */

#ifndef _DIRHELPER_PRIV_H_
#define _DIRHELPER_PRIV_H_

#include <stdbool.h>
#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

typedef enum {
    DIRHELPER_USER_LOCAL = 0,
    DIRHELPER_USER_LOCAL_TEMP,
    DIRHELPER_USER_LOCAL_CACHE,
    DIRHELPER_USER_LOCAL_LAST = DIRHELPER_USER_LOCAL_CACHE
} dirhelper_which_t;

char *_dirhelper(dirhelper_which_t which, char *path, size_t pathlen);
bool _set_user_dir_suffix(const char *user_dir_suffix);
void _libcoreservices_fork_child(void);

__END_DECLS

#endif /* _DIRHELPER_PRIV_H_ */
