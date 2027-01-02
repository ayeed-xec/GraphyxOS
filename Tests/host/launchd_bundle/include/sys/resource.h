/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What xpcproxy uses of Kernel/xnu/bsd/sys/resource.h that Linux does not have. */

#include_next <sys/resource.h>

#ifndef IOPOL_TYPE_DISK
#define IOPOL_TYPE_DISK 0
#define IOPOL_SCOPE_PROCESS 0
#define IOPOL_SCOPE_DARWIN_BG 2
#define IOPOL_THROTTLE 3

int setiopolicy_np(int type, int scope, int policy);
#endif
