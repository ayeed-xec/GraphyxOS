/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBPROC_H
#define LIBPROC_H

#include <stdint.h>

int proc_pidpath(int pid, void *buffer, uint32_t size);

#endif
