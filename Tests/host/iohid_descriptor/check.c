/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the patched report descriptor parser of IOHIDFamily makes of good and bad descriptors. */
#include "walk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The boot keyboard and boot mouse of the HID specification 1.11, appendix E.6 and E.10. */
static const unsigned char keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0};
static const unsigned char mouse[] = {0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00,
                                      0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
                                      0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05,
                                      0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81,
                                      0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0};

/* A collection that has no usage, and nothing after it that has one. */
static const unsigned char no_usage[] = {0xa1, 0x01, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0};

/* A long item with eight bytes of data before a collection. */
static const unsigned char long_item[] = {0xfe, 0x08, 0x10, 0xff, 0xff, 0xff, 0xff, 0xff,
                                          0xff, 0xff, 0xff, 0x05, 0x01, 0x09, 0x02, 0xa1,
                                          0x01, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0};

/* One level of collections and one push: an odd number of integers before the saved globals. */
static const unsigned char push_pop[] = {0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0xa4, 0x75, 0x08, 0x95,
                                         0x01, 0xb4, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02, 0xc0};

/* One input item: so many fields of so many bits. */
static struct walk fields(unsigned int bits, unsigned int count)
{
    unsigned char descriptor[] = {0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x30, 0x77, 0,   0,
                                  0,    0,    0x97, 0,    0,    0,    0,    0x81, 0x02, 0xc0};

    for (size_t i = 0; i < 4; i++) {
        descriptor[9 + i] = (unsigned char)(bits >> (8 * i));
        descriptor[14 + i] = (unsigned char)(count >> (8 * i));
    }
    return walk_descriptor(descriptor, sizeof(descriptor));
}

static int checks;
static int failed;
static long allocations;
static long failing = -1;

void *parser_calloc(size_t count, size_t size)
{
    return allocations++ == failing ? NULL : calloc(count, size);
}

static void check(int holds, const char *what)
{
    checks++;
    if (!holds) {
        failed++;
        printf("FAIL %s\n", what);
    }
}

static struct walk nested(size_t depth)
{
    enum { most = 256 };
    unsigned char bytes[most * 3 + 8];
    size_t length = 0;
    if (depth > most)
        abort();
    for (size_t i = 0; i < depth; i++) {
        bytes[length++] = 0xa1;
        bytes[length++] = 0x01;
    }
    static const unsigned char item[] = {0x75, 0x08, 0x95, 0x01, 0x81, 0x02};
    memcpy(bytes + length, item, sizeof(item));
    length += sizeof(item);
    memset(bytes + length, 0xc0, depth);
    return walk_descriptor(bytes, length + depth);
}

/* No outcome is asked of these; the sanitizers watch the memory. */
static void damage(const unsigned char *descriptor, size_t length)
{
    unsigned char bytes[128];
    if (length > sizeof(bytes))
        abort();
    for (size_t cut = 0; cut < length; cut++)
        (void)walk_descriptor(descriptor, cut);
    for (size_t at = 0; at < length; at++)
        for (unsigned value = 0; value < 256; value++) {
            memcpy(bytes, descriptor, length);
            bytes[at] = (unsigned char)value;
            (void)walk_descriptor(bytes, length);
        }
}

int main(void)
{
    struct walk walk = walk_descriptor(keyboard, sizeof(keyboard));
    check(walk.status == kHIDSuccess, "keyboard: parses");
    check(walk.caps.usagePage == 1 && walk.caps.usage == 6, "keyboard: is a keyboard");
    check(walk.caps.inputReportByteLength == 8, "keyboard: input report of 8 bytes");
    check(walk.caps.outputReportByteLength == 1, "keyboard: output report of 1 byte");
    check(walk.first_usage == 6, "keyboard: usage of the collection");

    walk = walk_descriptor(mouse, sizeof(mouse));
    check(walk.status == kHIDSuccess, "mouse: parses");
    check(walk.caps.usagePage == 1 && walk.caps.usage == 2, "mouse: is a mouse");
    check(walk.caps.inputReportByteLength == 3, "mouse: input report of 3 bytes");
    check(walk.caps.numberCollectionNodes == 3, "mouse: two collections and the virtual one");

    walk = walk_descriptor(no_usage, sizeof(no_usage));
    check(walk.status == kHIDSuccess, "no usage: parses");
    check(walk.first_usage == 0, "no usage: reads as zero");

    walk = walk_descriptor(long_item, sizeof(long_item));
    check(walk.status == kHIDSuccess && walk.first_usage == 2, "long item: is skipped");

    walk = walk_descriptor(push_pop, sizeof(push_pop));
    check(walk.status == kHIDSuccess && walk.caps.inputReportByteLength == 2,
          "push and pop: the item has its own globals");

    check(nested(32).status == kHIDSuccess, "nesting: 32 levels parse");
    check(nested(33).status == kHIDInvalidPreparsedDataErr, "nesting: 33 levels are refused");
    check(nested(256).status == kHIDInvalidPreparsedDataErr, "nesting: 256 levels are refused");

    walk = fields(8, 65535);
    check(walk.status == kHIDSuccess && walk.caps.inputReportByteLength == 65535,
          "size: the longest report there is");
    check(fields(8, 65537).status == kHIDBufferTooSmallErr, "size: a longer one is refused");
    check(fields(0x10000000, 7).status == kHIDBufferTooSmallErr, "size: a field of 32 MB");
    check(fields(0, 0xffffffff).status != kHIDSuccess, "size: fields of no bits");
    check(fields(1, 0xffffffff).status == kHIDBufferTooSmallErr, "size: every bit there is");

    allocations = 0;
    (void)walk_descriptor(keyboard, sizeof(keyboard));
    const long needed = allocations;
    check(needed > 0, "allocation: the parser allocates");
    for (failing = 0; failing < needed; failing++) {
        allocations = 0;
        check(walk_descriptor(keyboard, sizeof(keyboard)).status == kHIDNotEnoughMemoryErr,
              "allocation: a failure is reported");
    }
    failing = -1;

    damage(keyboard, sizeof(keyboard));
    damage(mouse, sizeof(mouse));
    damage(no_usage, sizeof(no_usage));
    damage(long_item, sizeof(long_item));
    damage(push_pop, sizeof(push_pop));

    printf("iohid_descriptor: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
