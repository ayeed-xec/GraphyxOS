// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// AIFF and AIFF-C: files put together by hand from the specifications, files of our own read back,
// every length cut short, and every write failing in turn.

#include "../audiofile_wav/memory.h"

// 44,100 as a number of 80 bits, which the specification gives as an example.
#define RATE "\x40\x0e\xac\x44\0\0\0\0\0\0"

// 12 bits in 2 bytes, one channel; the samples begin 3 bytes late, and there are 2 more bytes than
// samples. The common chunk comes last.
static size_t plain(uint8_t *bytes)
{
    size_t at = 0;
    PUT("FORM\0\0\0\x42"
        "AIFF");
    PUT("NAME\0\0\0\x03one\0");
    PUT("SSND\0\0\0\x0f\0\0\0\x03\0\0\0\0abc\x12\x30\x45\x60\0");
    PUT("COMM\0\0\0\x12\0\x01\0\0\0\x02\0\x0c" RATE);
    return at;
}

static void check_by_hand(void)
{
    uint8_t bytes[256];
    struct audio_file file;
    const struct audio_description *d = &file.description;
    size_t at = plain(bytes);
    struct memory m = memory_copy(bytes, at);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_AIFF, "a plain file");
    CHECK(d->sample_rate == 44100 && d->bits_per_channel == 12 && d->bytes_per_frame == 2 &&
              d->channels_per_frame == 1 &&
              d->format_flags ==
                  (AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_ALIGNED_HIGH | AUDIO_FLAG_BIG_ENDIAN),
          "its format");
    uint8_t samples[8];
    size_t done;
    CHECK(audio_file_read(&file, 0, samples, 8, &done) == AUDIO_FILE_OK && done == 4 &&
              memcmp(samples, "\x12\x30\x45\x60", 4) == 0,
          "its samples");
    CHECK(file.end == at && audio_file_write(&file, 4, "12", 2) == AUDIO_FILE_NOT_LAST, "no room");
    free(m.bytes);

    // Samples of other types.
    static const struct {
        const char id[5];
        uint32_t format;
        uint32_t flags;
        uint32_t bits;
    } types[] = {
        {"NONE", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_BIG_ENDIAN, 16},
        {"twos", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_BIG_ENDIAN, 16},
        {"sowt", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_SIGNED_INTEGER, 16},
        {"raw ", AUDIO_ID_LINEAR_PCM, 0, 8},
        {"in24", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_BIG_ENDIAN, 24},
        {"in32", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_BIG_ENDIAN, 32},
        {"fl32", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_FLOAT | AUDIO_FLAG_BIG_ENDIAN, 32},
        {"FL32", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_FLOAT | AUDIO_FLAG_BIG_ENDIAN, 32},
        {"fl64", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_FLOAT | AUDIO_FLAG_BIG_ENDIAN, 64},
        {"FL64", AUDIO_ID_LINEAR_PCM, AUDIO_FLAG_FLOAT | AUDIO_FLAG_BIG_ENDIAN, 64},
        {"ulaw", AUDIO_ID_ULAW, 0, 8},
        {"ULAW", AUDIO_ID_ULAW, 0, 8},
        {"alaw", AUDIO_ID_ALAW, 0, 8},
        {"ALAW", AUDIO_ID_ALAW, 0, 8},
    };
    at = 0;
    PUT("FORM\0\0\0\0AIFC");
    PUT("COMM\0\0\0\x18\0\x01\0\0\0\x01\0\x10" RATE "NONE\0\0");
    PUT("SSND\0\0\0\x10\0\0\0\0\0\0\0\0"
        "12345678");
    for (size_t i = 0; i < sizeof types / sizeof *types; i++) {
        memcpy(bytes + 38, types[i].id, 4);
        m = memory_copy(bytes, at);
        const uint32_t packed = types[i].format == AUDIO_ID_LINEAR_PCM ? AUDIO_FLAG_PACKED : 0;
        CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_AIFC &&
                  d->format_id == types[i].format && d->format_flags == (types[i].flags | packed) &&
                  d->bits_per_channel == types[i].bits && file.data.bytes == types[i].bits / 8,
              "samples of type %s", types[i].id);
        free(m.bytes);
    }

    // Without samples the chunk for them may be missing, and then there is no place for any.
    memcpy(bytes + 38, "NONE", 4);
    bytes[25] = 0;
    m = memory_copy(bytes, 44);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == 0 &&
              audio_file_write(&file, 0, "12", 2) == AUDIO_FILE_NOT_LAST &&
              audio_file_add_chunk(&file, 1, "1", 1) == AUDIO_FILE_OK &&
              audio_file_finish(&file) == AUDIO_FILE_OK &&
              memcmp(m.bytes, "FORM\0\0\0\x2e", 8) == 0,
          "no samples");
    free(m.bytes);

    // What cannot be read behind the last chunk is cut off, and does not become one.
    PUT("bad \xff\xff\xff\xff");
    PUT("SSND\0\0\0\x0c\0\0\0\0\0\0\0\0"
        "1234");
    memcpy(bytes + 44, "junk\0\0\0\x01", 8);
    bytes[25] = 0;
    m = memory_copy(bytes, at);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.end == 53 &&
              audio_file_add_chunk(&file, 1, "1", 1) == AUDIO_FILE_OK &&
              audio_file_finish(&file) == AUDIO_FILE_OK && m.size == 64,
          "what was behind the end: %zu", m.size);
    free(m.bytes);
    memcpy(bytes + 44, "SSND\0\0\0\x10", 8);
    at = 68;

    static const struct {
        size_t place;
        uint8_t byte;
        enum audio_file_error error;
        const char *what;
    } wrong[] = {
        {0, 'f', AUDIO_FILE_UNKNOWN_TYPE, "another name"},
        {11, 'D', AUDIO_FILE_UNKNOWN_TYPE, "another form"},
        {12, 'c', AUDIO_FILE_INVALID, "no format"},
        {19, 20, AUDIO_FILE_INVALID, "a short format"},
        {21, 0, AUDIO_FILE_INVALID, "no channels"},
        {20, 8, AUDIO_FILE_BAD_FORMAT, "2049 channels"},
        {27, 7, AUDIO_FILE_BAD_FORMAT, "7 bits"},
        {27, 33, AUDIO_FILE_BAD_FORMAT, "33 bits"},
        {28, 0xc0, AUDIO_FILE_INVALID, "a rate below 0"},
        {28, 0x41, AUDIO_FILE_INVALID, "a rate without end"},
        {28, 0x7f, AUDIO_FILE_INVALID, "a rate that is no number"},
        {38, 'M', AUDIO_FILE_BAD_FORMAT, "samples that we cannot read"},
        {44, 's', AUDIO_FILE_INVALID, "no samples"},
        {51, 7, AUDIO_FILE_INVALID, "no room for the offset"},
        {55, 9, AUDIO_FILE_INVALID, "an offset behind the end"},
    };
    bytes[25] = 1;
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        m = memory_copy(bytes, at);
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
        bool little;
        bool old; // whether AIFF has it, or only AIFF-C
    } formats[] = {
        {AUDIO_SIGNED, 1, 8, false, true},    {AUDIO_SIGNED, 2, 16, false, true},
        {AUDIO_SIGNED, 2, 12, false, true},   {AUDIO_SIGNED, 3, 24, false, true},
        {AUDIO_SIGNED, 3, 20, false, true},   {AUDIO_SIGNED, 4, 32, false, true},
        {AUDIO_SIGNED, 2, 16, true, false},   {AUDIO_SIGNED, 3, 24, true, false},
        {AUDIO_UNSIGNED, 1, 8, false, false}, {AUDIO_FLOAT, 4, 32, false, false},
        {AUDIO_FLOAT, 8, 64, false, false},   {AUDIO_ULAW, 1, 8, false, false},
        {AUDIO_ALAW, 1, 8, false, false},
    };
    static const double rates[] = {8000, 44100, 48000, 192000, 11025.5, 0.25, 3072000};
    uint8_t samples[200], read[200];
    for (size_t i = 0; i < sizeof samples; i++) {
        samples[i] = (uint8_t)(i * 37 + 1);
    }
    for (size_t f = 0; f < sizeof formats / sizeof *formats; f++) {
        for (uint32_t channels = 1; channels <= 3; channels++) {
            struct audio_description d =
                describe(formats[f].encoding, formats[f].bytes, formats[f].bits, channels,
                         rates[(f + channels) % 7]);
            if (formats[f].bytes > 1 && !formats[f].little) {
                d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
            }
            struct audio_layout layout;
            audio_layout_from_count(&layout, channels);
            for (int old = 0; old < 2; old++) {
                struct memory m = {NULL, 0, -1};
                struct audio_file file, back;
                const uint32_t type = old ? AUDIO_FILE_AIFF : AUDIO_FILE_AIFC;
                const enum audio_file_error error =
                    audio_file_create(&file, memory_store(&m), type, &d, &layout);
                if (old && !formats[f].old) {
                    CHECK(error == AUDIO_FILE_BAD_FORMAT && m.size == 0, "only in AIFF-C");
                    continue;
                }
                CHECK(error == AUDIO_FILE_OK, "format %zu: %d", f, error);
                const size_t count = d.bytes_per_frame * 5;
                CHECK(audio_file_write(&file, 0, samples, count) == AUDIO_FILE_OK &&
                          memory_open(&m, &back) == AUDIO_FILE_OK && back.data.bytes == count,
                      "not finished");
                CHECK(audio_file_add_chunk(&file, AUDIO_CODE('A', 'N', 'N', 'O'), "abc", 3) ==
                              AUDIO_FILE_OK &&
                          audio_file_finish(&file) == AUDIO_FILE_OK && m.size % 2 == 0 &&
                          memory_open(&m, &back) == AUDIO_FILE_OK && back.type == type &&
                          same_format(&d, &back.description) && back.end == file.end,
                      "format %zu read back", f);
                size_t done;
                CHECK(audio_file_read(&back, 0, read, sizeof read, &done) == AUDIO_FILE_OK &&
                          done == count && memcmp(read, samples, count) == 0,
                      "its samples");
                free(m.bytes);
            }
        }
    }
}

static void check_refusals(void)
{
    struct memory m = {NULL, 0, -1};
    struct audio_file file;
    struct audio_description d = describe(AUDIO_SIGNED, 2, 16, 6, 48000);
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_AIFF, &d, NULL) ==
              AUDIO_FILE_BAD_FORMAT,
          "low bytes first");
    d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
    struct audio_layout layout;
    audio_layout_from_tag(&layout, 121u << 16 | 6);
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_AIFF, &d, &layout) ==
              AUDIO_FILE_BAD_FORMAT,
          "a layout that would be lost");
    d = describe(AUDIO_SIGNED, 4, 24, 1, 48000);
    d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_AIFC, &d, NULL) ==
              AUDIO_FILE_BAD_FORMAT,
          "24 bits in 32");
}

static void check_damage(void)
{
    uint8_t bytes[256];
    const size_t size = plain(bytes);
    struct audio_file file;
    for (size_t cut = 0; cut < size; cut++) {
        struct memory m = memory_copy(bytes, cut);
        const enum audio_file_error error = memory_open(&m, &file);
        CHECK(error == (cut < 12 ? AUDIO_FILE_UNKNOWN_TYPE : AUDIO_FILE_INVALID),
              "the first %zu bytes: %d", cut, error);
        free(m.bytes);
    }
    bool worked = false;
    struct audio_description d = describe(AUDIO_FLOAT, 4, 32, 1, 48000);
    d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
    for (long calls = 0; !worked && calls < 100; calls++) {
        struct memory m = {NULL, 0, calls};
        enum audio_file_error error =
            audio_file_create(&file, memory_store(&m), AUDIO_FILE_AIFC, &d, NULL);
        if (error == AUDIO_FILE_OK) {
            error = audio_file_write(&file, 0, "1234", 4);
        }
        if (error == AUDIO_FILE_OK) {
            error = audio_file_finish(&file);
            CHECK(file.changed == (error != AUDIO_FILE_OK), "it can be tried again");
        }
        CHECK(error == AUDIO_FILE_OK || error == AUDIO_FILE_WRITE_FAILED, "error %d", error);
        worked = error == AUDIO_FILE_OK;
        free(m.bytes);
    }
    CHECK(worked, "it works when nothing fails");
}

int main(void)
{
    check_by_hand();
    check_round_trip();
    check_refusals();
    check_damage();
    printf("audiofile_aiff: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
