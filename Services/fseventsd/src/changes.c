/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "changes.h"

#include "hash.h"

void changes_note(struct changes *changes, const char *path, uint64_t id)
{
    const uint64_t hash = hash_string(0, path);
    struct change *const row = changes->row[hash % CHANGES_ROWS];
    uint64_t *const forgotten = &changes->forgotten[hash % CHANGES_ROWS];
    struct change *oldest = row;

    for (struct change *c = row; c < row + CHANGES_ROW; c++) {
        if (c->id != 0 && c->hash == hash) {
            c->id = id;
            return;
        }
        oldest = c->id < oldest->id ? c : oldest;
    }
    *forgotten = oldest->id > *forgotten ? oldest->id : *forgotten;
    *oldest = (struct change){hash, id};
}

static uint64_t last_change(const struct changes *changes, const char *path)
{
    const uint64_t hash = hash_string(0, path);
    const struct change *const row = changes->row[hash % CHANGES_ROWS];

    for (const struct change *c = row; c < row + CHANGES_ROW; c++) {
        if (c->id != 0 && c->hash == hash) {
            return c->id;
        }
    }
    return changes->forgotten[hash % CHANGES_ROWS];
}

int changes_since(const struct changes *changes, char *path, size_t length, uint64_t since,
                  size_t *top)
{
    size_t parent = 1; /* the root directory is never another one */

    if (changes->everywhere > since) {
        *top = 1;
        return 1;
    }
    for (size_t end = 2; length > 1 && end <= length; end++) {
        const char next = path[end];
        uint64_t last;

        if (end < length && next != '/') {
            continue;
        }
        path[end] = 0;
        last = last_change(changes, path);
        path[end] = next;
        if (last > since) {
            *top = parent;
            return 1;
        }
        parent = end;
    }
    return 0;
}
