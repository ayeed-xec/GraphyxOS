// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Writes a small file of every type into a directory, for the fuzzer to begin with.

#include "../audiofile_flac/encoder.h"
#include "../audiofile_packets/movie.h"
#include "../audiofile_streams/streams.h"
#include "audio_text.h"

static bool save(const char *directory, const char *name, const void *bytes, size_t size)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *out = fopen(path, "wb");
    return out != NULL && fwrite(bytes, 1, size, out) == size && fclose(out) == 0;
}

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
    static const struct audio_text_item texts[] = {{"title", "Song"}, {"comments", "odd"}};
    static const struct audio_marker_item markers[] = {{0, 1, 0, "begin"}, {2, 2, 0, NULL}};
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
            audio_file_write(&file, 0, "twelve bytes", 12) != 0 ||
            audio_file_set_texts(&file, texts, 2) != 0 ||
            audio_file_set_markers(&file, markers, 2) != 0 || audio_file_finish(&file) != 0) {
            return 1;
        }
        if (!save(words[1], files[i].name, m.bytes, m.size)) {
            return 1;
        }
        free(m.bytes);
    }
    for (uint32_t i = 0; i < 24; i++) {
        struct made m = make(1 + i % 3, i % 4 ? 16 : 32, 1 + i % 2, i % 5 == 0, 0);
        char name[16];
        snprintf(name, sizeof name, "flac%u", i);
        if (!save(words[1], name, m.w.bytes, m.w.bits / 8)) {
            return 1;
        }
        drop_made(&m);
    }
    static const struct plan plans[] = {
        {"M4A ", "mp4a", 0x40, 0, 32, false, false, true, true, false},
        {"M4B ", "mp4a", 0x40, 1, 16, true, true, true, false, true},
        {"isom", "mp4a", 0x69, 2, 4, true, false, false, false, false},
        {"M4A ", "alac", 0, 0, 0, false, true, false, false, false},
    };
    for (uint32_t i = 0; i < sizeof plans / sizeof *plans; i++) {
        static struct movie movie;
        char name[16];
        make_movie(&movie, &plans[i]);
        snprintf(name, sizeof name, "movie%u", i);
        if (!save(words[1], name, movie.bytes, movie.at)) {
            return 1;
        }
    }
    // 1, 130 and 2 bytes of AAC
    static const uint8_t packets[300] =
        "caff\0\1\0\0desc\0\0\0\0\0\0\0\x20\x40\xe5\x88\x80\0\0\0\0"
        "aac \0\0\0\0\0\0\0\0\0\0\4\0\0\0\0\2\0\0\0\0kuki\0\0\0\0\0\0\0\5cooki"
        "pakt\0\0\0\0\0\0\0\x1c\0\0\0\0\0\0\0\3\0\0\0\0\0\0\4\0"
        "\0\0\0\0\0\0\0\0\1\x81\2\2data\xff\xff\xff\xff\xff\xff\xff\xff\0\0\0\0";
    if (!save(words[1], "packets", packets, sizeof packets)) {
        return 1;
    }
    static struct stream streams[3];
    for (uint8_t version = 2; version <= 4; version++) {
        const size_t begin = stream_tag(&streams[0], version, version == 3 ? 0x80 : 0);
        stream_frame(&streams[0], version, version == 2 ? "TT2" : "TIT2", "\0T\xfftle", 6,
                     version == 3);
        stream_frame(&streams[0], version, version == 2 ? "TXX" : "TXXX", "\3mood\0calm", 10,
                     false);
        stream_tag_end(&streams[0], begin);
    }
    stream_lame(&streams[0], 6, 576, 1000);
    for (uint32_t i = 0; i < 8; i++) {
        stream_adts(&streams[1], 60 + i * 9, 1 + i % 2, false);
        stream_packet(&streams[2], 0xfffb0000, 300); // whose length has to be found
    }
    for (uint32_t i = 0; i < 3; i++) {
        char name[16];
        snprintf(name, sizeof name, "stream%u", i);
        if (!save(words[1], name, streams[i].bytes, streams[i].at)) {
            return 1;
        }
    }
    return checks != 0;
}
