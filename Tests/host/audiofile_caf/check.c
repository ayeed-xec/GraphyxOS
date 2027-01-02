// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CAF: a file put together by hand from Apple's specification, files of our own read back, every
// length cut short, and every read and write failing in turn.

#include "../audiofile_wav/memory.h"

// 24 bits, low bytes first, two channels at 48,000 Hz: the specification's table 2-3.
#define DESCRIPTION                                                                                \
    "desc\0\0\0\0\0\0\0\x20\x40\xe7\x70\0\0\0\0\0lpcm\0\0\0\x02\0\0\0\x06\0\0\0\x01\0\0\0\x02"     \
    "\0\0\0\x18"

static size_t plain(uint8_t *bytes)
{
    size_t at = 0;
    PUT("caff\0\x01\0\0" DESCRIPTION);
    PUT("chan\0\0\0\0\0\0\0\x0c\0\x65\0\x02\0\0\0\0\0\0\0\0");
    PUT("data\0\0\0\0\0\0\0\x0a\0\0\0\x05"
        "123456");
    PUT("free\0\0\0\0\0\0\0\x01"
        "x");
    return at;
}

static void check_by_hand(void)
{
    uint8_t bytes[256];
    size_t at = plain(bytes);
    struct memory m = memory_copy(bytes, at);
    struct audio_file file;
    const struct audio_description *d = &file.description;
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_CAF, "a plain file");
    CHECK(d->sample_rate == 48000 && d->format_id == AUDIO_ID_LINEAR_PCM &&
              d->format_flags == (AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED) &&
              d->bytes_per_frame == 6 && d->bytes_per_packet == 6 && d->frames_per_packet == 1 &&
              d->channels_per_frame == 2 && d->bits_per_channel == 24,
          "its format");
    CHECK(file.has_layout && audio_layout_tag(&file.layout) == AUDIO_TAG_STEREO, "its layout");
    uint8_t samples[8];
    size_t done;
    CHECK(audio_file_read(&file, 0, samples, 8, &done) == AUDIO_FILE_OK && done == 6 &&
              memcmp(samples, "123456", 6) == 0,
          "its samples");
    CHECK(audio_file_write(&file, 6, "1", 1) == AUDIO_FILE_NOT_LAST, "no room");
    CHECK(audio_file_write(&file, 1, "x", 1) == AUDIO_FILE_OK &&
              audio_file_finish(&file) == AUDIO_FILE_OK && audio_file_finish(&file) == 0 &&
              memcmp(m.bytes + file.holder.place,
                     "\0\0\0\x06"
                     "1x3456",
                     10) == 0,
          "one more change is counted");
    free(m.bytes);

    // The specification's 24 bits in 4 bytes, and high bytes first.
    bytes[35] = 0;
    bytes[39] = 8;
    m = memory_copy(bytes, at);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && d->bytes_per_frame == 8 &&
              d->format_flags ==
                  (AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_ALIGNED_HIGH | AUDIO_FLAG_BIG_ENDIAN),
          "24 in 32");
    free(m.bytes);

    // Layouts as a bitmap and as descriptions; those of other channels do not count.
    static const struct {
        const char *chunk;
        uint32_t size;
        uint32_t first; // the label of the first channel, or 0
    } layouts[] = {
        {"\0\x01\0\0\0\0\x06\0\0\0\0\0", 12, AUDIO_LABEL_LEFT_DIRECT},
        {"\0\x01\0\0\0\0\x07\0\0\0\0\0", 12, 0},
        {"\0\0\0\0\0\0\0\0\0\0\0\x02"
         "\0\0\0\x23................\0\0\0\x24................",
         52, AUDIO_LABEL_LEFT_WIDE},
        {"\0\0\0\0\0\0\0\0\0\0\0\x01"
         "\0\0\0\x23................",
         32, 0},
        {"\0\0\0\0\0\0\0\0\0\0\0\x41", 12, 0},
        {"\x12\x34\0\x02\0\0\0\0\0\0\0\0", 12, 0},
    };
    for (size_t i = 0; i < sizeof layouts / sizeof *layouts; i++) {
        at = 0;
        PUT("caff\0\x01\0\0" DESCRIPTION "chan\0\0\0\0\0\0\0");
        bytes[at++] = (uint8_t)layouts[i].size;
        at = put(bytes, at, layouts[i].chunk, layouts[i].size);
        PUT("data\xff\xff\xff\xff\xff\xff\xff\xff\0\0\0\0samples");
        m = memory_copy(bytes, at);
        CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == 7 &&
                  file.has_layout == (layouts[i].first != 0) &&
                  (!file.has_layout || file.layout.labels[0] == layouts[i].first),
              "layout %zu", i);
        free(m.bytes);
    }

    static const struct {
        size_t place;
        uint8_t byte;
        enum audio_file_error error;
        const char *what;
    } wrong[] = {
        {0, 'C', AUDIO_FILE_UNKNOWN_TYPE, "another name"},
        {5, 2, AUDIO_FILE_UNKNOWN_TYPE, "another version"},
        {8, 'D', AUDIO_FILE_INVALID, "no description in front"},
        {19, 31, AUDIO_FILE_INVALID, "a short description"},
        {12, 0x80, AUDIO_FILE_INVALID, "a size below 0"},
        {20, 0xc0, AUDIO_FILE_INVALID, "a rate below 0"},
        {28, 'a', AUDIO_FILE_BAD_FORMAT, "a format that we cannot read"},
        {39, 5, AUDIO_FILE_BAD_FORMAT, "5 bytes for 2 channels"},
        {43, 2, AUDIO_FILE_BAD_FORMAT, "2 frames in a packet"},
        {47, 0, AUDIO_FILE_INVALID, "no channels"},
        {51, 25, AUDIO_FILE_BAD_FORMAT, "25 bits in 3 bytes"},
        {63, 11, AUDIO_FILE_INVALID, "a short layout"},
        {66, 0, AUDIO_FILE_OK, "a tag of no channels"},
        {76, 'D', AUDIO_FILE_INVALID, "no samples"},
        {87, 3, AUDIO_FILE_INVALID, "no count of changes"},
    };
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        m = memory_copy(bytes, plain(bytes));
        m.bytes[wrong[i].place] = wrong[i].byte;
        const enum audio_file_error error = memory_open(&m, &file);
        CHECK(error == wrong[i].error, "%s: %d", wrong[i].what, error);
        free(m.bytes);
    }
}

static void check_round_trip(void)
{
    static const struct {
        enum audio_encoding encoding;
        uint32_t bytes;
        uint32_t bits;
    } formats[] = {
        {AUDIO_SIGNED, 1, 8},  {AUDIO_SIGNED, 2, 16}, {AUDIO_SIGNED, 2, 12}, {AUDIO_SIGNED, 3, 24},
        {AUDIO_SIGNED, 4, 24}, {AUDIO_SIGNED, 4, 32}, {AUDIO_FLOAT, 4, 32},  {AUDIO_FLOAT, 8, 64},
        {AUDIO_ULAW, 1, 8},    {AUDIO_ALAW, 1, 8},
    };
    uint8_t samples[300], read[300];
    for (size_t i = 0; i < sizeof samples; i++) {
        samples[i] = (uint8_t)(i * 37 + 1);
    }
    struct audio_layout layouts[5];
    audio_layout_from_tag(&layouts[0], 100u << 16 | 1);
    audio_layout_from_tag(&layouts[1], 122u << 16 | 6);
    audio_layout_from_tag(&layouts[2], 147u << 16 | 3);
    audio_layout_from_labels(&layouts[3], (const uint32_t[]){2, 1, 0xffffffff, 100}, 4);
    audio_layout_from_labels(&layouts[4], (const uint32_t[]){301, 302}, 2);
    for (size_t f = 0; f < sizeof formats / sizeof *formats; f++) {
        for (size_t l = 0; l < 6; l++) {
            const struct audio_layout *layout = l < 5 ? &layouts[l] : NULL;
            struct audio_description d =
                describe(formats[f].encoding, formats[f].bytes, formats[f].bits,
                         layout ? layout->channels : 7, 44100.0 / (double)(l + 1));
            if (formats[f].bytes > 1 && l % 2) {
                d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
            }
            struct memory m = {NULL, 0, -1};
            struct audio_file file, back;
            const size_t count = d.bytes_per_frame * 5;
            CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_CAF, &d, layout) ==
                          AUDIO_FILE_OK &&
                      audio_file_write(&file, 0, samples, count) == AUDIO_FILE_OK &&
                      memory_open(&m, &back) == AUDIO_FILE_OK && back.data.bytes == count,
                  "format %zu, layout %zu, not finished", f, l);
            CHECK(audio_file_add_chunk(&file, AUDIO_CODE('M', 'i', 'n', 'e'), "abc", 3) ==
                          AUDIO_FILE_OK &&
                      audio_file_finish(&file) == AUDIO_FILE_OK &&
                      memory_open(&m, &back) == AUDIO_FILE_OK &&
                      same_format(&d, &back.description) && back.end == m.size &&
                      back.has_layout == (layout != NULL) &&
                      (layout == NULL || memcmp(&back.layout, layout, sizeof *layout) == 0),
                  "format %zu, layout %zu, read back", f, l);
            size_t done;
            CHECK(audio_file_read(&back, 0, read, sizeof read, &done) == AUDIO_FILE_OK &&
                      done == count && memcmp(read, samples, count) == 0,
                  "its samples");
            CHECK(memcmp(m.bytes + back.holder.place, "\0\0\0\0", 4) == 0, "no changes yet");
            free(m.bytes);
        }
    }

    struct memory m = {NULL, 0, -1};
    struct audio_file file;
    const struct audio_description bad = describe(AUDIO_UNSIGNED, 1, 8, 1, 8000);
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_CAF, &bad, NULL) ==
                  AUDIO_FILE_BAD_FORMAT &&
              m.size == 0,
          "samples without a sign");
}

static void check_damage(void)
{
    uint8_t bytes[256];
    const size_t size = plain(bytes);
    struct audio_file file;
    for (size_t cut = 0; cut < size; cut++) {
        struct memory m = memory_copy(bytes, cut);
        const enum audio_file_error error = memory_open(&m, &file);
        CHECK(error == (cut < 8    ? AUDIO_FILE_UNKNOWN_TYPE
                        : cut < 92 ? AUDIO_FILE_INVALID
                                   : AUDIO_FILE_OK),
              "the first %zu bytes: %d", cut, error);
        free(m.bytes);
    }
    // First a new file, and then a change to one: both with every call failing in turn.
    const struct audio_description d = describe(AUDIO_FLOAT, 4, 32, 1, 48000);
    for (int old = 0; old < 2; old++) {
        bool worked = false;
        for (long calls = 0; !worked && calls < 100; calls++) {
            struct memory m = memory_copy(bytes, old ? size : 0);
            m.left = calls;
            enum audio_file_error error =
                old ? memory_open(&m, &file)
                    : audio_file_create(&file, memory_store(&m), AUDIO_FILE_CAF, &d, NULL);
            if (error == AUDIO_FILE_OK) {
                error = audio_file_write(&file, 0, "1234", 4);
            }
            if (error == AUDIO_FILE_OK) {
                error = audio_file_finish(&file);
                CHECK(file.changed || file.touched || error == AUDIO_FILE_OK, "to be tried again");
            }
            worked = error == AUDIO_FILE_OK;
            free(m.bytes);
        }
        CHECK(worked, "it works when nothing fails");
    }
}

int main(void)
{
    check_by_hand();
    check_round_trip();
    check_damage();
    printf("audiofile_caf: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
