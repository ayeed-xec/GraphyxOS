// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any file as the service's settings. What is read is written again, and then reads the same.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "settings.h"

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    static struct settings first, second;
    if (!settings_read(&first, (const char *)bytes, size)) {
        return 0;
    }
    char text[SETTINGS_MOST];
    const size_t length = settings_write(&first, text);
    if (length >= SETTINGS_MOST || !settings_read(&second, text, length) ||
        memcmp(&first, &second, sizeof first) != 0) {
        abort();
    }
    return 0;
}
