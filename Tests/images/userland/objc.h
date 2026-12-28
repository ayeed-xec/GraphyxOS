/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OBJC_TEST_H
#define OBJC_TEST_H

#include "check.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Each is in a file of its own, for the language or the flags it needs, and gives
 * the number of its checks that failed. */
int arc_checks(void);
int exception_checks(void);

/* The number of Counted objects that are alive. */
extern int counted_alive;

#ifdef __cplusplus
}
#endif

#endif
