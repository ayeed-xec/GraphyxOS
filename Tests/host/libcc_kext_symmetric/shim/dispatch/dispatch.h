/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* ccGlobals.h declares a function over these; the cipher files never call it. */
#pragma once

typedef long dispatch_once_t;
typedef void (*dispatch_function_t)(void *);

void dispatch_once_f(dispatch_once_t *once, void *context, dispatch_function_t function);
