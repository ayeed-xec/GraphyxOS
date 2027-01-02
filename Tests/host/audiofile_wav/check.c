// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WAV, RF64 and BW64: files put together by hand from the specifications, files of our own read
// back, every length cut short, and every read and write failing in turn.

#include "memory.h"

static size_t put(uint8_t *to, size_t at, const char *text, size_t count)
{
    memcpy(to + at, text, count);
    return at + count;
}
#define PUT(text) at = put(bytes, at, text, sizeof(text) - 1)

// 16 bits, two channels, 44,100 Hz; a chunk of an odd size in front, and one behind.
static size_t plain(uint8_t *bytes)
{
    size_t at = 0;
    PUT("RIFF\x42\0\0\0WAVE");
    PUT("odd \x03\0\0\0abc\0");
    PUT("fmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0");
    PUT("data\x08\0\0\0\x01\0\x02\0\x03\0\x04\0");
    PUT("tail\x02\0\0\0xy");
    return at;
}

static void check_by_hand(void)
{
    uint8_t bytes[256];
    struct audio_file file;
    const size_t size = plain(bytes);
    struct memory m = memory_copy(bytes, size);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK, "a plain file");
    const struct audio_description *d = &file.description;
    CHECK(d->sample_rate == 44100 && d->format_id == AUDIO_ID_LINEAR_PCM &&
              d->format_flags == (AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED) &&
              d->bytes_per_frame == 4 && d->bytes_per_packet == 4 && d->frames_per_packet == 1 &&
              d->channels_per_frame == 2 && d->bits_per_channel == 16,
          "its format");
    CHECK(file.type == AUDIO_FILE_WAVE && !file.has_layout && file.data.bytes == 8, "its samples");
    uint8_t samples[16];
    size_t done;
    CHECK(audio_file_read(&file, 2, samples, 16, &done) == AUDIO_FILE_OK && done == 6 &&
              memcmp(samples, "\2\0\3\0\4\0", 6) == 0,
          "samples up to the end");
    CHECK(audio_file_read(&file, 8, samples, 1, &done) == AUDIO_FILE_OK && done == 0 &&
              audio_file_read(&file, UINT64_MAX, samples, 1, &done) == AUDIO_FILE_OK && done == 0,
          "nothing behind it");
    struct audio_chunk chunk = {0};
    static const char names[] = "odd fmt datatail";
    for (int i = 0; i < 4; i++) {
        CHECK(audio_file_next_chunk(&file, &chunk) &&
                  chunk.id == AUDIO_CODE(names[4 * i], names[4 * i + 1], names[4 * i + 2],
                                         names[4 * i + 3]),
              "chunk %d", i);
    }
    CHECK(!audio_file_next_chunk(&file, &chunk), "four chunks");
    CHECK(audio_file_write(&file, 8, "1234", 4) == AUDIO_FILE_NOT_LAST, "no room to grow");
    CHECK(audio_file_write(&file, 4, "1234", 4) == AUDIO_FILE_OK && !file.changed, "a change");
    CHECK(audio_file_write(&file, 9, "1", 1) == AUDIO_FILE_INVALID, "a hole");
    free(m.bytes);

    // 24 bits that count in 32, six channels at 96,000 Hz, with their loudspeakers, and samples
    // whose size nobody came back to write.
    size_t at = 0;
    PUT("RIFF\xff\xff\xff\xffWAVE");
    PUT("fmt \x28\0\0\0\xfe\xff\x06\0\0\x77\x01\0\0\x28\x23\0\x18\0\x20\0\x16\0\x18\0\x3f\0\0\0"
        "\x01\0\0\0\0\0\x10\0\x80\0\0\xaa\0\x38\x9b\x71");
    PUT("data\xff\xff\xff\xff");
    memset(bytes + at, 7, 48);
    m = memory_copy(bytes, at + 48);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == 48, "an unfinished file");
    CHECK(d->bits_per_channel == 24 && d->bytes_per_frame == 24 && d->sample_rate == 96000 &&
              d->format_flags == (AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_ALIGNED_HIGH),
          "24 in 32");
    CHECK(file.has_layout && audio_layout_tag(&file.layout) == (121u << 16 | 6), "5.1");
    free(m.bytes);

    // Fewer bits than channels, and a bit that means nothing.
    bytes[40] = 1;
    bytes[43] = 0x80;
    m = memory_copy(bytes, at + 48);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.has_layout &&
              file.layout.labels[0] == AUDIO_LABEL_LEFT &&
              file.layout.labels[1] == AUDIO_LABEL_UNKNOWN &&
              file.layout.labels[5] == AUDIO_LABEL_UNKNOWN,
          "channels without a place");
    free(m.bytes);

    // RF64 with the sizes of the samples and of one more chunk in front.
    at = 0;
    PUT("RF64\xff\xff\xff\xffWAVE");
    PUT("ds64\x28\0\0\0\0\0\0\0\0\0\0\0\x04\0\0\0\0\0\0\0\x04\0\0\0\0\0\0\0\x01\0\0\0"
        "long\x02\0\0\0\0\0\0\0");
    PUT("fmt \x12\0\0\0\x07\0\x01\0\x40\x1f\0\0\x40\x1f\0\0\x01\0\x08\0\0\0");
    PUT("long\xff\xff\xff\xffxy");
    PUT("data\xff\xff\xff\xff\x01\x02\x03\x04");
    PUT("more\x02\0\0\0zz");
    m = memory_copy(bytes, at);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_RF64 &&
              file.data.bytes == 4 && d->format_id == AUDIO_ID_ULAW && file.end == at,
          "RF64");
    free(m.bytes);

    // Without that chunk it can be read, but there is no place for the sizes of a longer one. The
    // other chunks are not written over.
    at = 0;
    PUT("RF64\xff\xff\xff\xffWAVE");
    PUT("fmt \x10\0\0\0\x01\0\x01\0\x40\x1f\0\0\x40\x1f\0\0\x01\0\x08\0");
    PUT("data\x04\0\0\0\x01\x02\x03\x04");
    m = memory_copy(bytes, at);
    CHECK(memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == 4 &&
              audio_file_write(&file, 4, "56", 2) == AUDIO_FILE_OK &&
              audio_file_finish(&file) == AUDIO_FILE_INVALID && memcmp(m.bytes, bytes, at) == 0,
          "RF64 without ds64");
    free(m.bytes);

    static const struct {
        size_t place;
        uint8_t byte;
        enum audio_file_error error;
        const char *what;
    } wrong[] = {
        {0, 'r', AUDIO_FILE_UNKNOWN_TYPE, "another name"},
        {8, 'w', AUDIO_FILE_UNKNOWN_TYPE, "another form"},
        {24, 'F', AUDIO_FILE_INVALID, "no format"},
        {28, 15, AUDIO_FILE_INVALID, "a short format"},
        {32, 0x55, AUDIO_FILE_BAD_FORMAT, "MP3"},
        {32, 3, AUDIO_FILE_BAD_FORMAT, "floats of 16 bits"},
        {34, 0, AUDIO_FILE_INVALID, "no channels"},
        {34, 3, AUDIO_FILE_INVALID, "4 bytes for 3 channels"},
        {44, 0, AUDIO_FILE_INVALID, "no bytes"},
        {46, 17, AUDIO_FILE_BAD_FORMAT, "17 bits in 16"},
        {46, 0, AUDIO_FILE_BAD_FORMAT, "no bits"},
        {48, 'D', AUDIO_FILE_INVALID, "no samples"},
    };
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        m = memory_copy(bytes, plain(bytes));
        m.bytes[wrong[i].place] = wrong[i].byte;
        CHECK(memory_open(&m, &file) == wrong[i].error, "%s", wrong[i].what);
        free(m.bytes);
    }
}

// The same format, as far as a file can say it.
static bool same_format(const struct audio_description *a, const struct audio_description *b)
{
    return a->sample_rate == b->sample_rate && a->format_id == b->format_id &&
           a->format_flags == b->format_flags && a->bytes_per_packet == b->bytes_per_packet &&
           a->frames_per_packet == b->frames_per_packet &&
           a->bytes_per_frame == b->bytes_per_frame &&
           a->channels_per_frame == b->channels_per_frame &&
           a->bits_per_channel == b->bits_per_channel;
}

static struct audio_description describe(enum audio_encoding encoding, uint32_t bytes,
                                         uint32_t bits, uint32_t channels, double rate)
{
    const struct audio_format format = {
        .encoding = encoding,
        .bytes = (uint8_t)bytes,
        .bits = (uint8_t)bits,
        .aligned_high = bits != bytes * 8,
        .interleaved = true,
        .channels = channels,
        .frame_bytes = bytes * channels,
        .rate = rate,
    };
    return audio_format_describe(&format);
}

static const uint32_t types[] = {AUDIO_FILE_WAVE, AUDIO_FILE_RF64, AUDIO_FILE_BW64};

static void check_round_trip(void)
{
    static const struct {
        enum audio_encoding encoding;
        uint32_t bytes;
        uint32_t bits;
    } formats[] = {
        {AUDIO_UNSIGNED, 1, 8}, {AUDIO_SIGNED, 2, 16}, {AUDIO_SIGNED, 2, 12}, {AUDIO_SIGNED, 3, 24},
        {AUDIO_SIGNED, 3, 20},  {AUDIO_SIGNED, 4, 24}, {AUDIO_SIGNED, 4, 32}, {AUDIO_FLOAT, 4, 32},
        {AUDIO_FLOAT, 8, 64},   {AUDIO_ULAW, 1, 8},    {AUDIO_ALAW, 1, 8},
    };
    static const uint32_t tags[] = {0, 100u << 16 | 1, 101u << 16 | 2, 121u << 16 | 6,
                                    147u << 16 | 7};
    uint8_t samples[1000];
    for (size_t i = 0; i < sizeof samples; i++) {
        samples[i] = (uint8_t)(i * 37 + 1);
    }
    for (size_t t = 0; t < 3; t++) {
        for (size_t f = 0; f < sizeof formats / sizeof *formats; f++) {
            for (size_t l = 0; l < sizeof tags / sizeof *tags; l++) {
                const uint32_t channels = tags[l] ? tags[l] & 0xffff : 3;
                const struct audio_description d = describe(formats[f].encoding, formats[f].bytes,
                                                            formats[f].bits, channels, 11025);
                struct audio_layout layout;
                const bool has = tags[l] != 0 && audio_layout_from_tag(&layout, tags[l]);
                struct memory m = {NULL, 0, -1};
                struct audio_file file, back;
                CHECK(audio_file_create(&file, memory_store(&m), types[t], &d,
                                        has ? &layout : NULL) == AUDIO_FILE_OK,
                      "format %zu, layout %zu", f, l);
                const size_t count = d.bytes_per_frame * 5; // often odd
                bool good = audio_file_write(&file, 0, samples, 3) == AUDIO_FILE_OK;
                good = good && audio_file_write(&file, 2, samples + 2, count - 2) == AUDIO_FILE_OK;
                // As it is now a crash would leave it.
                CHECK(good && memory_open(&m, &back) == AUDIO_FILE_OK &&
                          same_format(&d, &back.description) && back.data.bytes == count,
                      "format %zu, layout %zu, not finished", f, l);
                CHECK(audio_file_add_chunk(&file, AUDIO_CODE('m', 'i', 'n', 'e'), "abc", 3) ==
                              AUDIO_FILE_OK &&
                          audio_file_write(&file, count, samples, 1) == AUDIO_FILE_NOT_LAST &&
                          audio_file_finish(&file) == AUDIO_FILE_OK && !file.changed,
                      "a chunk behind it");
                CHECK(m.size % 2 == 0 && memory_open(&m, &back) == AUDIO_FILE_OK &&
                          back.type == types[t] && same_format(&d, &back.description) &&
                          back.data.bytes == count && back.data.place == file.data.place &&
                          back.end == file.end,
                      "format %zu, layout %zu, read back", f, l);
                uint8_t read[sizeof samples];
                size_t done;
                CHECK(audio_file_read(&back, 0, read, sizeof read, &done) == AUDIO_FILE_OK &&
                          done == count && memcmp(read, samples, count) == 0,
                      "its samples");
                CHECK(back.has_layout == (l == 3 || (has && !layout.discrete &&
                                                     formats[f].bits != formats[f].bytes * 8)),
                      "whether it has a layout");
                CHECK(l != 3 || memcmp(&back.layout, &layout, sizeof layout) == 0, "the layout");

                struct audio_chunk chunk = {0};
                while (chunk.id != AUDIO_CODE('m', 'i', 'n', 'e') &&
                       audio_file_next_chunk(&back, &chunk)) {
                }
                CHECK(chunk.bytes == 3 && memcmp(m.bytes + chunk.place, "abc", 3) == 0, "a chunk");
                free(m.bytes);
            }
        }
    }
}

static void check_append(void)
{
    const struct audio_description d = describe(AUDIO_UNSIGNED, 1, 8, 1, 8000);
    struct memory m = {NULL, 0, -1};
    struct audio_file file;
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_WAVE, &d, NULL) == 0 &&
              audio_file_finish(&file) == AUDIO_FILE_OK &&
              memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == 0,
          "a file without samples");
    for (uint8_t i = 0; i < 5; i++) { // the byte behind an odd size is overwritten
        CHECK(audio_file_write(&file, i, &i, 1) == AUDIO_FILE_OK &&
                  audio_file_finish(&file) == AUDIO_FILE_OK && m.size == 44u + (i + 2u) / 2 * 2 &&
                  memory_open(&m, &file) == AUDIO_FILE_OK && file.data.bytes == i + 1u &&
                  m.bytes[44 + i] == i,
              "sample %d", i);
    }
    free(m.bytes);
}

static void check_refusals(void)
{
    struct memory m = {NULL, 0, -1};
    struct audio_file file;
    const struct audio_description good = describe(AUDIO_SIGNED, 2, 16, 2, 48000);
    struct audio_description bad[] = {good, good, good, good, good, good, good};
    bad[0].format_flags |= AUDIO_FLAG_BIG_ENDIAN;
    bad[1].format_flags &= ~(uint32_t)AUDIO_FLAG_SIGNED_INTEGER;
    bad[2].format_flags |= AUDIO_FLAG_NON_INTERLEAVED;
    bad[3].sample_rate = 44100.5;
    bad[4].sample_rate = 0;
    bad[5].format_id = AUDIO_CODE('a', 'a', 'c', ' ');
    bad[6].format_flags |= 8u << AUDIO_FLAG_FRACTION_SHIFT;
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_WAVE, &bad[i], NULL) ==
                  AUDIO_FILE_BAD_FORMAT,
              "description %zu", i);
    }
    CHECK(audio_file_create(&file, memory_store(&m), 1, &good, NULL) == AUDIO_FILE_UNKNOWN_TYPE,
          "no such type");
    struct audio_layout layout;
    audio_layout_from_labels(&layout, (const uint32_t[]){2, 1}, 2);
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_WAVE, &good, &layout) ==
              AUDIO_FILE_BAD_FORMAT,
          "right before left");
    audio_layout_from_tag(&layout, 121u << 16 | 6);
    CHECK(audio_file_create(&file, memory_store(&m), AUDIO_FILE_WAVE, &good, &layout) ==
              AUDIO_FILE_BAD_FORMAT,
          "a layout of other channels");
    CHECK(m.size == 0, "nothing was written");
}

// A store that holds nothing but the sizes: for files that are larger than memory.
static uint8_t start[128];
static ptrdiff_t start_read(void *context, uint64_t place, void *bytes, size_t count)
{
    (void)context;
    if (place + count <= sizeof start) {
        memcpy(bytes, start + place, count);
    }
    return (ptrdiff_t)count;
}
static bool start_write(void *context, uint64_t place, const void *bytes, size_t count)
{
    (void)context;
    if (place + count <= sizeof start) {
        memcpy(start + place, bytes, count);
    }
    return true;
}

static void check_large(void)
{
    enum { MEGA = 1 << 20 };
    const struct audio_description d = describe(AUDIO_SIGNED, 4, 32, 2, 192000);
    const struct audio_store store = {NULL, start_read, start_write};
    uint8_t *some = calloc(MEGA, 1);
    for (size_t t = 0; t < 2; t++) {
        struct audio_file file, back;
        CHECK(audio_file_create(&file, store, types[t], &d, NULL) == AUDIO_FILE_OK, "create");
        uint64_t at = 0;
        enum audio_file_error error = AUDIO_FILE_OK;
        while (at < 5000ull * MEGA &&
               (error = audio_file_write(&file, at, some, MEGA)) == AUDIO_FILE_OK) {
            at += MEGA;
        }
        CHECK(t == 0 ? error == AUDIO_FILE_FULL && at == 4095ull * MEGA : error == AUDIO_FILE_OK,
              "%zu: full at %llu", t, (unsigned long long)at);
        CHECK(audio_file_finish(&file) == AUDIO_FILE_OK &&
                  audio_file_open(&back, store, file.size) == AUDIO_FILE_OK &&
                  back.data.bytes == at,
              "read back");
    }
    free(some);
}

// Every shorter file is read or refused, and every store that fails is reported.
static void check_damage(void)
{
    uint8_t bytes[256];
    const size_t size = plain(bytes);
    struct audio_file file;
    for (size_t cut = 0; cut < size; cut++) {
        struct memory m = memory_copy(bytes, cut);
        const enum audio_file_error error = memory_open(&m, &file);
        CHECK(cut < 12   ? error == AUDIO_FILE_UNKNOWN_TYPE
              : cut < 56 ? error == AUDIO_FILE_INVALID
                         : error == AUDIO_FILE_OK && file.data.bytes == (cut < 64 ? cut - 56 : 8),
              "the first %zu bytes: %d", cut, error);
        free(m.bytes);
    }

    const struct audio_description d = describe(AUDIO_FLOAT, 4, 32, 1, 48000);
    bool worked = false;
    for (long calls = 0; !worked && calls < 100; calls++) {
        struct memory m = {NULL, 0, calls};
        enum audio_file_error error =
            audio_file_create(&file, memory_store(&m), AUDIO_FILE_RF64, &d, NULL);
        if (error == AUDIO_FILE_OK) {
            error = audio_file_write(&file, 0, "1234", 4);
        }
        if (error == AUDIO_FILE_OK) {
            error = audio_file_add_chunk(&file, 1, "123", 3);
        }
        if (error == AUDIO_FILE_OK) {
            error = audio_file_finish(&file);
            CHECK(file.changed == (error != AUDIO_FILE_OK), "it can be tried again");
        }
        CHECK(error == AUDIO_FILE_OK || error == AUDIO_FILE_WRITE_FAILED ||
                  error == AUDIO_FILE_INVALID,
              "error %d at call %ld", error, calls);
        worked = error == AUDIO_FILE_OK;
        free(m.bytes);
    }
    CHECK(worked, "it works when nothing fails");
}

int main(void)
{
    check_by_hand();
    check_round_trip();
    check_append();
    check_refusals();
    check_large();
    check_damage();
    printf("audiofile_wav: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
