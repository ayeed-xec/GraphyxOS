// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any bytes as a sound file. What is read has to lie in the file, and a file that can be read is
// then made longer by our writer, after which it has to read back as the same one.

#include "../audiofile_wav/memory.h"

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

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct memory m = memory_copy(bytes, size);
    struct audio_file file, back;
    if (memory_open(&m, &file) == AUDIO_FILE_OK) {
        look(&file);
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
