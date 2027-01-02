/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A second reader of one DER item, written from X.690 (8.1.2, 8.1.3, 10.1) and not from
 * libDER, to compare libDER with.
 */

#ifndef REFERENCE_H
#define REFERENCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct reference {
    uint8_t class_and_form; /* the top three bits of the first byte */
    uint64_t number;
    size_t header;
    size_t length;
};

/* Whether the bytes begin with one whole item whose tag number fits in 61 bits. */
static inline bool reference_read(const uint8_t *bytes, size_t size, struct reference *item)
{
    size_t at = 0;
    size_t count;

    if (size == 0)
        return false;
    item->class_and_form = bytes[at] & 0xE0;
    item->number = bytes[at++] & 0x1F;
    if (item->number == 0x1F) {
        size_t digits = 0;
        uint8_t digit;

        item->number = 0;
        do {
            if (at == size)
                return false;
            digit = bytes[at++];
            if (digits++ == 0 && digit == 0x80)
                return false; /* a leading digit of zero */
            if (item->number >> 54 != 0)
                return false; /* seven more bits do not fit in 61 */
            item->number = item->number * 128 + digit % 128;
        } while (digit >= 128);
        if (item->number < 31)
            return false; /* belongs in the first byte */
    }
    if (at == size)
        return false;
    count = bytes[at++];
    item->length = count;
    if (count >= 128) {
        count -= 128;
        if (count == 0 || count > sizeof(size_t) || count > size - at)
            return false;
        item->length = 0;
        for (size_t i = 0; i < count; i++)
            item->length = item->length * 256 + bytes[at + i];
        /* The shortest form: not for less than 128, and no leading byte of zero. */
        if (item->length < 128 || bytes[at] == 0)
            return false;
        at += count;
    }
    item->header = at;
    return item->length <= size - at;
}

#endif /* REFERENCE_H */
