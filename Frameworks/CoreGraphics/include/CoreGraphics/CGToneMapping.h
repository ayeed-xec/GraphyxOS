/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGTONEMAPPING_H
#define COREGRAPHICS_CGTONEMAPPING_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreGraphics/CGBase.h>

/* How a picture with brighter whites than the destination is fitted to it. The documentation
 * names the methods and not their values, so they wait for coregraphics/types:enum (claim 12). */
typedef uint32_t CGToneMapping;

/* A method and its options. Incomplete until coregraphics/types:layout gives the order of the
 * fields, so nothing can be built with a layout that is a guess. */
typedef struct CGContentToneMappingInfo CGContentToneMappingInfo;

#endif
