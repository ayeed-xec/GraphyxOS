/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <os/feature_private.h>, which no published tree carries. GRAPHYX declares no
 * feature flags (ADR-155), and a flag that nobody declared is off:
 * os_feature_enabled(<subsystem>, <feature>) is false, and
 * os_feature_enabled_simple(<subsystem>, <feature>, <default>) is what its
 * caller names.
 */
#ifndef OS_FEATURE_PRIVATE_H
#define OS_FEATURE_PRIVATE_H
#define os_feature_enabled(subsystem, feature) 0
#define os_feature_enabled_simple(subsystem, feature, def) (def)
#endif
