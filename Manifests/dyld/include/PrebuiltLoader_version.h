/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Build-time header dyld/PrebuiltLoader.cpp includes instead of computing
 * the prebuilt-loader version. Apple's build-scripts/prebuilt-loader-hash.sh
 * hashes the record layout of PrebuiltLoader and its holders as dumped by
 * Apple's clang against the macOS SDK headers (xcrun, -cc1 -fdump-record-layouts);
 * neither exists off macOS. GRAPHYX sets its own constant for the layout it
 * compiles (dyld 1378, layout revision 1) and bumps it whenever an
 * incompatible field of PrebuiltLoader or PrebuiltLoaderSet changes.
 */
#define PREBUILTLOADER_VERSION 0x13780001
