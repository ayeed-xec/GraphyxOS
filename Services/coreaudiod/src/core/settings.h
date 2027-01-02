// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What outlives the service: the devices that the user chose, and the rate, format, volume and mute
// of each. One small text, replaced whole. A text that cannot be read is no settings.

#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETTINGS_TEXT 128u   // bytes of a UID, with the 0
#define SETTINGS_DEVICES 64u // the last ones that were used
#define SETTINGS_MOST 16384u // bytes of the text

struct settings_device {
    char uid[SETTINGS_TEXT];
    double rate;
    uint32_t format;
    float volume; // 0 to 1
    bool mute;
};

struct settings {
    char wished[3][SETTINGS_TEXT]; // output, input, system sounds
    bool mono;
    uint32_t count;
    struct settings_device devices[SETTINGS_DEVICES]; // the newest first
};

// False, and no settings, when the text is not one of ours.
bool settings_read(struct settings *settings, const char *text, size_t size);
// Returns the size. `text` has room for SETTINGS_MOST.
size_t settings_write(const struct settings *settings, char *text);

const struct settings_device *settings_find(const struct settings *settings, const char *uid);
// Replaces the one with that UID, or the oldest. A UID that cannot be in the text is not kept.
void settings_keep(struct settings *settings, const struct settings_device *device);

#endif
