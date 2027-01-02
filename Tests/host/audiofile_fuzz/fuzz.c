// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any bytes as a sound file. What is read has to lie in the file, and a file that can be read is
// then made longer by our writer, after which it has to read back as the same one. FLAC files are
// decoded instead, from the beginning and from a place in the middle; the checksums of their blocks
// are not looked at in this build, as a fuzzer does not guess them.

#include "../audiofile_wav/memory.h"
#include "audio_flac.h"
#include "audio_packets.h"
#include "audio_text.h"

#define HAVE(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("line %d: " #condition "\n", __LINE__);                                         \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static void look(const struct audio_file *file)
{
    struct audio_format format;
    HAVE(audio_format_read(&file->description, &format));
    HAVE(file->data.place <= file->size && file->data.bytes <= file->size - file->data.place);
    HAVE(file->end <= file->size);
    HAVE(!file->has_layout || file->layout.channels == format.channels);

    struct audio_chunk chunk = {0};
    uint64_t behind = 0;
    while (audio_file_next_chunk(file, &chunk)) {
        HAVE(chunk.place > behind && chunk.bytes <= file->size - chunk.place);
        behind = chunk.place + chunk.bytes;
    }
    HAVE(behind == file->end);

    uint8_t bytes[64];
    size_t done;
    HAVE(audio_file_read(file, 0, bytes, sizeof bytes, &done) == AUDIO_FILE_OK);
    HAVE(done == (file->data.bytes < sizeof bytes ? file->data.bytes : sizeof bytes));
}

// All texts and markers. They have to end, and to lie in the file.
static void read_words(const struct audio_file *file)
{
    struct audio_text text = {0};
    while (audio_file_next_text(file, &text)) {
        HAVE(text.place <= file->size && text.bytes <= file->size - text.place);
        HAVE(text.name_place <= file->size && text.name_bytes <= file->size - text.name_place);
    }
    struct audio_marker marker = {0};
    while (audio_file_next_marker(file, &marker)) {
        HAVE(marker.frame >= 0);
    }
    struct audio_label label = {0};
    while (audio_file_next_label(file, &label)) {
        HAVE(label.place <= file->size && label.bytes <= file->size - label.place);
    }
}

// Ours in place of those that the file had.
static void write_words(struct audio_file *file)
{
    static const struct audio_text_item title = {"title", "Ours"};
    static const struct audio_marker_item item = {5, 6, 0, "here"};
    HAVE(audio_file_set_texts(file, &title, 1) == AUDIO_FILE_OK);
    struct audio_text text = {0};
    HAVE(audio_file_next_text(file, &text) && text.bytes == 4);
    HAVE(!audio_file_next_text(file, &text));
    const enum audio_file_error error = audio_file_set_markers(file, &item, 1);
    HAVE(error == AUDIO_FILE_OK ||
         (error == AUDIO_FILE_BAD_FORMAT && file->type == AUDIO_FILE_CAF));
    if (error == AUDIO_FILE_OK) {
        struct audio_marker marker = {0};
        struct audio_label label = {0};
        HAVE(audio_file_next_marker(file, &marker) && marker.frame == 5 && marker.label == 6);
        HAVE(!audio_file_next_marker(file, &marker));
        HAVE(audio_file_next_label(file, &label) && label.id == 6 && label.bytes == 4);
        HAVE(!audio_file_next_label(file, &label));
    }
}

static void decode(const struct audio_file *file)
{
    const size_t size = audio_flac_size(file);
    HAVE(size > 0);
    void *memory = aligned_alloc(64, size);
    HAVE(memory != NULL);
    struct audio_flac *flac = audio_flac_init(memory, file);
    HAVE(flac != NULL);
    const uint32_t channels = file->description.channels_per_frame;
    uint64_t at = 0;
    int64_t sum = 0;
    for (int round = 0; round < 2; round++) {
        // Silence in place of lost blocks can be long, so this ends after some parts.
        for (int i = 0; i < 40; i++) {
            struct audio_flac_part part;
            HAVE(audio_flac_next(flac, &part) == AUDIO_FILE_OK);
            if (part.frames == 0) {
                break;
            }
            HAVE(part.first == at);
            at += part.frames;
            sum += part.samples[0];
            sum += part.samples[(size_t)part.frames * channels - 1];
        }
        at /= 2;
        HAVE(audio_flac_seek(flac, at) == AUDIO_FILE_OK);
    }
    static volatile int64_t kept;
    kept = sum;
    (void)kept;
    free(memory);
}

static uint64_t read_packets(const struct audio_file *file)
{
    struct audio_packet packet = {0};
    uint64_t count = 0;
    while (audio_file_next_packet(file, &packet)) {
        HAVE(packet.place <= file->size && packet.bytes <= file->size - packet.place);
        HAVE(packet.index == count++);
    }
    HAVE(file->packets.cookie.place <= file->size &&
         file->packets.cookie.bytes <= file->size - file->packets.cookie.place);
    return count;
}

// Packets are only read, but the texts of a CAF file can be written.
static void check_packets(struct memory *m, struct audio_file *file)
{
    const uint64_t count = read_packets(file);
    read_words(file);
    if (file->type == AUDIO_FILE_CAF) {
        struct audio_file back;
        write_words(file);
        HAVE(audio_file_finish(file) == AUDIO_FILE_OK && memory_open(m, &back) == AUDIO_FILE_OK);
        HAVE(back.data.bytes == file->data.bytes && read_packets(&back) == count);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct memory m = memory_copy(bytes, size);
    struct audio_file file, back;
    const enum audio_file_error opened = memory_open(&m, &file);
    if (opened == AUDIO_FILE_OK && file.type == AUDIO_FILE_FLAC) {
        read_words(&file);
        decode(&file);
    }
    else if (opened == AUDIO_FILE_OK && file.description.bytes_per_frame == 0) {
        check_packets(&m, &file);
    }
    else if (opened == AUDIO_FILE_OK) {
        look(&file);
        read_words(&file);
        static const uint8_t frame[AUDIO_MAX_CHANNELS * 8];
        const size_t count = file.description.bytes_per_frame;
        const uint64_t before = file.data.bytes;
        const uint64_t whole = before / count * count;
        const enum audio_file_error wrote = audio_file_write(&file, whole, frame, count);
        HAVE(wrote == AUDIO_FILE_OK || wrote == AUDIO_FILE_NOT_LAST);
        const bool longer = wrote == AUDIO_FILE_OK;
        HAVE(file.data.bytes == (longer ? whole + count : before));
        HAVE(audio_file_add_chunk(&file, AUDIO_CODE('M', 'i', 'n', 'e'), "chunk", 5) ==
             AUDIO_FILE_OK);
        write_words(&file);
        if (audio_file_finish(&file) == AUDIO_FILE_OK) {
            HAVE(memory_open(&m, &back) == AUDIO_FILE_OK);
            look(&back);
            HAVE(memcmp(&back.description, &file.description, sizeof back.description) == 0);
            HAVE(back.data.place == file.data.place);
            HAVE(back.data.bytes == file.data.bytes);
        }
    }
    free(m.bytes);
    return 0;
}
