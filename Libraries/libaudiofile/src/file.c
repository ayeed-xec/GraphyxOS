// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_file.h"

#include <string.h>

#include "parts.h"

// The last one looks for packets anywhere near the beginning.
static const struct audio_kind *const kinds[] = {&audio_kind_wave,  &audio_kind_aiff,
                                                 &audio_kind_caf,   &audio_kind_flac,
                                                 &audio_kind_mpeg4, &audio_kind_stream};

const struct audio_kind *audio_kind_of(uint32_t type)
{
    switch (type) {
    case AUDIO_FILE_WAVE:
        return &audio_kind_wave;
    case AUDIO_FILE_RF64:
    case AUDIO_FILE_BW64:
        return &audio_kind_wave64;
    case AUDIO_FILE_AIFF:
    case AUDIO_FILE_AIFC:
        return &audio_kind_aiff;
    case AUDIO_FILE_CAF:
        return &audio_kind_caf;
    case AUDIO_FILE_FLAC:
        return &audio_kind_flac;
    case AUDIO_FILE_MPEG4:
    case AUDIO_FILE_M4A:
    case AUDIO_FILE_M4B:
        return &audio_kind_mpeg4;
    case AUDIO_FILE_MP1:
    case AUDIO_FILE_MP2:
    case AUDIO_FILE_MP3:
    case AUDIO_FILE_ADTS:
        return &audio_kind_stream;
    default:
        return NULL;
    }
}

bool audio_get(const struct audio_file *file, uint64_t place, void *bytes, size_t count)
{
    return place <= file->size && count <= file->size - place &&
           file->store.read(file->store.context, place, bytes, count) == (ptrdiff_t)count;
}

bool audio_put(const struct audio_file *file, uint64_t place, const void *bytes, size_t count)
{
    return file->store.write != NULL && file->store.write(file->store.context, place, bytes, count);
}

enum audio_file_error audio_file_open(struct audio_file *file, struct audio_store store,
                                      uint64_t size)
{
    *file = (struct audio_file){.store = store, .size = size};
    uint8_t head[16] = {0};
    const size_t count = size < sizeof head ? (size_t)size : sizeof head;
    if (!audio_get(file, 0, head, count)) {
        return AUDIO_FILE_READ_FAILED;
    }
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) {
        if (kinds[i]->recognise(file, head, count)) {
            return kinds[i]->open(file);
        }
    }
    return AUDIO_FILE_UNKNOWN_TYPE;
}

enum audio_file_error audio_file_create(struct audio_file *file, struct audio_store store,
                                        uint32_t type, const struct audio_description *description,
                                        const struct audio_layout *layout)
{
    const struct audio_kind *kind = audio_kind_of(type);
    if (kind == NULL) {
        return AUDIO_FILE_UNKNOWN_TYPE;
    }
    if (layout != NULL && layout->channels != description->channels_per_frame) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    *file = (struct audio_file){
        .store = store, .type = type, .description = *description, .fresh = true};
    if (layout != NULL) {
        file->has_layout = true;
        file->layout = *layout;
    }
    return kind->create(file);
}

enum audio_file_error audio_file_read(const struct audio_file *file, uint64_t place, void *bytes,
                                      size_t count, size_t *done)
{
    const uint64_t left = place < file->data.bytes ? file->data.bytes - place : 0;
    const size_t some = left < count ? (size_t)left : count;
    *done = 0;
    if (some > 0 && !audio_get(file, file->data.place + place, bytes, some)) {
        return AUDIO_FILE_READ_FAILED;
    }
    *done = some;
    return AUDIO_FILE_OK;
}

enum audio_file_error audio_file_write(struct audio_file *file, uint64_t place, const void *bytes,
                                       size_t count)
{
    const uint64_t most = audio_kind_of(file->type)->most;
    if (place > file->data.bytes) {
        return AUDIO_FILE_INVALID;
    }
    if (file->description.bytes_per_frame == 0 && file->type == AUDIO_FILE_CAF) { // packets
        return AUDIO_FILE_BAD_FORMAT;
    }
    const uint64_t begin = file->data.place + place;
    if (begin > most || count > most - begin) {
        return AUDIO_FILE_FULL;
    }
    const uint64_t end = begin + count;
    const uint64_t room = file->holder.place + file->holder.bytes;
    if (end > room && file->end != room) {
        return AUDIO_FILE_NOT_LAST;
    }
    if (!audio_put(file, begin, bytes, count)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    file->touched = true;
    if (end > room) {
        file->holder.bytes = end - file->holder.place;
        file->end = end;
        file->size = end > file->size ? end : file->size;
    }
    if (end - file->data.place > file->data.bytes) {
        file->data.bytes = end - file->data.place;
        file->changed = true;
    }
    return AUDIO_FILE_OK;
}

enum audio_file_error audio_chunk_begin(struct audio_file *file, uint32_t id, uint64_t bytes,
                                        uint64_t *contents)
{
    const struct audio_kind *kind = audio_kind_of(file->type);
    const uint64_t pad = file->end % kind->align;
    const uint64_t place = file->end + pad;
    if (bytes > AUDIO_CHUNK_MOST || place > kind->most || bytes > kind->most - place ||
        kind->most - place - bytes < AUDIO_CHUNK_HEAD + 1) {
        return AUDIO_FILE_FULL;
    }
    uint8_t head[AUDIO_CHUNK_HEAD];
    const size_t size = kind->chunk_head(file, id, bytes, head);
    if ((pad != 0 && !audio_put(file, file->end, "", 1)) || !audio_put(file, place, head, size)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    *contents = place + size;
    return AUDIO_FILE_OK;
}

void audio_chunk_end(struct audio_file *file, uint64_t end)
{
    file->end = end;
    file->size = end > file->size ? end : file->size;
    file->changed = true;
}

enum audio_file_error audio_file_add_chunk(struct audio_file *file, uint32_t id, const void *bytes,
                                           size_t count)
{
    uint64_t place;
    const enum audio_file_error error = audio_chunk_begin(file, id, count, &place);
    if (error != AUDIO_FILE_OK) {
        return error;
    }
    if (!audio_put(file, place, bytes, count)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    audio_chunk_end(file, place + count);
    return AUDIO_FILE_OK;
}

enum audio_file_error audio_file_finish(struct audio_file *file)
{
    const struct audio_kind *kind = audio_kind_of(file->type);
    if (file->touched && !file->fresh && kind->touch != NULL) {
        const enum audio_file_error error = kind->touch(file);
        if (error != AUDIO_FILE_OK) {
            return error;
        }
    }
    file->touched = false;
    if (!file->changed) {
        return AUDIO_FILE_OK;
    }
    const uint64_t pad = file->end % kind->align;
    const uint64_t size = file->end + pad;
    if ((pad != 0 && !audio_put(file, file->end, "", 1)) ||
        (file->size > size && !file->store.cut(file->store.context, size))) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    file->size = size;
    const enum audio_file_error error = kind->finish(file);
    file->changed = error != AUDIO_FILE_OK;
    return error;
}

bool audio_chunk_next(const struct audio_file *file, uint64_t end, struct audio_chunk *chunk)
{
    const struct audio_kind *kind = audio_kind_of(file->type);
    uint64_t place = file->first_chunk;
    if (chunk->place != 0) {
        place = chunk->place + chunk->bytes;
        place += place % kind->align;
    }
    struct audio_chunk next;
    if (place >= end || !kind->chunk_at(file, place, &next)) {
        return false;
    }
    if (next.place == file->holder.place) { // its size is not in a file that is not finished
        next.bytes = file->holder.bytes;
    }
    if (next.bytes > file->size - next.place) {
        return false;
    }
    *chunk = next;
    return true;
}

bool audio_file_next_chunk(const struct audio_file *file, struct audio_chunk *chunk)
{
    return audio_chunk_next(file, file->end, chunk);
}
