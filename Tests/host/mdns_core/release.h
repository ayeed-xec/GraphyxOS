/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef RELEASE_H
#define RELEASE_H

#include "mDNSEmbeddedAPI.h"

/* Frees what the core keeps until its process ends, after mDNS_FinalExit(). */
void release_core(mDNS *m);

#endif
