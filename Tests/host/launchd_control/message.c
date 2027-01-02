/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "message.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT_AT 25u /* of the top dictionary: header, tag */

static void put_le(unsigned char *p, uint64_t value, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

static uint64_t get_le(const unsigned char *p, size_t size)
{
    uint64_t value = 0;

    for (size_t i = 0; i < size; i++) {
        value |= (uint64_t)p[i] << (8 * i);
    }
    return value;
}

void message_init(struct message *m)
{
    m->bytes = malloc(MESSAGE_ROOM);
    m->length = 0;
    if (m->bytes == NULL) {
        abort();
    }
}

void message_free(struct message *m)
{
    free(m->bytes);
}

void message_raw(struct message *m, const void *bytes, size_t length)
{
    if (length > MESSAGE_ROOM - m->length) {
        abort();
    }
    if (length > 0) {
        memcpy(m->bytes + m->length, bytes, length);
    }
    m->length += length;
}

static void put_number(struct message *m, uint64_t value, size_t size)
{
    unsigned char bytes[8];

    put_le(bytes, value, size);
    message_raw(m, bytes, size);
}

void message_u32(struct message *m, uint32_t value)
{
    put_number(m, value, 4);
}

void message_set_u32(struct message *m, size_t offset, uint32_t value)
{
    put_le(m->bytes + offset, value, 4);
}

void message_seal(struct message *m)
{
    message_set_u32(m, 8, (uint32_t)(m->length - 24));
}

void message_begin(struct message *m, uint64_t id)
{
    m->length = 0;
    message_raw(m, "XPCW\2\0\1\0", 8);
    message_u32(m, 0);
    message_u32(m, 0);
    put_number(m, id, 8);
    message_raw(m, "\12\0\0\0\0", 5);
    message_seal(m);
}

static void put_counted(struct message *m, const void *bytes, size_t length)
{
    message_u32(m, (uint32_t)length);
    message_raw(m, bytes, length);
}

void message_add(struct message *m, ...)
{
    const char *key;
    va_list args;

    va_start(args, m);
    while ((key = va_arg(args, const char *)) != NULL) {
        const char *type = va_arg(args, const char *);

        put_counted(m, key, strlen(key));
        switch (type[0]) {
        case '0':
            put_number(m, 0, 1);
            break;
        case 'b':
            put_number(m, 1, 1);
            put_number(m, (uint64_t)va_arg(args, int), 1);
            break;
        case 'i':
            put_number(m, 2, 1);
            put_number(m, (uint64_t)va_arg(args, int64_t), 8);
            break;
        case 'u':
            put_number(m, 3, 1);
            put_number(m, va_arg(args, uint64_t), 8);
            break;
        case 's': {
            const char *text = va_arg(args, const char *);

            put_number(m, 6, 1);
            put_counted(m, text, strlen(text));
            break;
        }
        case 'd': {
            const void *bytes = va_arg(args, const void *);

            put_number(m, 7, 1);
            put_counted(m, bytes, va_arg(args, size_t));
            break;
        }
        case 'p': {
            /* A value that is made already, as its bytes. */
            const void *bytes = va_arg(args, const void *);

            message_raw(m, bytes, va_arg(args, size_t));
            break;
        }
        default:
            abort();
        }
        message_set_u32(m, COUNT_AT, (uint32_t)get_le(m->bytes + COUNT_AT, 4) + 1);
    }
    va_end(args);
    message_seal(m);
}

struct cursor {
    const unsigned char *at;
    size_t left;
    bool bad;
};

static const unsigned char *take(struct cursor *c, size_t length)
{
    const unsigned char *bytes = c->at;

    if (c->bad || length > c->left) {
        c->bad = true;
        return NULL;
    }
    c->at += length;
    c->left -= length;
    return bytes;
}

static uint64_t take_number(struct cursor *c, size_t size)
{
    const unsigned char *bytes = take(c, size);

    return bytes != NULL ? get_le(bytes, size) : 0;
}

static void show_bytes(struct cursor *c, FILE *out)
{
    size_t length = (size_t)take_number(c, 4);
    const unsigned char *bytes = take(c, length);

    if (bytes != NULL) {
        fwrite(bytes, 1, length, out);
    }
}

static void show(struct cursor *c, FILE *out, int depth)
{
    unsigned tag = (unsigned)take_number(c, 1);

    if (c->bad || depth > 16) {
        c->bad = true;
        return;
    }
    if (tag == 1) {
        fputs(take_number(c, 1) != 0 ? "true" : "false", out);
    }
    else if (tag == 2) {
        fprintf(out, "%lld", (long long)take_number(c, 8));
    }
    else if (tag == 3) {
        fprintf(out, "%lluu", (unsigned long long)take_number(c, 8));
    }
    else if (tag == 6) {
        fputc('"', out);
        show_bytes(c, out);
        fputc('"', out);
    }
    else if (tag == 9 || tag == 10) {
        uint64_t count = take_number(c, 4);

        fputc(tag == 9 ? '[' : '{', out);
        for (uint64_t i = 0; i < count && !c->bad; i++) {
            if (i > 0) {
                fputc(' ', out);
            }
            if (tag == 10) {
                show_bytes(c, out);
                fputc(':', out);
            }
            show(c, out, depth + 1);
        }
        fputc(tag == 9 ? ']' : '}', out);
    }
    else {
        c->bad = true;
    }
}

char *reply_text(const unsigned char *bytes, size_t length, uint64_t id)
{
    struct cursor c = {.at = bytes + 24, .left = length - 24};
    char *text = NULL;
    size_t size = 0;
    FILE *out;

    if (length < 25 || memcmp(bytes, "XPCW\2\0\2\0", 8) != 0 ||
        get_le(bytes + 8, 4) != length - 24 || get_le(bytes + 12, 4) != 0 ||
        get_le(bytes + 16, 8) != id || bytes[24] != 10) {
        return NULL;
    }
    out = open_memstream(&text, &size);
    if (out == NULL) {
        abort();
    }
    show(&c, out, 1);
    fclose(out);
    if (c.bad || c.left != 0) {
        free(text);
        return NULL;
    }
    return text;
}

uint32_t next_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

size_t mutate(unsigned char *bytes, size_t length, size_t room, uint32_t *seed)
{
    static const unsigned char odd[] = {0, 1, 2, 3, 6, 7, 9, 10, 11, 12, 13, 0x7f, 0x80, 0xff};

    for (uint32_t n = 1 + next_random(seed) % 4; n > 0 && length > 0; n--) {
        size_t at = next_random(seed) % length;
        size_t some = next_random(seed) % 16;

        switch (next_random(seed) % 6) {
        case 0:
            bytes[at] ^= (unsigned char)(1u << next_random(seed) % 8);
            break;
        case 1:
            bytes[at] = odd[next_random(seed) % sizeof(odd)];
            break;
        case 2:
            bytes[at] = (unsigned char)next_random(seed);
            break;
        case 3: /* bytes are left out */
            some = some < length - at ? some : length - at;
            memmove(bytes + at, bytes + at + some, length - at - some);
            length -= some;
            break;
        case 4: /* bytes come twice */
            some = some < length - at ? some : length - at;
            some = some < room - length ? some : room - length;
            memmove(bytes + at + some, bytes + at, length - at);
            length += some;
            break;
        default:
            length = at + 1;
            break;
        }
    }
    /* Mostly a header that fits, or little more than the header is tried. */
    if (length >= 24 && next_random(seed) % 8 != 0) {
        put_le(bytes + 8, length - 24, 4);
    }
    return length;
}
