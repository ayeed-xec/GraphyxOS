// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Writes a small file of every type into a directory, for the fuzzer to begin with.

#include "../audiofile_wav/memory.h"

int main(int count, char **words)
{
    enum { BIG = AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED | AUDIO_FLAG_BIG_ENDIAN };
    static const struct {
        const char *name;
        uint32_t type;
        uint32_t flags;
        uint32_t tag;
    } files[] = {
        {"wave", AUDIO_FILE_WAVE, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED, 101u << 16 | 2},
        {"wave6", AUDIO_FILE_WAVE, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED, 121u << 16 | 6},
        {"aiff", AUDIO_FILE_AIFF, BIG, 101u << 16 | 2},
        {"aifc", AUDIO_FILE_AIFC, BIG, 147u << 16 | 3},
        {"caf", AUDIO_FILE_CAF, BIG, 101u << 16 | 2},
        {"rf64", AUDIO_FILE_RF64, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED, 101u << 16 | 2},
    };
    if (count != 2) {
        return 1;
    }
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        const uint32_t channels = files[i].tag & 0xffff;
        const struct audio_description d = {
            48000, AUDIO_ID_LINEAR_PCM, files[i].flags, 2 * channels, 1, 2 * channels, channels, 16,
            0};
        struct memory m = {NULL, 0, -1};
        struct audio_layout layout;
        struct audio_file file;
        if (!audio_layout_from_tag(&layout, files[i].tag) ||
            audio_file_create(&file, memory_store(&m), files[i].type, &d, &layout) != 0 ||
            audio_file_write(&file, 0, "twelve bytes", 12) != 0 || audio_file_finish(&file) != 0) {
            return 1;
        }
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", words[1], files[i].name);
        FILE *out = fopen(path, "wb");
        if (out == NULL || fwrite(m.bytes, 1, m.size, out) != m.size || fclose(out) != 0) {
            return 1;
        }
        free(m.bytes);
    }
    return checks != 0;
}
