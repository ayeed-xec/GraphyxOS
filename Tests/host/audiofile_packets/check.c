// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where the packets are in files with compressed sound: MPEG-4 files with every kind of table, and
// CAF files with theirs. Then the same files cut short and damaged.

#include "movie.h"

static const struct plan plans[] = {
    {"M4A ", "mp4a", 0x40, 0, 32, false, false, true, true, false},
    {"M4B ", "mp4a", 0x40, 1, 16, true, true, true, false, true},
    {"mp42", "mp4a", 0x6b, 0, 8, false, true, false, true, false},
    {"isom", "mp4a", 0x69, 2, 4, true, false, false, false, false},
    {"M4A ", "alac", 0, 0, 32, false, true, false, false, false},
    {"M4A ", "alac", 0, 1, 0, true, false, false, false, true},
    {"mp42", ".mp3", 0, 0, 32, false, false, false, false, false},
};

// Counts the packets, each of which has to lie in the file.
static uint32_t count_packets(const struct audio_file *file)
{
    struct audio_packet packet = {0};
    uint32_t count = 0;
    while (audio_file_next_packet(file, &packet)) {
        CHECK(packet.index == count && packet.place <= file->size &&
                  packet.bytes <= file->size - packet.place,
              "packet %u", count);
        count++;
    }
    return count;
}

static void check_movies(void)
{
    static const uint32_t types[] = {AUDIO_FILE_M4A,   AUDIO_FILE_M4B, AUDIO_FILE_MPEG4,
                                     AUDIO_FILE_MPEG4, AUDIO_FILE_M4A, AUDIO_FILE_M4A,
                                     AUDIO_FILE_MPEG4};
    static const uint32_t formats[] = {AUDIO_ID_AAC,  AUDIO_ID_AAC,  AUDIO_ID_MP3, AUDIO_ID_MP3,
                                       AUDIO_ID_ALAC, AUDIO_ID_ALAC, AUDIO_ID_MP3};
    for (size_t i = 0; i < sizeof plans / sizeof *plans; i++) {
        static struct movie movie;
        make_movie(&movie, &plans[i]);
        struct memory memory = memory_copy(movie.bytes, movie.at);
        struct audio_file file;
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.type == types[i], "open %zu", i);
        const struct audio_description *d = &file.description;
        const struct audio_packet_table *t = &file.packets;
        CHECK(d->format_id == formats[i] && d->sample_rate == 44100 && d->channels_per_frame == 2,
              "format %zu", i);
        CHECK(d->frames_per_packet == (formats[i] == AUDIO_ID_AAC    ? 1024
                                       : formats[i] == AUDIO_ID_ALAC ? 4096
                                                                     : 0) &&
                  d->format_flags == (formats[i] == AUDIO_ID_ALAC ? 3 : 0),
              "frames in a packet %zu", i);
        const uint32_t cookie = strcmp(plans[i].format, "mp4a") == 0 ? 30 : i == 6 ? 0 : 24;
        CHECK(t->cookie.bytes == cookie && (cookie != 30 || memory.bytes[t->cookie.place] == 3),
              "cookie %zu: %llu", i, (unsigned long long)t->cookie.bytes);

        const bool gapless = plans[i].gapless, edit = plans[i].edit;
        CHECK(t->count == PACKETS && t->has_valid && t->priming == (edit || gapless ? 2112 : 0) &&
                  t->valid == (gapless ? 3904
                               : edit  ? 4000
                                       : 6244) &&
                  t->priming + t->valid + t->remainder == 6244,
              "the sound of %zu: %llu, %llu, %llu", i, (unsigned long long)t->priming,
              (unsigned long long)t->valid, (unsigned long long)t->remainder);

        struct audio_packet packet = {0};
        for (uint32_t k = 0; k < PACKETS; k++) {
            CHECK(audio_file_next_packet(&file, &packet) && packet.index == k &&
                      packet.first_frame == k * 1024 && packet.frames == (k < 6 ? 1024 : 100) &&
                      packet.bytes == (plans[i].size_bits == 0 ? 4 : sizes[k]),
                  "packet %u of %zu", k, i);
            uint8_t bytes[16];
            CHECK(audio_file_copy(&file, packet.place, bytes, packet.bytes) && bytes[0] == k + 1 &&
                      bytes[packet.bytes - 1] == k + 1,
                  "what is in packet %u of %zu", k, i);
        }
        CHECK(!audio_file_next_packet(&file, &packet), "a packet too many");

        struct audio_text text = {0};
        char letters[8] = {0};
        CHECK(audio_file_next_text(&file, &text) && text.key != NULL &&
                  strcmp(text.key, "title") == 0 && text.bytes == 4 && text.coding == AUDIO_UTF8 &&
                  audio_file_copy(&file, text.place, letters, 4) && strcmp(letters, "Song") == 0,
              "the title of %zu", i);
        CHECK(audio_file_next_text(&file, &text) && text.key != NULL &&
                  strcmp(text.key, "artist") == 0 && text.bytes == 5,
              "the artist of %zu", i);
        CHECK(audio_file_next_text(&file, &text) == gapless &&
                  (!gapless || (text.key == NULL && text.name_bytes == 8)),
              "a text of a program in %zu", i);
        CHECK(audio_file_write(&file, 0, "1", 1) == AUDIO_FILE_FULL &&
                  audio_file_set_texts(&file, NULL, 0) == AUDIO_FILE_BAD_FORMAT &&
                  audio_file_finish(&file) == AUDIO_FILE_OK &&
                  memcmp(memory.bytes, movie.bytes, movie.at) == 0,
              "these files are not changed");
        free(memory.bytes);
    }
}

static void check_damaged_movies(void)
{
    uint64_t state = 88172645463325252;
    for (size_t i = 0; i < sizeof plans / sizeof *plans; i++) {
        static struct movie movie;
        make_movie(&movie, &plans[i]);
        for (size_t size = 0; size < movie.at; size += 1 + size / 64) {
            struct memory memory = memory_copy(movie.bytes, size);
            struct audio_file file;
            if (memory_open(&memory, &file) == AUDIO_FILE_OK) {
                CHECK(count_packets(&file) <= PACKETS, "%zu of %zu bytes", size, movie.at);
            }
            free(memory.bytes);
        }
        for (int round = 0; round < 400; round++) {
            struct memory memory = memory_copy(movie.bytes, movie.at);
            for (int k = 0; k < 3; k++) {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                memory.bytes[(state >> 20) % movie.at] = (uint8_t)(state >> 8);
            }
            struct audio_file file;
            if (memory_open(&memory, &file) == AUDIO_FILE_OK) {
                count_packets(&file);
                struct audio_text text = {0};
                while (audio_file_next_text(&file, &text)) {
                    CHECK(text.bytes <= file.size - text.place, "a text outside the file");
                }
            }
            free(memory.bytes);
        }
    }
}

// A CAF file with this description and table around 300 bytes of sound.
static struct memory make_caf(const char *format, uint32_t packet_bytes, uint32_t packet_frames,
                              uint64_t count, const char *table, size_t table_size)
{
    uint8_t bytes[600] = {0}, *const b = bytes;
    size_t at = 0;
    PUT("caff\0\1\0\0desc\0\0\0\0\0\0\0\x20");
    put_big(b + at, 0x40e5888000000000, 8);
    memcpy(b + at + 8, format, 4);
    put_big(b + at + 16, packet_bytes, 4);
    put_big(b + at + 20, packet_frames, 4);
    put_big(b + at + 24, 2, 4);
    at += 32;
    PUT("kuki\0\0\0\0\0\0\0\5cooki");
    if (table != NULL) {
        PUT("pakt");
        put_big(b + at, 24 + table_size, 8);
        put_big(b + at + 8, count, 8);
        put_big(b + at + 16, 3074, 8);
        put_big(b + at + 24, 2112, 4);
        put_big(b + at + 28, 958, 4);
        memcpy(b + at + 32, table, table_size);
        at += 32 + table_size;
    }
    PUT("data\0\0\0\0\0\0\1\x30\0\0\0\0");
    return memory_copy(b, at + 300);
}

static void check_cafs(void)
{
    struct audio_file file;
    struct audio_packet packet = {0};
    // 1, 130 and 127 bytes, and then more than there is
    struct memory memory = make_caf("aac ", 0, 1024, 4, "\1\x81\2\x7f\x7f", 5);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK &&
              file.description.format_id == AUDIO_ID_AAC &&
              file.description.frames_per_packet == 1024 && file.packets.cookie.bytes == 5 &&
              file.packets.count == 4 && file.packets.valid == 3074 &&
              file.packets.priming == 2112 && file.packets.remainder == 958,
          "what a file with packets says");
    static const uint32_t wanted[] = {1, 130, 127};
    uint64_t place = file.data.place;
    for (uint32_t i = 0; i < 3; i++) {
        CHECK(audio_file_next_packet(&file, &packet) && packet.bytes == wanted[i] &&
                  packet.place == place && packet.frames == 1024 && packet.first_frame == i * 1024,
              "packet %u", i);
        place += wanted[i];
    }
    CHECK(!audio_file_next_packet(&file, &packet), "a packet behind the end");
    CHECK(audio_file_write(&file, 0, "1", 1) == AUDIO_FILE_BAD_FORMAT, "packets are not written");
    const struct audio_text_item title = {"title", "New"};
    CHECK(audio_file_set_texts(&file, &title, 1) == AUDIO_FILE_OK &&
              audio_file_finish(&file) == AUDIO_FILE_OK &&
              memory_open(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 3,
          "but texts are");
    free(memory.bytes);

    memory = make_caf("vorb", 0, 0, 2, "\5\x0a\x6\x81\0", 5); // pairs
    packet = (struct audio_packet){0};
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "pairs");
    CHECK(audio_file_next_packet(&file, &packet) && packet.bytes == 5 && packet.frames == 10 &&
              audio_file_next_packet(&file, &packet) && packet.bytes == 6 && packet.frames == 128 &&
              packet.first_frame == 10 && !audio_file_next_packet(&file, &packet),
          "what pairs say");
    free(memory.bytes);

    memory = make_caf("ima4", 68, 64, 0, NULL, 0); // all the same
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.packets.count == 4 &&
              count_packets(&file) == 4 && !file.packets.has_valid,
          "packets of one size");
    free(memory.bytes);
    memory = make_caf("ima4", 68, 64, 0, "", 0); // and a table that only says what is sound
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.packets.count == 4 &&
              file.packets.has_valid && file.packets.valid == 3074,
          "a table without packets");
    free(memory.bytes);

    memory = make_caf("aac ", 0, 1024, 0, NULL, 0);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_INVALID, "no table");
    free(memory.bytes);
    memory = make_caf("aac ", 0, 1024, 1, "\x8f\xff\xff\xff\x7f", 5); // 2^32 - 1
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 0, "large");
    free(memory.bytes);
    memory = make_caf("aac ", 0, 1024, 1, "\x81\x80\x80\x80\x80\1", 6);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && count_packets(&file) == 0, "too large");
    free(memory.bytes);
    memory = make_caf("aac ", 0, 1024, 1ull << 63, "", 0);
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_INVALID, "less than no packets");
    free(memory.bytes);
}

int main(void)
{
    check_movies();
    check_damaged_movies();
    check_cafs();
    printf("audiofile_packets: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
