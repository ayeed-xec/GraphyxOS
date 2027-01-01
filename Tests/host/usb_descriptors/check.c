/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <stdio.h>
#include <string.h>

#include "walk.h"

static int checks, failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            printf("check.c:%d: failed: %s\n", __LINE__, #condition);                              \
        }                                                                                          \
    } while (0)

/* A boot keyboard (HID 1.11, appendix E). */
static const uint8_t keyboard[] = {
    9, 2,    34,   0, 1, 1, 0,  0xa0, 50, /* configuration */
    9, 4,    0,    0, 1, 3, 1,  1,    0,  /* interface */
    9, 0x21, 11,   1, 0, 1, 34, 63,   0,  /* HID: one report descriptor of 63 bytes */
    7, 5,    0x81, 3, 8, 0, 10,           /* endpoint */
};
enum { kInterfaceAt = 9, kHIDAt = 18, kEndpointAt = 27 };

static struct found with(size_t at, uint8_t value, size_t size)
{
    uint8_t bytes[sizeof(keyboard) + 16] = {0};

    memcpy(bytes, keyboard, sizeof(keyboard));
    bytes[at] = value;
    return walk_configuration(bytes, size);
}

static void configurations(void)
{
    const size_t all = sizeof(keyboard);
    struct found found = walk_configuration(keyboard, all);

    CHECK(found.length == all && found.interfaces == 1 && found.endpoints == 1 && found.owned == 1);
    /* Every length that may come, down to none: whole descriptors are kept. */
    for (size_t size = 0; size <= all; size++) {
        const unsigned int want = size < 9     ? 0
                                  : size < 18  ? 9
                                  : size < 27  ? 18
                                  : size < all ? 27
                                               : 34;

        CHECK(walk_configuration(keyboard, size).length == want);
    }
    /* A total of more or less than came. */
    CHECK(with(2, 200, all).length == all);
    CHECK(with(3, 0xff, all).length == all);
    CHECK(with(2, 27, all).length == 27);
    CHECK(with(2, 0, all).length == 0);
    CHECK(with(2, 8, all).length == 0);
    /* Every type with each length it may claim: what the family reads of it is there. */
    for (unsigned int type = 0; type < 256; type++) {
        for (uint8_t length = 2; length < 10; length++) {
            uint8_t bytes[9 + 9] = {9, 2, 0, 0, 1, 1, 0, 0xa0, 50};

            bytes[2] = (uint8_t)(9 + length);
            bytes[9] = length;
            bytes[10] = (uint8_t)type;
            (void)walk_configuration(bytes, 9u + length);
        }
    }
    /* Zeros after the last one. */
    CHECK(with(2, 50, all + 16).length == all);
    /* Not a configuration, or one that is too short. */
    CHECK(with(1, 4, all).length == 0);
    CHECK(with(0, 8, all).length == 0);
    CHECK(with(0, 0, all).length == 0);
    CHECK(with(0, 255, all).length == 0);
    /* A descriptor of no length, of one byte, without room for what it is, or over the end. */
    CHECK(with(kInterfaceAt, 0, all).length == 9);
    CHECK(with(kInterfaceAt, 1, all).length == 9);
    CHECK(with(kInterfaceAt, 8, all).length == 9);
    CHECK(with(kInterfaceAt, 255, all).length == 9);
    CHECK(with(kEndpointAt, 6, all).length == 27);
    CHECK(with(kEndpointAt, 8, all).length == 27);
    /* One of a kind nobody knows is stepped over. */
    CHECK(with(kHIDAt + 1, 0x77, all).length == all);
}

static void owned(void)
{
    const size_t all = sizeof(keyboard);

    CHECK(with(kHIDAt + 5, 0, all).owned == 0);
    CHECK(with(kHIDAt + 5, 2, all).owned == 1);
    CHECK(with(kHIDAt + 5, 255, all).owned == 1);
    CHECK(with(kHIDAt, 9 + 7, all).owned == 1); /* takes the endpoint for its own, and no more */
    CHECK(with(kHIDAt, 5, all).owned == 0);
    CHECK(with(kHIDAt, 2, all).owned == 0);
}

static void strings(void)
{
    static const uint8_t name[] = {8, 3, 'U', 0, 'S', 0, 'B', 0};
    uint8_t bytes[sizeof(name)];

    CHECK(walk_string(name, 8) == 3);
    CHECK(walk_string(name, 7) == 2);
    CHECK(walk_string(name, 3) == 0);
    CHECK(walk_string(name, 1) == 0);
    CHECK(walk_string(name, 0) == 0);
    for (int length = 0; length < 256; length++) {
        const size_t used = length > 8 ? 8 : (size_t)length;

        memcpy(bytes, name, sizeof(name));
        bytes[0] = (uint8_t)length;
        CHECK(walk_string(bytes, 8) == (used < 4 ? 0 : used / 2 - 1));
    }
}

int main(void)
{
    configurations();
    owned();
    strings();
    printf("usb_descriptors: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
