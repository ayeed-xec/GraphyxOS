/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#pragma once
#include <IOHIDDescriptorParser.h>

struct walk {
    OSStatus status;
    HIDCapabilities caps;
    UInt32 first_usage; /* of the first collection below the virtual one */
};

/*
 * Parse a descriptor and read all that IOHIDElementContainer reads of it. The
 * descriptor is copied to memory of its exact size first, so that a read
 * behind its end is seen.
 */
struct walk walk_descriptor(const void *descriptor, size_t length);
