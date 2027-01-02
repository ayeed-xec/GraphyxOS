/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* <sys/reboot.h> of xnu for Linux, whose own has other flags. run.sh compares the numbers. */

#ifndef MODEL_SYS_REBOOT_H
#define MODEL_SYS_REBOOT_H

#define RB_AUTOBOOT 0
#define RB_ASKNAME 0x01
#define RB_SINGLE 0x02
#define RB_NOSYNC 0x04
#define RB_HALT 0x08
#define RB_SAFEBOOT 0x100
#define RB_UPSDELAY 0x200
#define RB_QUICK 0x400
#define RB_PANIC 0x800

#endif
