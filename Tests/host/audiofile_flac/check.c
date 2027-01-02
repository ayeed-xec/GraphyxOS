// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The FLAC decoder against files that the encoder next to it makes. Then files with damage, places
// in the middle, and reads that fail. With names of files as arguments it decodes those and
// compares them with the MD5 in them.

#include "encoder.h"
#include "parts.h"

static struct audio_flac *begin(const struct audio_file *file)
{
    const size_t size = audio_flac_size(file);
    if (size == 0) {
        abort();
    }
    void *memory = aligned_alloc(64, size);
    if (memory == NULL) {
        abort();
    }
    return audio_flac_init(memory, file);
}

// Everything from `first` on is as it was made, but for the frames of `silent`, which are zeros.
static bool same_from(struct audio_flac *flac, const struct made *m, uint64_t first,
                      uint64_t silent, uint64_t silent_end, uint64_t end)
{
    const uint32_t channels = m->info.channels;
    struct audio_flac_part part;
    uint64_t at = first;
    while (audio_flac_next(flac, &part) == AUDIO_FILE_OK && part.frames > 0) {
        if (part.first != at || at + part.frames > end) {
            return false;
        }
        for (uint32_t i = 0; i < part.frames * channels; i++) {
            const uint64_t frame = at + i / channels;
            const bool zero = frame >= silent && frame < silent_end;
            if (part.damaged != zero ||
                part.samples[i] != (zero ? 0 : m->samples[at * channels + i])) {
                return false;
            }
        }
        at += part.frames;
    }
    return at == end;
}

static void check_files(void)
{
    for (uint32_t round = 0; round < 260; round++) {
        const uint32_t channels = round % 3 ? 2 : 1 + any(8);
        const uint32_t bits = round % 4 ? (const uint32_t[]){8, 16, 24, 32}[any(4)] : 4 + any(29);
        const bool varying = any(2);
        const uint64_t base = any(3) ? 0 : (uint64_t)any(1u << 30) << any(6);
        struct made m =
            make(channels, bits, 1 + any(8), varying, varying ? base : base & 0x7fffffff);
        struct memory memory = memory_copy(m.w.bytes, m.w.bits / 8);
        struct audio_file file;
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && file.type == AUDIO_FILE_FLAC &&
                  file.description.sample_rate == m.info.rate &&
                  file.description.channels_per_frame == channels && file.has_layout &&
                  file.layout.channels == channels,
              "file %u", round);
        struct audio_flac *flac = begin(&file);
        CHECK(same_from(flac, &m, 0, 0, 0, m.info.frames), "%u: %u channels, %u bits", round,
              channels, bits);
        for (int i = 0; i < 4; i++) {
            const uint64_t frame = any((uint32_t)m.info.frames + 2);
            const uint64_t from = frame < m.info.frames ? frame : m.info.frames;
            CHECK(audio_flac_seek(flac, frame) == AUDIO_FILE_OK &&
                      same_from(flac, &m, from, 0, 0, m.info.frames),
                  "%u: from frame %llu", round, (unsigned long long)frame);
        }
        free(flac);
        free(memory.bytes);
        drop_made(&m);
    }
}

static void check_damage(void)
{
    for (uint32_t round = 0; round < 60; round++) {
        struct made m = make(1 + any(2), 16, 6, round % 2, round % 3 * 1000);
        const uint32_t hurt = 1 + any(3); // one in the middle, or two
        const uint32_t last = hurt + any(2);
        struct memory memory = memory_copy(m.w.bytes, m.w.bits / 8);
        struct audio_file file;
        if (round % 5 == 0) { // blocks that are missing altogether
            memmove(memory.bytes + m.starts[hurt], memory.bytes + m.starts[last + 1],
                    memory.size - m.starts[last + 1]);
            memory.size -= m.starts[last + 1] - m.starts[hurt];
        }
        else {
            for (uint32_t b = hurt; b <= last; b++) {
                const size_t size = m.starts[b + 1] - m.starts[b];
                memory.bytes[m.starts[b] + any((uint32_t)size)] ^= (uint8_t)(1u << any(8));
            }
        }
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "open");
        struct audio_flac *flac = begin(&file);
        const uint64_t silent = m.firsts[hurt], end = m.firsts[last + 1];
        CHECK(same_from(flac, &m, 0, silent, end, m.info.frames), "round %u: blocks %u to %u",
              round, hurt, last);
        const uint64_t from = any((uint32_t)m.info.frames);
        CHECK(audio_flac_seek(flac, from) == AUDIO_FILE_OK &&
                  same_from(flac, &m, from, silent, end, m.info.frames),
              "round %u: from %llu", round, (unsigned long long)from);
        free(flac);

        // Cut off in the middle of the last block.
        memcpy(memory.bytes, m.w.bytes, m.starts[5] + 1);
        memory.size = m.starts[5] + 1;
        CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK, "open a part");
        flac = begin(&file);
        CHECK(same_from(flac, &m, 0, 0, 0, m.firsts[5]), "a file cut off");
        struct audio_flac_part part;
        CHECK(audio_flac_next(flac, &part) == AUDIO_FILE_OK && part.frames == 0, "the end stays");

        // A store that fails is reported, and does not look like the end.
        for (long calls = 0; calls < 3; calls++) {
            memory.left = calls;
            enum audio_file_error error = audio_flac_seek(flac, 0);
            if (error == AUDIO_FILE_OK) {
                error = audio_flac_next(flac, &part);
            }
            CHECK(calls > 0 && error == AUDIO_FILE_OK ? part.frames > 0
                                                      : error == AUDIO_FILE_READ_FAILED,
                  "call %ld", calls);
        }
        free(flac);
        free(memory.bytes);
        drop_made(&m);
    }
}

// Files larger than what is read at a time.
static void check_long(void)
{
    struct made m = make(2, 24, 64, true, 0);
    struct memory memory = {NULL, 0, -1};
    // The same blocks again and again would not count on, so the file is one that was made whole.
    memory = memory_copy(m.w.bytes, m.w.bits / 8);
    struct audio_file file;
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK && memory.size > 70000, "%zu bytes",
          memory.size);
    struct audio_flac *flac = begin(&file);
    CHECK(same_from(flac, &m, 0, 0, 0, m.info.frames), "a long file");
    for (uint32_t i = 0; i < 64; i++) {
        struct audio_flac_part part;
        CHECK(audio_flac_seek(flac, m.firsts[i]) == AUDIO_FILE_OK &&
                  audio_flac_next(flac, &part) == AUDIO_FILE_OK && part.first == m.firsts[i],
              "block %u", i);
    }
    free(flac);
    free(memory.bytes);
    drop_made(&m);
}

static void check_heads(void)
{
    struct made m = make(2, 16, 1, false, 0);
    static const struct {
        size_t place;
        uint8_t byte;
        enum audio_file_error error;
        const char *what;
    } wrong[] = {
        {0, 'F', AUDIO_FILE_UNKNOWN_TYPE, "another name"},
        {4, 1, AUDIO_FILE_INVALID, "another block first"},
        {7, 33, AUDIO_FILE_INVALID, "a short first block"},
        {9, 15, AUDIO_FILE_INVALID, "blocks too short"},
        {42, 1, AUDIO_FILE_INVALID, "no last block"},
        {43, 255, AUDIO_FILE_INVALID, "a block behind the end"},
    };
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        struct memory memory = memory_copy(m.w.bytes, m.w.bits / 8);
        struct audio_file file;
        memory.bytes[8] = i == 3 ? 0 : memory.bytes[8];
        memory.bytes[wrong[i].place] = wrong[i].byte;
        CHECK(memory_open(&memory, &file) == wrong[i].error, "%s", wrong[i].what);
        free(memory.bytes);
    }
    struct memory memory = memory_copy(m.w.bytes, m.w.bits / 8);
    struct audio_file file;
    CHECK(memory_open(&memory, &file) == AUDIO_FILE_OK &&
              audio_file_write(&file, 0, "1", 1) == AUDIO_FILE_FULL &&
              audio_file_add_chunk(&file, 1, "1", 1) == AUDIO_FILE_FULL &&
              audio_file_finish(&file) == AUDIO_FILE_OK &&
              memcmp(memory.bytes, m.w.bytes, memory.size) == 0,
          "these files are not changed");
    const struct audio_description d = describe(AUDIO_SIGNED, 2, 16, 2, 44100);
    CHECK(audio_file_create(&file, memory_store(&memory), AUDIO_FILE_FLAC, &d, NULL) ==
              AUDIO_FILE_BAD_FORMAT,
          "nor made");
    free(memory.bytes);
    drop_made(&m);
}

static ptrdiff_t disk_read(void *context, uint64_t place, void *bytes, size_t count)
{
    return fseek(context, (long)place, SEEK_SET) == 0 ? (ptrdiff_t)fread(bytes, 1, count, context)
                                                      : -1;
}

static void check_disk(const char *path)
{
    FILE *disk = fopen(path, "rb");
    CHECK(disk != NULL && fseek(disk, 0, SEEK_END) == 0, "%s", path);
    struct audio_file file;
    const struct audio_store store = {disk, disk_read, NULL, NULL};
    CHECK(audio_file_open(&file, store, (uint64_t)ftell(disk)) == AUDIO_FILE_OK, "%s", path);
    uint8_t head[AUDIO_FLAC_INFO];
    struct audio_flac_info info;
    CHECK(disk_read(disk, 8, head, sizeof head) == sizeof head && audio_flac_read_info(head, &info),
          "%s", path);
    struct audio_flac *flac = begin(&file);
    struct audio_flac_part part;
    struct md5 md5;
    md5_init(&md5);
    while (audio_flac_next(flac, &part) == AUDIO_FILE_OK && part.frames > 0) {
        for (uint32_t i = 0; i < part.frames * info.channels; i++) {
            uint8_t bytes[4];
            put_little(bytes, (uint32_t)part.samples[i], 4);
            md5_add(&md5, bytes, (info.bits + 7) / 8);
        }
    }
    uint8_t sum[16];
    md5_end(&md5, sum);
    CHECK(memcmp(sum, info.md5, 16) == 0, "%s: other samples", path);
    free(flac);
    fclose(disk);
}

int main(int count, char **words)
{
    if (count > 1) {
        for (int i = 1; i < count; i++) {
            check_disk(words[i]);
        }
    }
    else {
        check_files();
        check_damage();
        check_long();
        check_heads();
    }
    printf("audiofile_flac: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
