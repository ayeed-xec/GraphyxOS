/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "wire.h"

#include <string.h>

static size_t padded(size_t size)
{
    return (size + 7) & ~(size_t)7;
}

/* The bytes are one path and the 0 that ends it. */
static bool is_path(const unsigned char *bytes, size_t size)
{
    return size >= 2 && size <= WIRE_PATH_BYTES && bytes[0] == '/' &&
           memchr(bytes, 0, size) == bytes + size - 1;
}

bool wire_read_request(const void *message, size_t length, struct wire_request *head,
                       const char **paths)
{
    const unsigned char *at = message;
    size_t left;

    if (length < sizeof(*head) || length > WIRE_REQUEST_MAX) {
        return false;
    }
    memcpy(head, message, sizeof(*head));
    at += sizeof(*head);
    left = length - sizeof(*head);
    if (head->version != WIRE_VERSION || head->path_count == 0 ||
        head->path_count > WIRE_PATHS_MAX || head->path_bytes != left) {
        return false;
    }
    *paths = (const char *)at;
    for (uint32_t i = 0; i < head->path_count; i++) {
        const unsigned char *const end = left > 0 ? memchr(at, 0, left) : NULL;
        size_t size;

        if (end == NULL) {
            return false;
        }
        size = (size_t)(end - at) + 1;
        if (!is_path(at, size)) {
            return false;
        }
        at += size;
        left -= size;
    }
    return left == 0;
}

void batch_begin(struct batch *batch)
{
    batch->used = sizeof(struct wire_batch);
    batch->count = 0;
    batch->lost = false;
}

void batch_add(struct batch *batch, const struct wire_event *event, const char *path, size_t length)
{
    const size_t size = padded(length + 1);
    struct wire_event head = *event;

    batch->last_id = event->id;
    if (batch->lost) {
        return;
    }
    if (WIRE_BATCH_MAX - batch->used < sizeof(head) + size) {
        batch_begin(batch);
        batch->lost = true;
        return;
    }
    head.path_bytes = (uint32_t)length + 1;
    memcpy(batch->bytes + batch->used, &head, sizeof(head));
    batch->used += sizeof(head);
    /* Nothing of this process's memory leaves with the padding. */
    memset(batch->bytes + batch->used + size - 8, 0, 8);
    memcpy(batch->bytes + batch->used, path, length);
    batch->used += size;
    batch->count++;
}

void batch_finish(struct batch *batch, uint64_t sequence)
{
    const struct wire_batch head = {WIRE_VERSION, batch->count, sequence};

    memcpy(batch->bytes, &head, sizeof(head));
}

static bool next(struct batch_reader *reader, struct wire_event *event, const char **path)
{
    size_t size;

    if (reader->left < sizeof(*event)) {
        return false;
    }
    memcpy(event, reader->bytes, sizeof(*event));
    if (event->path_bytes > WIRE_PATH_BYTES) {
        return false;
    }
    size = sizeof(*event) + padded(event->path_bytes);
    if (reader->left < size || !is_path(reader->bytes + sizeof(*event), event->path_bytes)) {
        return false;
    }
    *path = (const char *)reader->bytes + sizeof(*event);
    reader->bytes += size;
    reader->left -= size;
    reader->count--;
    return true;
}

bool batch_open(struct batch_reader *reader, const void *message, size_t length,
                struct wire_batch *head)
{
    struct batch_reader all;
    struct wire_event event;
    const char *path;

    if (length < sizeof(*head) || length > WIRE_BATCH_MAX) {
        return false;
    }
    memcpy(head, message, sizeof(*head));
    *reader = (struct batch_reader){(const unsigned char *)message + sizeof(*head),
                                    length - sizeof(*head), head->count};
    if (head->version != WIRE_VERSION) {
        return false;
    }
    all = *reader;
    while (all.count > 0) {
        if (!next(&all, &event, &path)) {
            return false;
        }
    }
    return all.left == 0;
}

bool batch_next(struct batch_reader *reader, struct wire_event *event, const char **path)
{
    return reader->count > 0 && next(reader, event, path);
}
