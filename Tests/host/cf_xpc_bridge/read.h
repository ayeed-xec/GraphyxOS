// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <stddef.h>
#include <stdint.h>

// Reads the bytes of a message as libxpc does, turns the object into a CoreFoundation one and back,
// and asks powerd's checks about it. Aborts if anything does not hold. Returns what it was turned
// into, which the caller releases, or NULL.
CFTypeRef read_message(const uint8_t *from, size_t size);
