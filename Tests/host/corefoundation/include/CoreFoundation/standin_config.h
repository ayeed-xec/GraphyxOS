// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How a Linux or macOS host reads the tree's own Core Foundation headers. Each header beside this
// one includes this file and then the real header, so no declaration is written twice and none can
// drift from the framework.
#ifndef COREFOUNDATION_STANDIN_CONFIG_H
#define COREFOUNDATION_STANDIN_CONFIG_H

// The framework is built without the Swift runtime (patch 0006): a 16-byte CFRuntimeBase, and
// CFSTR through the compiler's constant strings.
#ifndef DEPLOYMENT_RUNTIME_SWIFT
#define DEPLOYMENT_RUNTIME_SWIFT 0
#endif

// clang defines this macro and gcc does not; the headers stop without it.
#if !defined(__LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define __LITTLE_ENDIAN__ 1
#endif

#endif
