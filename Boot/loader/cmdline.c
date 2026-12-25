// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "cmdline.h"

static int is_space(uint16_t c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

int cmdline_from_utf16(const uint16_t *opts, uint64_t bytes, char *out, uint32_t cap,
                       const char *fallback)
{
    if (cap == 0)
        return 0;
    uint32_t n = opts ? (uint32_t)(bytes / sizeof(*opts)) : 0;
    uint32_t i = 0;
    while (i < n && is_space(opts[i]))
        i++;
    uint32_t k = 0;
    for (; k + 1 < cap && i < n && opts[i] != 0; k++, i++)
        out[k] = (opts[i] >= 0x20 && opts[i] < 0x7f) ? (char)opts[i] : ' ';
    out[k] = 0;
    if (k > 0)
        return 1;
    for (k = 0; k + 1 < cap && fallback[k] != 0; k++)
        out[k] = fallback[k];
    out[k] = 0;
    return 0;
}

static int starts_with(const char *text, uint32_t at, uint32_t len, const char *word)
{
    uint32_t i = 0;
    for (; word[i] != 0; i++) {
        if (at + i >= len || text[at + i] != word[i])
            return 0;
    }
    return 1;
}

int cmdline_from_config(const char *text, uint32_t len, char *out, uint32_t cap)
{
    if (text == 0 || cap == 0)
        return 0;

    uint32_t line = 0;
    while (line < len) {
        uint32_t end = line;
        while (end < len && text[end] != '\n')
            end++;

        uint32_t at = line;
        while (at < end && is_space((uint8_t)text[at]))
            at++;
        if (at < end && text[at] != '#' && starts_with(text, at, end, "boot-args")) {
            at += 9; // strlen("boot-args")
            while (at < end && is_space((uint8_t)text[at]))
                at++;
            if (at < end && text[at] == '=') {
                at++;
                while (at < end && is_space((uint8_t)text[at]))
                    at++;
                uint32_t stop = end;
                while (stop > at && is_space((uint8_t)text[stop - 1]))
                    stop--;
                uint32_t k = 0;
                for (; k + 1 < cap && at < stop; k++, at++)
                    out[k] = (text[at] >= 0x20 && text[at] < 0x7f) ? text[at] : ' ';
                out[k] = 0;
                if (k > 0)
                    return 1;
            }
        }
        line = end + 1;
    }
    return 0;
}
