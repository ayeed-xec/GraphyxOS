/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* C++, as in the kernel: C has no typeof of a bit-field, which the macros use.

   Set every field of every HID event as macOS was asked to (probe R130) and compare the
   size of the event and the bytes that change with what macOS answered. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "IOHIDEventData.h"

enum { prefix = sizeof(IOHIDSystemQueueElement), most = 256, line_length = 512 };

/* macOS has these types, no header that is published has their layout, and we use none. */
static int without_layout(unsigned type)
{
    return type >= 40 && type <= 42;
}

static size_t size_of(unsigned type)
{
    size_t size = 0;
    IOHIDEventGetSize(type, size);
    return size;
}

static void set_integer(void *event, unsigned type, uint32_t key, int32_t value)
{
    switch (type) {
        IOHIDEventSetIntegerFieldsMacro(event, key);
    }
}

static void set_double(void *event, unsigned type, uint32_t key, double value)
{
    switch (type) {
        IOHIDEventSetDoubleFieldsMacro(event, key);
    }
}

enum change { one, all, real };

/* The changed bytes, written as the probe writes them. */
static void describe(char *text, size_t room, unsigned type, unsigned index, enum change change)
{
    alignas(8) unsigned char event[most] = {};
    size_t const size = size_of(type);
    uint32_t const key = type << 16 | index;
    size_t used = 0;

    if (change == real)
        set_double(event, type, key, 1.0);
    else
        set_integer(event, type, key, change == one ? 1 : -1);
    text[0] = 0;
    for (size_t i = 0; i < size; i++) {
        if (!event[i])
            continue;
        used += (size_t)snprintf(text + used, room - used, "%s%zu:", used ? "," : "", prefix + i);
        for (; i < size && event[i]; i++)
            used += (size_t)snprintf(text + used, room - used, "%02x", event[i]);
    }
    if (!used)
        snprintf(text, room, "none");
}

int main(int argc, char **argv)
{
    static char const *const names[] = {"one", "all", "float"};
    char line[line_length];
    int events = 0, fields = 0, failed = 0, section = 0;
    FILE *const file = argc == 2 ? fopen(argv[1], "r") : NULL;

    if (!file) {
        fprintf(stderr, "usage: check <probe results>\n");
        return 2;
    }
    while (fgets(line, sizeof(line), file)) {
        unsigned type, index, length;
        char seen[3][line_length], ours[line_length];

        /* The arm64 section only: the other one ran under Rosetta. */
        if (strncmp(line, "== probe ", 9) == 0)
            section = strstr(line, "iokit/hid-events arch=arm64 translated=0") != NULL;
        if (!section)
            continue;
        /* The event begins with its size, after the prefix. The serialized form of types 4,
           11 and 17 is longer than that; what IOKit adds there is not in the event. */
        if (sscanf(line, "bytes type=%u offset=0 hex=%*56c%8x", &type, &length) == 2) {
            events++;
            size_t const size = size_of(type);
            length = __builtin_bswap32(length);
            if (without_layout(type) ? size != 0 : size != length) {
                printf("FAIL type %u: %zu bytes, macOS has %u\n", type, size, length);
                failed++;
            }
        }
        else if (sscanf(line, "field type=%u index=%u one=%511s all=%511s float=%511s", &type,
                        &index, seen[one], seen[all], seen[real]) == 5) {
            if (without_layout(type))
                continue;
            fields++;
            for (int i = one; i <= real; i++) {
                enum change const change = static_cast<enum change>(i);
                describe(ours, sizeof(ours), type, index, change);
                if (strcmp(ours, seen[change]) != 0) {
                    printf("FAIL type %u field %u %s: %s, macOS has %s\n", type, index,
                           names[change], ours, seen[change]);
                    failed++;
                }
            }
        }
    }
    fclose(file);
    /* A results file that lost its lines must not pass. */
    if (events < 43 || fields < 180) {
        printf("FAIL only %d events and %d fields in the results\n", events, fields);
        failed++;
    }
    printf("%d events, %d fields, %d failed\n", events, fields, failed);
    return failed != 0;
}
