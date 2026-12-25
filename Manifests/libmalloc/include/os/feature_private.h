/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Stand-in for <os/feature_private.h>, which no pinned tree carries.
 * GRAPHYX has no feature-flag service yet, so every feature reports its
 * caller-supplied default. Signatures follow libmalloc's uses:
 * os_feature_enabled_simple(<subsystem>, <Feature>, <default>).
 */
#ifndef OS_FEATURE_PRIVATE_H
#define OS_FEATURE_PRIVATE_H
#define os_feature_enabled_simple(subsystem, feature, def) (def)
#endif
