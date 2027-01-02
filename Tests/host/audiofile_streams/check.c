// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Files that are packets with headers: every header that ISO 11172-3, 13818-3 and 13818-7 allow,
// what encoders put before them, tags at both ends, and files that are damaged.

#include "../audiofile_wav/memory.h"
#include "audio_text.h"
#include "streams.h"

static struct stream stream;

static enum audio_file_error open_stream(struct memory *memory, struct audio_file *file)
{
    *memory = memory_copy(stream.bytes, stream.at);
    return memory_open(memory, file);
}

static uint32_t count_packets(const struct audio_file *file)
{
    struct audio_packet packet = {0};
    uint32_t count = 0;
    while (audio_file_next_packet(file, &packet)) {
        count++;
    }
    return count;
}

// Every layer, rate and number of bits, against the formula of the standards.
static void check_heads(void)
{
    static const uint32_t bits[5][14] = {
        {32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
        {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
        {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
        {32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
        {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
    };
    static const uint32_t rates[3][3] = {
        {44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
    static const uint32_t versions[3] = {3, 2, 0};
    static const uint32_t types[3] = {AUDIO_FILE_MP1, AUDIO_FILE_MP2, AUDIO_FILE_MP3};
    static const uint32_t formats[3] = {AUDIO_ID_MP1, AUDIO_ID_MP2, AUDIO_ID_MP3};
    for (uint32_t k = 0; k < 3 * 3 * 3 * 14; k++) {
        const uint32_t version = k % 3, layer = k / 3 % 3, rate = k / 9 % 3, b = k / 27;
        const uint32_t kbit = bits[version == 0 ? layer : layer == 0 ? 3 : 4][b];
        const uint32_t hz = rates[version][rate];
        const uint32_t frames = layer == 0 ? 384 : layer == 1 || version == 0 ? 1152 : 576;
        const uint32_t slot = layer == 0 ? 4 : 1;
        stream.at = stream.packets = 0;
        for (uint32_t i = 0; i < 5; i++) {
            const uint32_t pad = i % 2, mode = k % 4;
            stream_packet(&stream,
                          0xffe10000 | versions[version] << 19 | (3 - layer) << 17 | (b + 1) << 12 |
                              rate << 10 | pad << 9 | mode << 6,
                          (frames / 8 * kbit * 1000 / hz / slot + pad) * slot);
        }
        struct memory memory;
        struct audio_file file;
        if (version == 2 && layer != 2) { // these rates are only there for layer 3
            CHECK(open_stream(&memory, &file) == AUDIO_FILE_UNKNOWN_TYPE, "no such layer in %u", k);
            free(memory.bytes);
            continue;
        }
        CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.type == types[layer], "open %u",
              k);
        const struct audio_description *d = &file.description;
        CHECK(d->format_id == formats[layer] && d->sample_rate == hz &&
                  d->frames_per_packet == frames && d->channels_per_frame == (k % 4 == 3 ? 1 : 2),
              "the format of %u", k);
        struct audio_packet packet = {0};
        for (uint32_t i = 0; i < 5; i++) {
            CHECK(audio_file_next_packet(&file, &packet) && packet.frames == frames &&
                      packet.first_frame == i * frames && memory.bytes[packet.place] == 0xff &&
                      memory.bytes[packet.place + packet.bytes - 1] == i + 1,
                  "packet %u of %u", i, k);
        }
        CHECK(!audio_file_next_packet(&file, &packet), "a packet too many in %u", k);
        free(memory.bytes);
    }
}

static void check_free(void)
{
    struct memory memory;
    struct audio_file file;
    for (uint32_t size = 100; size < 1500; size += 273) {
        stream.at = stream.packets = 0;
        for (uint32_t i = 0; i < 6; i++) {
            const uint32_t pad = i % 3 == 1;
            stream_packet(&stream, 0xfffb0000 | pad << 9, size + pad);
        }
        CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.packets.size == size &&
                  count_packets(&file) == 6,
              "packets of %u bytes that do not say so", size);
        free(memory.bytes);
    }
}

static void check_adts(void)
{
    struct memory memory;
    struct audio_file file;
    for (uint32_t kind = 0; kind < 3; kind++) {
        stream.at = stream.packets = 0;
        stream_id3(&stream, 300);
        for (uint32_t i = 0; i < 9; i++) {
            stream_adts(&stream, 10 + i * 100, kind == 1 ? 1 + i % 4 : 1, kind == 2);
        }
        CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_ADTS,
              "AAC %u", kind);
        const struct audio_description *d = &file.description;
        CHECK(d->format_id == AUDIO_ID_AAC && d->format_flags == 2 && d->sample_rate == 44100 &&
                  d->channels_per_frame == 2 && d->frames_per_packet == 1024,
              "the format of AAC %u", kind);
        struct audio_packet packet = {0};
        for (uint32_t i = 0; i < 9; i++) {
            CHECK(audio_file_next_packet(&file, &packet) && packet.bytes == 10 + i * 100 &&
                      packet.frames == (kind == 1 ? 1 + i % 4 : 1) * 1024 &&
                      memory.bytes[packet.place] == i + 1,
                  "packet %u of AAC %u has no header", i, kind);
        }
        CHECK(!audio_file_next_packet(&file, &packet), "a packet too many in AAC %u", kind);
        free(memory.bytes);
    }
}

static void check_counts(void)
{
    struct memory memory;
    struct audio_file file;
    stream.at = stream.packets = 0;
    stream_lame(&stream, 20, 576, 1000);
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.packets.count == 20 &&
              count_packets(&file) == 20 && file.data.place == 417,
          "a packet that counts the others");
    CHECK(file.packets.has_valid && file.packets.priming == 1105 && file.packets.remainder == 471 &&
              file.packets.valid == 20 * 1152 - 1105 - 471,
          "where the sound begins and ends");
    free(memory.bytes);

    stream.at = stream.packets = 0;
    stream_lame(&stream, 20, 576, 100);
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.packets.priming == 1105 &&
              file.packets.remainder == 0,
          "less behind the sound than the decoder is late");
    free(memory.bytes);

    stream.at = stream.packets = 0;
    stream_lame(&stream, 1, 2000, 2000);
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && !file.packets.has_valid &&
              file.packets.priming == 0 && count_packets(&file) == 1,
          "more around the sound than there is");
    free(memory.bytes);

    stream.at = stream.packets = 0;
    stream_lame(&stream, 20, 576, 1000);
    stream.bytes[44] = 0x7f; // packets that the file has no room for
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.packets.count == 20 &&
              !file.packets.has_valid,
          "a count that cannot be");
    free(memory.bytes);

    stream.at = stream.packets = 0;
    memset(stream_packet(&stream, 0xfffb9000, 417) + 4, 0, 413);
    memcpy(stream.bytes + 36, "VBRI\0\1\0\0\0\0\0\0\0\0\0\0\0\7", 18);
    for (int i = 0; i < 7; i++) {
        stream_packet(&stream, 0xfffb9000, 417);
    }
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.packets.count == 7 &&
              count_packets(&file) == 7,
          "the count of Fraunhofer's encoder");
    free(memory.bytes);
}

static void check_tags(void)
{
    struct memory memory;
    struct audio_file file;
    uint8_t ape[32] = "APETAGEX\xd0\x07\0\0\x3c";
    uint8_t old[128] = "TAG";
    for (uint32_t k = 0; k < 16; k++) {
        stream.at = stream.packets = 0;
        for (uint32_t i = 0; i < (k & 3); i++) {
            stream_id3(&stream, 1000);
        }
        for (int i = 0; i < 5; i++) {
            stream_packet(&stream, 0xfffb9000, 417);
        }
        if ((k & 4) != 0) { // with a head, whose bytes the tag does not count
            ape[23] = 0x80;
            stream_add(&stream, ape, 32);
            stream_add(&stream, "contents of a tag, 28 bytes.", 28);
            stream_add(&stream, ape, 32);
        }
        if ((k & 8) != 0) {
            stream_add(&stream, old, sizeof old);
        }
        CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && file.data.place == (k & 3) * 1010 &&
                  file.data.bytes == 5 * 417 && count_packets(&file) == 5,
              "tags %u: %llu bytes", k, (unsigned long long)file.data.bytes);
        CHECK(audio_file_write(&file, 0, "1", 1) == AUDIO_FILE_FULL &&
                  audio_file_finish(&file) == AUDIO_FILE_OK,
              "these files are not changed");
        free(memory.bytes);
    }
}

static void expect_text(const struct audio_file *file, struct audio_text *text, const char *key,
                        enum audio_coding coding, const char *bytes, uint32_t count, int line)
{
    uint8_t there[64];
    CHECK(audio_file_next_text(file, text), "line %d: a text", line);
    CHECK((key == NULL) == (text->key == NULL) && (key == NULL || strcmp(key, text->key) == 0),
          "line %d: the key is %s", line, text->key == NULL ? "none" : text->key);
    CHECK(text->coding == coding && text->bytes == count && count <= sizeof there &&
              audio_file_copy(file, text->place, there, count) && memcmp(there, bytes, count) == 0,
          "line %d: %u bytes, coding %u", line, text->bytes, text->coding);
}
#define EXPECT(key, coding, bytes)                                                                 \
    expect_text(&file, &text, key, coding, bytes, sizeof(bytes) - 1, __LINE__)
#define FRAME(code, bytes) stream_frame(&stream, version, code, bytes, sizeof(bytes) - 1, stuff)

static void check_texts(void)
{
    struct memory memory;
    struct audio_file file;
    for (uint8_t version = 2; version <= 4; version++) {
        for (int k = 0; k < 4; k++) { // with zeros put in, and with one more header
            const bool stuff = k % 2 == 1, more = k >= 2 && version > 2;
            const bool old = version == 2;
            stream.at = stream.packets = 0;
            stream_id3(&stream, 0);
            size_t begin =
                stream_tag(&stream, version, (uint8_t)((stuff ? 0x80 : 0) | (more ? 0x40 : 0)));
            if (more) {
                stream_add(&stream, version == 3 ? "\0\0\0\6\0\0\0\0\0" : "\0\0\0\6\1",
                           version == 3 ? 10 : 6);
            }
            FRAME(old ? "TT2" : "TIT2", "\0T\xfftle");
            FRAME(old ? "PIC" : "APIC", "\0image/png\0\0\0\xff\xff\xff\0\xff");
            FRAME(old ? "TP1" : "TPE1", "\1\xff\xfe"
                                        "A\0\0\1b\0\0\0");
            FRAME(old ? "COM" : "COMM", "\0eng\0What");
            FRAME(old ? "COM" : "COMM", "\0engiTunNORM\0 0001");
            FRAME(old ? "TXX" : "TXXX", "\3mood\0calm\0more");
            FRAME(old ? "TZZ" : "TZZZ", "\2\0A\0B\0");
            FRAME(old ? "TAL" : "TALB", "\7what");
            FRAME(old ? "TRK" : "TRCK", "\0003/12");
            stream_add(&stream, "\0\0\0\0\0\0\0\0\0\0\0\0", 12);
            stream_tag_end(&stream, begin);
            begin = stream_tag(&stream, 3, 0);
            stream_frame(&stream, 3, "TYER", "\0001999", 5, false);
            stream_tag_end(&stream, begin);
            for (int i = 0; i < 5; i++) {
                stream_packet(&stream, 0xfffb9000, 417);
            }
            CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 5,
                  "a file with texts in version %u", version);
            struct audio_text text = {0};
            if (stuff) {
                EXPECT("title", AUDIO_LATIN1, "T\xff\0tle");
                CHECK(text.stuffed, "the reader has to know of the zeros");
                EXPECT("artist", AUDIO_UTF16,
                       "\xff\0\xfe"
                       "A\0\0\1b\0");
            }
            else {
                EXPECT("title", AUDIO_LATIN1, "T\xfftle");
                CHECK(!text.stuffed, "no zeros were put in");
                EXPECT("artist", AUDIO_UTF16,
                       "\xff\xfe"
                       "A\0\0\1b\0");
            }
            EXPECT("comments", AUDIO_LATIN1, "What");
            EXPECT(NULL, AUDIO_LATIN1, " 0001");
            CHECK(text.name_bytes == 8, "a comment with a name of its own");
            EXPECT(NULL, AUDIO_UTF8, "calm");
            CHECK(text.name_bytes == 4 && memory.bytes[text.name_place] == 'm', "its name");
            EXPECT(NULL, AUDIO_UTF16_BIG, "\0A\0B");
            EXPECT("track number", AUDIO_LATIN1, "3/12");
            EXPECT("year", AUDIO_LATIN1, "1999");
            CHECK(!audio_file_next_text(&file, &text) && !audio_file_next_text(&file, &text),
                  "a text too many");
            free(memory.bytes);
        }
    }

    stream.at = stream.packets = 0;
    for (int i = 0; i < 5; i++) {
        stream_packet(&stream, 0xfffb9000, 417);
    }
    char old[128] = "TAGA title of thirty letters, yes";
    memcpy(old + 33, "Artist   ", 9);
    memcpy(old + 93, "1999", 4);
    stream_add(&stream, old, sizeof old);
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK, "a file with an old tag");
    struct audio_text text = {0};
    EXPECT("title", AUDIO_LATIN1, "A title of thirty letters, yes");
    EXPECT("artist", AUDIO_LATIN1, "Artist");
    EXPECT("year", AUDIO_LATIN1, "1999");
    CHECK(!audio_file_next_text(&file, &text), "a text too many");
    free(memory.bytes);
}

static void check_damaged(void)
{
    struct memory memory;
    struct audio_file file;
    stream.at = stream.packets = 0;
    for (int i = 0; i < 10; i++) {
        stream_packet(&stream, 0xfffb9000, 417);
    }
    stream.bytes[4 * 417] = 0;
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 9,
          "a broken header costs one packet");
    free(memory.bytes);
    stream.bytes[4 * 417] = 0xff;
    stream.at -= 100;
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 9,
          "a file that is cut off");
    free(memory.bytes);

    uint64_t state = 88172645463325252;
    for (int round = 0; round < 600; round++) {
        stream.at = stream.packets = 0;
        if (round % 2 == 0) {
            stream_lame(&stream, 10, 576, 1000);
        }
        else {
            for (uint32_t i = 0; i < 10; i++) {
                stream_adts(&stream, 200 + i, 1, false);
            }
        }
        memory = memory_copy(stream.bytes, stream.at);
        for (int k = 0; k < 20; k++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            memory.bytes[state % stream.at] = (uint8_t)(state >> 32);
        }
        if (memory_open(&memory, &file) == AUDIO_FILE_OK) {
            struct audio_packet packet = {0};
            uint64_t end = 0;
            while (audio_file_next_packet(&file, &packet)) {
                CHECK(packet.place >= end && packet.place + packet.bytes <= file.size,
                      "packets behind one another in round %d", round);
                end = packet.place + packet.bytes;
            }
        }
        free(memory.bytes);
    }

    stream.at = 50000; // noise is no sound
    for (size_t i = 0; i < stream.at; i++) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        stream.bytes[i] = (uint8_t)(state >> 24);
    }
    CHECK(open_stream(&memory, &file) == AUDIO_FILE_UNKNOWN_TYPE, "noise");
    free(memory.bytes);
}

int main(void)
{
    check_heads();
    check_free();
    check_adts();
    check_counts();
    check_tags();
    check_texts();
    check_damaged();
    printf("audiofile_streams: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
