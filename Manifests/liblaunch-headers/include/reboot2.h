/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <reboot2.h>, which Apple does not publish. What reboot(8) and shutdown(8) of
 * system_cmds do with the call is all that is known of it: it takes the flags of
 * reboot(2) and returns NULL when launchd has begun to take the system down. shutdown.c
 * has those flags from this header alone, so it includes <sys/reboot.h>.
 */
#ifndef _REBOOT2_H_
#define _REBOOT2_H_

#include <sys/reboot.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * RB_AUTOBOOT or RB_HALT of <sys/reboot.h>. Any other flag is ENOTSUP, as launchd cannot do
 * what it asks for. The system is still up when this returns. Not NULL is a failure, whose
 * reason is in errno; the value itself means nothing.
 */
void *reboot3(int howto);

#ifdef __cplusplus
}
#endif

#endif /* _REBOOT2_H_ */
