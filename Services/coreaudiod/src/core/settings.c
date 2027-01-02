// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "settings.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FIRST_LINE "coreaudiod 1"

// The text has a line for each thing, and a UID is the rest of its line.
static bool is_writable(const char *uid)
{
    const size_t length = strnlen(uid, SETTINGS_TEXT);
    if (length == 0 || length == SETTINGS_TEXT) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if ((unsigned char)uid[i] < ' ') {
            return false;
        }
    }
    return true;
}

// A whole number of at most 9 digits, and what follows it.
static bool read_number(const char **at, const char *end, uint32_t *value)
{
    const char *from = *at;
    *value = 0;
    while (*at < end && **at >= '0' && **at <= '9' && *at - from < 9) {
        *value = *value * 10 + (uint32_t)(*(*at)++ - '0');
    }
    return *at > from;
}

static bool read_word(const char **at, const char *end, const char *word)
{
    const size_t length = strlen(word);
    if ((size_t)(end - *at) < length || memcmp(*at, word, length) != 0) {
        return false;
    }
    *at += length;
    return true;
}

static bool read_uid(const char *at, const char *end, char uid[SETTINGS_TEXT])
{
    const size_t length = (size_t)(end - at);
    if (length == 0 || length >= SETTINGS_TEXT || memchr(at, 0, length) != NULL) {
        return false;
    }
    memset(uid, 0, SETTINGS_TEXT);
    memcpy(uid, at, length);
    return is_writable(uid);
}

// "device <rate> <format> <volume in millionths> <mute> <UID>"
static bool read_device(struct settings *settings, const char *at, const char *end)
{
    uint32_t rate, format, volume, mute;
    if (settings->count == SETTINGS_DEVICES || !read_number(&at, end, &rate) ||
        !read_word(&at, end, " ") || !read_number(&at, end, &format) || !read_word(&at, end, " ") ||
        !read_number(&at, end, &volume) || volume > 1000000 || !read_word(&at, end, " ") ||
        !read_number(&at, end, &mute) || mute > 1 || !read_word(&at, end, " ")) {
        return false;
    }
    struct settings_device *new = &settings->devices[settings->count];
    if (!read_uid(at, end, new->uid) || settings_find(settings, new->uid) != NULL) {
        return false;
    }
    new->rate = rate;
    new->format = format;
    new->volume = (float)volume / 1000000;
    new->mute = mute != 0;
    settings->count++;
    return true;
}

static bool read_line(struct settings *settings, const char *at, const char *end)
{
    static const char *const ways[3] = {"output ", "input ", "system "};
    for (int k = 0; k < 3; k++) {
        if (read_word(&at, end, ways[k])) {
            return settings->wished[k][0] == 0 && read_uid(at, end, settings->wished[k]);
        }
    }
    if (read_word(&at, end, "mono ")) {
        uint32_t mono;
        if (!read_number(&at, end, &mono) || mono > 1 || at != end) {
            return false;
        }
        settings->mono = mono != 0;
        return true;
    }
    return read_word(&at, end, "device ") && read_device(settings, at, end);
}

bool settings_read(struct settings *settings, const char *text, size_t size)
{
    memset(settings, 0, sizeof *settings);
    const char *at = text, *const all = text + size;
    bool good = size <= SETTINGS_MOST && read_word(&at, all, FIRST_LINE "\n");
    while (good && at < all) {
        const char *end = memchr(at, '\n', (size_t)(all - at));
        good = end != NULL && read_line(settings, at, end);
        at = good ? end + 1 : at;
    }
    if (!good) {
        memset(settings, 0, sizeof *settings);
    }
    return good;
}

size_t settings_write(const struct settings *settings, char *text)
{
    static const char *const ways[3] = {"output", "input", "system"};
    // The longest text there can be is shorter than the room: 68 lines of less than 200 bytes.
    _Static_assert((SETTINGS_DEVICES + 5) * (SETTINGS_TEXT + 60) < SETTINGS_MOST, "room");
    size_t size = (size_t)snprintf(text, SETTINGS_MOST, FIRST_LINE "\n");
    for (int k = 0; k < 3; k++) {
        if (is_writable(settings->wished[k])) {
            size += (size_t)snprintf(text + size, SETTINGS_MOST - size, "%s %s\n", ways[k],
                                     settings->wished[k]);
        }
    }
    size += (size_t)snprintf(text + size, SETTINGS_MOST - size, "mono %d\n", settings->mono);
    for (uint32_t d = 0; d < settings->count; d++) {
        const struct settings_device *one = &settings->devices[d];
        size += (size_t)snprintf(text + size, SETTINGS_MOST - size, "device %u %u %u %d %s\n",
                                 (unsigned)one->rate, (unsigned)one->format,
                                 (unsigned)lrintf(one->volume * 1000000), one->mute, one->uid);
    }
    return size;
}

const struct settings_device *settings_find(const struct settings *settings, const char *uid)
{
    for (uint32_t d = 0; d < settings->count; d++) {
        if (strcmp(settings->devices[d].uid, uid) == 0) {
            return &settings->devices[d];
        }
    }
    return NULL;
}

void settings_keep(struct settings *settings, const struct settings_device *device)
{
    if (!is_writable(device->uid) || !(device->rate >= 1 && device->rate < 1e9) ||
        device->format > 999999999 || !(device->volume >= 0 && device->volume <= 1)) {
        return;
    }
    const struct settings_device new = *device;
    const struct settings_device *old = settings_find(settings, new.uid);
    uint32_t place = old != NULL ? (uint32_t)(old - settings->devices) : settings->count;
    if (place == SETTINGS_DEVICES) {
        place--;
    }
    else if (old == NULL) {
        settings->count++;
    }
    memmove(&settings->devices[1], &settings->devices[0], place * sizeof new);
    settings->devices[0] = new;
}
