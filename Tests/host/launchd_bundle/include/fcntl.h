/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Linux has no open for searching or running alone; O_PATH comes closest. */

#include_next <fcntl.h>

#ifndef O_EXEC
#define O_EXEC O_PATH
#endif
