/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_BUNDLE_SUITE_H
#define LAUNCHD_BUNDLE_SUITE_H

#include "../launchd/check.h"

void run_bundle_tests(void);
void run_bundle_fuzzer(unsigned milliseconds, unsigned seed);
/* Builds real trees below directory and runs service from them; needs root. */
void run_proxy_tests(const char *directory, const char *service);

#endif
