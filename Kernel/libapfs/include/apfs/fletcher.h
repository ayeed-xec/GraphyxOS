/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_FLETCHER_H
#define APFS_FLETCHER_H

#include <stddef.h>
#include <stdint.h>

uint64_t apfs_fletcher64(const void *data, size_t len);

#endif
