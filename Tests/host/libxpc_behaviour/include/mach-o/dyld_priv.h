/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MACH_O_DYLD_PRIV_H
#define MACH_O_DYLD_PRIV_H

struct mach_header;

void _dyld_register_for_bulk_image_loads(void (*function)(unsigned int count,
                                                          const struct mach_header *headers[],
                                                          const char *paths[]));

#endif
