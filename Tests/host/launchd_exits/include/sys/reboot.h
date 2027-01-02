/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Kernel/xnu/bsd/sys/reboot.h. Nothing here can reach the system that runs the test. */

#ifndef MODEL_REBOOT_H
#define MODEL_REBOOT_H

#define RB_AUTOBOOT 0
#define RB_NOSYNC 0x04
#define RB_HALT 0x08
#define RB_QUICK 0x400

#define reboot model_reboot
int model_reboot(int howto);

#endif
