// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef CORESERVICES_PROBE_H
#define CORESERVICES_PROBE_H

#include <CoreServices/CoreServices.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "../probe.h"

__asm__(".linker_option \"-framework\", \"CoreServices\"");

// Many of the calls that programs still bind are deprecated.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#define TEXT_SIZE 4096

// The text of a CFString in `out`; names of the system are ASCII, and so short.
static inline const char *text_of(CFStringRef string, char out[TEXT_SIZE])
{
    if (string == NULL)
        return "null";
    if (!CFStringGetCString(string, out, TEXT_SIZE, kCFStringEncodingUTF8))
        return "no-text";
    return out;
}

static inline const char *hex_of(const void *data, size_t length, char out[TEXT_SIZE])
{
    const unsigned char *bytes = data;
    size_t at = 0;
    for (size_t i = 0; i < length && at + 3 < TEXT_SIZE; i++)
        at += (size_t)snprintf(out + at, TEXT_SIZE - at, "%02x", bytes[i]);
    out[at] = '\0';
    return at == 0 ? "-" : out;
}

static inline double now_ms(void)
{
    return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6;
}

#endif
