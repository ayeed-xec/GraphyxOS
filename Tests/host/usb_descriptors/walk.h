/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The family's ways through a device's descriptors, on a buffer of exactly their length, so that
   the sanitizer sees a read beyond it. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* What walking a configuration found. */
struct found {
    unsigned int length; /* what the check left of it, 0 for nothing */
    unsigned int interfaces;
    unsigned int endpoints;
    unsigned int owned; /* descriptors of all HID descriptors */
};

struct found walk_configuration(const uint8_t *bytes, size_t size);

/* The text of a string descriptor of which `got` bytes came, in 16 bit units. */
size_t walk_string(const uint8_t *bytes, size_t got);
