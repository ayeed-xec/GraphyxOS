/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation — the umbrella header.
 *
 * Include paths are quoted on purpose: Tools/ci/check-arch.sh compiles every
 * Frameworks/*/
src /*.c with -nostdinc and a fixed list of seam headers that
     * predates this framework, so the public headers must resolve each other
     * relative to themselves and sources include the umbrella by relative path.
     */
#ifndef COREFOUNDATION_H
#define COREFOUNDATION_H

#include "CFBase.h"
#include "CFString.h"

#endif /* COREFOUNDATION_H */
