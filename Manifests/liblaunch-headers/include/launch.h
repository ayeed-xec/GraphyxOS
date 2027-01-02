/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <launch.h>: launch_activate_socket(3). The function is in libxpc
 * (Docs/spec/launchd.md, "Sockets").
 */

#ifndef __XPC_LAUNCH_H__
#define __XPC_LAUNCH_H__

#include <stddef.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

/*
 * The sockets that the property list of the calling job has under the name. The array is the
 * caller's to free, the descriptors to close. 0, or ENOENT, ESRCH, EALREADY, ENOMEM.
 */
int launch_activate_socket(const char *__name, int **__fds, size_t *__cnt);

__END_DECLS

#endif
