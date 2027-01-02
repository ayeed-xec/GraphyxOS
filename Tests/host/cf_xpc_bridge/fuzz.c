// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any bytes as the body of a message.
#include <stdlib.h>

#include "model.h"
#include "read.h"

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size)
{
    static int task;
    CFTypeRef object;

    if (task == 0) {
        task = task_create(100, 501, 20);
        task_enter(task);
    }
    object = read_message(from, size);
    if (object != NULL)
        CFRelease(object);
    if (cf_alive != 0)
        abort();
    return 0;
}
