/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "output.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

size_t utf8_decode(const unsigned char *text, size_t length, unsigned *character)
{
    static const unsigned least[] = {0, 0, 0x80, 0x800, 0x10000};
    unsigned c;
    size_t size;

    if (length == 0) {
        return 0;
    }
    c = text[0];
    if (c < 0x80) {
        *character = c;
        return 1;
    }
    if (c >= 0xc2 && c < 0xe0) {
        size = 2;
        c &= 0x1f;
    }
    else if (c >= 0xe0 && c < 0xf0) {
        size = 3;
        c &= 0x0f;
    }
    else if (c >= 0xf0 && c < 0xf5) {
        size = 4;
        c &= 0x07;
    }
    else {
        return 0;
    }
    if (size > length) {
        return 0;
    }
    for (size_t i = 1; i < size; i++) {
        if ((text[i] & 0xc0) != 0x80) {
            return 0;
        }
        c = (c << 6) | (text[i] & 0x3fu);
    }
    if (c < least[size] || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
        return 0;
    }
    *character = c;
    return size;
}

/* Controls of ASCII and of ISO 8859-1, line breaks, and what turns the direction of a line. */
static bool steers(unsigned c)
{
    return c < 0x20 || (c >= 0x7f && c < 0xa0) || c == 0x61c || c == 0x200e || c == 0x200f ||
           (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

void output_untrusted(FILE *file, const char *text, size_t length, bool quoted)
{
    const unsigned char *bytes = (const unsigned char *)text;

    for (size_t i = 0; i < length;) {
        unsigned c = 0;
        size_t size = utf8_decode(bytes + i, length - i, &c);

        if (size != 0 && !steers(c)) {
            if (quoted && (c == '"' || c == '\\')) {
                fputc('\\', file);
            }
            fwrite(bytes + i, 1, size, file);
        }
        else if (size != 0 && (c == '\n' || c == '\t')) {
            fputs(c == '\n' ? "\\n" : "\\t", file);
        }
        else {
            size = size != 0 ? size : 1;
            for (size_t j = 0; j < size; j++) {
                fprintf(file, "\\x%02x", bytes[i + j]);
            }
        }
        i += size;
    }
}

void output(FILE *file, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    while (*format != '\0') {
        size_t plain = strcspn(format, "%");

        fwrite(format, 1, plain, file);
        format += plain;
        if (*format == '\0') {
            break;
        }
        if (strncmp(format, "%s", 2) == 0) {
            const char *text = va_arg(args, const char *);

            output_untrusted(file, text, strlen(text), false);
            format += 2;
        }
        else if (strncmp(format, "%lld", 4) == 0) {
            fprintf(file, "%lld", va_arg(args, long long));
            format += 4;
        }
        else if (strncmp(format, "%llu", 4) == 0) {
            fprintf(file, "%llu", va_arg(args, unsigned long long));
            format += 4;
        }
        else if (strncmp(format, "%%", 2) == 0) {
            fputc('%', file);
            format += 2;
        }
        else {
            /* A mistake in texts.h. */
            abort();
        }
    }
    va_end(args);
}
