/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LISTING_H
#define LISTING_H

#include "model.h"

/* Writes a line for each name to a new file; compares such a file with a mounted volume, and says
   what differs. Both return 0 when all is well. */
int listing_write(const struct model *m, const char *to);
int listing_compare(const char *from, const char *root);

#endif
