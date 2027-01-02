/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* reboot.c of system_cmds with its patches, and with the calls of fakes.h. */

#include "fakes.h"

#define main reboot_main
#include "reboot/reboot.c"
