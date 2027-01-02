/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * libFuzzer: the first byte says who asks, on which port and when a waiter is
 * answered; the rest is the request. world_end judges what is left behind.
 */

#include "control_check.h"
#include "control_wire.h"
#include "samples.h"

#include <stdlib.h>
#include <string.h>

int checks;
int failures;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/*
 * The same bytes as a plain value by itself, and as a message with one under the keys of the
 * requests for event streams. What is accepted lies inside the bytes and is accepted again.
 */
static void plain_values(const unsigned char *bytes, size_t size)
{
    static const char *const keys[] = {"descriptor", "payload"};
    struct control_view view;

    (void)control_check_plain(bytes, size, 8, 4096);
    (void)control_check_plain(bytes, size, CONTROL_DEPTH_MAX, size);
    if (control_view_init(&view, bytes, size) != 0) {
        return;
    }
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const unsigned char *value = NULL;
        size_t length = 0;

        if (control_get_plain(&view, keys[i], 8, 4096, &value, &length) == 0 &&
            (value < bytes || length > size || (size_t)(value - bytes) > size - length ||
             control_check_plain(value, length, 8, 4096) != 0)) {
            abort();
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const uid_t uids[] = {0, 0, 501, 502};
    static struct world w;
    unsigned char *copy;

    if (size == 0) {
        return 0;
    }
    /* A copy of its own size, so that one byte too far is seen. */
    copy = malloc(size - 1 > 0 ? size - 1 : 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, data + 1, size - 1);
    sample_world(&w);
    w.when = (data[0] & 0x10) != 0 ? WAIT_LATER : WAIT_NOW;
    w.unready = (data[0] & 0x10) != 0;
    (void)world_send(&w, copy, size - 1, uids[data[0] & 3], (data[0] >> 2) & 3);
    world_end(&w);
    plain_values(copy, size - 1);
    free(copy);
    if (failures != 0) {
        abort();
    }
    return 0;
}
