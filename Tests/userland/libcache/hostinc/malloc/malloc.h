/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host-test stand-in for <malloc/malloc.h>: the two purgeable calls. */

#ifndef _HOST_MALLOC_MALLOC_H_
#define _HOST_MALLOC_MALLOC_H_

int malloc_make_purgeable(void *ptr);
int malloc_make_nonpurgeable(void *ptr);

#endif
