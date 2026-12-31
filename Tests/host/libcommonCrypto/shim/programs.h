/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the published programs take from headers and debugging aids that only
 * macOS has. Compiled into them alone, never into the library's sources. */
#pragma once

#include "../../libcc_kext_symmetric/shim/test_host.h"
#include <assert.h>

/* CommonRSA.c prints a key this way when its own check of it has failed. */
#define ccrsa_dump_full_key(key) ((void)(key))
