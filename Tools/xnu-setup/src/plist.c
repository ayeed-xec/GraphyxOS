// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * The property-list object model: allocation, containers and the checks and
 * text forms every reader and writer shares.
 */

#include "plist.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *plist_alloc(size_t size)
{
    void *memory = calloc(1, size == 0 ? 1 : size);
    if (memory == NULL) {
        plist_fail("out of memory");
    }
    return memory;
}

void *plist_realloc(void *old, size_t size)
{
    void *memory = realloc(old, size == 0 ? 1 : size);
    if (memory == NULL) {
        plist_fail("out of memory");
    }
    return memory;
}

struct plist *plist_new(enum plist_kind kind)
{
    struct plist *node = plist_alloc(sizeof(*node));
    node->kind = kind;
    return node;
}

void plist_append(struct plist *container, struct plist *item)
{
    if (container->count == container->capacity) {
        size_t capacity = container->capacity == 0 ? 8 : container->capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*container->items)) {
            plist_fail("out of memory");
        }
        container->items = plist_realloc(container->items, capacity * sizeof(*container->items));
        container->capacity = capacity;
    }
    container->items[container->count++] = item;
}

struct plist *plist_lookup(const struct plist *dict, const char *key, size_t key_size)
{
    for (size_t i = 0; i + 1 < dict->count; i += 2) {
        const struct plist *name = dict->items[i];
        if (name->size == key_size && memcmp(name->bytes, key, key_size) == 0) {
            return dict->items[i + 1];
        }
    }
    return NULL;
}

void plist_check_utf8(const uint8_t *bytes, size_t size, const char *what)
{
    size_t i = 0;
    while (i < size) {
        uint8_t lead = bytes[i];
        size_t length;
        uint32_t code;
        uint32_t least;
        if (lead == 0) {
            plist_fail("%s contains a NUL character", what);
        }
        if (lead < 0x80) {
            i++;
            continue;
        }
        if ((lead & 0xe0) == 0xc0) {
            length = 2;
            code = lead & 0x1fu;
            least = 0x80;
        }
        else if ((lead & 0xf0) == 0xe0) {
            length = 3;
            code = lead & 0x0fu;
            least = 0x800;
        }
        else if ((lead & 0xf8) == 0xf0) {
            length = 4;
            code = lead & 0x07u;
            least = 0x10000;
        }
        else {
            plist_fail("%s is not valid UTF-8", what);
        }
        if (size - i < length) {
            plist_fail("%s is not valid UTF-8", what);
        }
        for (size_t k = 1; k < length; k++) {
            if ((bytes[i + k] & 0xc0) != 0x80) {
                plist_fail("%s is not valid UTF-8", what);
            }
            code = (code << 6) | (bytes[i + k] & 0x3fu);
        }
        if (code < least || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) {
            plist_fail("%s is not valid UTF-8", what);
        }
        i += length;
    }
}

void buffer_put(struct buffer *buffer, const void *data, size_t size)
{
    if (size > buffer->capacity - buffer->size) {
        size_t capacity = buffer->capacity == 0 ? 4096 : buffer->capacity;
        while (size > capacity - buffer->size) {
            if (capacity > SIZE_MAX / 2) {
                plist_fail("out of memory");
            }
            capacity *= 2;
        }
        buffer->data = plist_realloc(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    if (size != 0) {
        memcpy(buffer->data + buffer->size, data, size);
        buffer->size += size;
    }
}

void buffer_put_byte(struct buffer *buffer, uint8_t byte)
{
    buffer_put(buffer, &byte, 1);
}

void buffer_put_text(struct buffer *buffer, const char *text)
{
    buffer_put(buffer, text, strlen(text));
}

/* Seventeen significant digits name every double exactly, and are what
 * Apple's writer prints. */
void plist_format_real(double value, struct buffer *out)
{
    char text[40];
    if (isnan(value)) {
        buffer_put_text(out, "nan");
    }
    else if (isinf(value)) {
        buffer_put_text(out, value > 0 ? "+infinity" : "-infinity");
    }
    else {
        snprintf(text, sizeof(text), "%.17g", value);
        buffer_put_text(out, text);
    }
}

/* Days since 1970-01-01 to a civil date, proleptic Gregorian. */
static void civil_from_days(int64_t days, int64_t *year, unsigned *month, unsigned *day)
{
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t day_of_era = days - era * 146097;
    int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    int64_t mp = (5 * day_of_year + 2) / 153;
    *day = (unsigned)(day_of_year - (153 * mp + 2) / 5 + 1);
    *month = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
    *year = year_of_era + era * 400 + (*month <= 2 ? 1 : 0);
}

/* 2001-01-01 is 11323 days after 1970-01-01. */
#define PLIST_EPOCH_DAYS 11323

void plist_format_date(double value, struct buffer *out)
{
    /* Year 0 .. 9999 is what the four-digit form can say. */
    if (!(value >= -63145526400.0 && value < 252423993600.0)) {
        plist_fail("date %g is outside the years 0000 to 9999", value);
    }
    int64_t seconds = (int64_t)floor(value);
    int64_t days = seconds >= 0 ? seconds / 86400 : -((-seconds + 86399) / 86400);
    int64_t rest = seconds - days * 86400;
    int64_t year;
    unsigned month, day;
    civil_from_days(days + PLIST_EPOCH_DAYS, &year, &month, &day);
    char text[64];
    snprintf(text, sizeof(text), "%04" PRId64 "-%02u-%02uT%02u:%02u:%02uZ", year, month, day,
             (unsigned)(rest / 3600), (unsigned)(rest / 60 % 60), (unsigned)(rest % 60));
    buffer_put_text(out, text);
}

void plist_format_base64(const uint8_t *bytes, size_t size, struct buffer *out)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < size; i += 3) {
        size_t left = size - i;
        uint32_t triple = (uint32_t)bytes[i] << 16;
        if (left > 1) {
            triple |= (uint32_t)bytes[i + 1] << 8;
        }
        if (left > 2) {
            triple |= bytes[i + 2];
        }
        char quad[4];
        quad[0] = alphabet[triple >> 18];
        quad[1] = alphabet[(triple >> 12) & 63];
        quad[2] = left > 1 ? alphabet[(triple >> 6) & 63] : '=';
        quad[3] = left > 2 ? alphabet[triple & 63] : '=';
        buffer_put(out, quad, 4);
    }
}
