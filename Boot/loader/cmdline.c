// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "cmdline.h"

static int is_space(uint16_t c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static int is_text(uint16_t c)
{
    return c >= 0x20 && c < 0x7f;
}

static int lower(uint16_t c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

int cmdline_from_utf16(const uint16_t *opts, uint64_t bytes, char *out, uint32_t cap)
{
    if (cap == 0)
        return CMDLINE_NOT_TEXT;
    out[0] = 0;
    if (opts == 0 || bytes == 0)
        return CMDLINE_NONE;
    if (bytes % sizeof(*opts) != 0)
        return CMDLINE_NOT_TEXT;
    uint64_t n = bytes / sizeof(*opts);
    uint64_t end = 0;
    while (end < n && opts[end] != 0) {
        if (!is_text(opts[end]))
            return CMDLINE_NOT_TEXT;
        end++;
    }
    uint64_t at = 0;
    while (at < end && opts[at] == ' ')
        at++;
    uint64_t word = at;
    while (word < end && opts[word] != ' ')
        word++;
    if (word - at >= 4 && opts[word - 4] == '.' && lower(opts[word - 3]) == 'e' &&
        lower(opts[word - 2]) == 'f' && lower(opts[word - 1]) == 'i') {
        at = word;
        while (at < end && opts[at] == ' ')
            at++;
    }
    while (end > at && opts[end - 1] == ' ')
        end--;
    if (end == at)
        return CMDLINE_NONE;
    if (end - at >= cap)
        return CMDLINE_TOO_LONG;
    uint32_t k = 0;
    for (; at < end; k++, at++)
        out[k] = (char)opts[at];
    out[k] = 0;
    return CMDLINE_TEXT;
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
    if (cap == 0)
        return CMDLINE_NOT_TEXT;
    out[0] = 0;
    if (text == 0)
        return CMDLINE_NONE;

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
                if (stop == at)
                    return CMDLINE_NONE;
                for (uint32_t i = at; i < stop; i++)
                    if (!is_text((uint8_t)text[i]))
                        return CMDLINE_NOT_TEXT;
                if (stop - at >= cap)
                    return CMDLINE_TOO_LONG;
                uint32_t k = 0;
                for (; at < stop; k++, at++)
                    out[k] = text[at];
                out[k] = 0;
                return CMDLINE_TEXT;
            }
        }
        line = end + 1;
    }
    return CMDLINE_NONE;
}
