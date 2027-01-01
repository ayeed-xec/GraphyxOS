/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Row D1: whatever a caller gives as method, target, name and value, a
 * request that is written is one request with exactly that one field, and a
 * request that is refused has not begun.
 */

#include "../cfnetwork_http1/reader.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void must(bool ok)
{
    if (!ok)
        abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    size_t part[4], at = 0;
    const uint8_t *start[4];
    struct h1_writer w;
    struct message m;
    uint8_t *out;
    size_t room;

    if (size < 4)
        return 0;
    for (int i = 0; i < 4; i++)
        part[i] = data[i];
    data += 4;
    size -= 4;
    for (int i = 0; i < 4; i++) {
        if (part[i] > size - at || i == 3)
            part[i] = size - at;
        start[i] = data + at;
        at += part[i];
    }

    room = size + 32;
    out = malloc(room);
    must(out != NULL);
    h1_writer_start(&w, out, room);
    h1_write_request_line(&w, start[0], part[0], start[1], part[1]);
    if (w.result != H1_OK)
        must(w.length == 0);
    h1_write_field(&w, start[2], part[2], start[3], part[3]);
    if (h1_write_end(&w) != H1_OK) {
        free(out);
        return 0;
    }

    message_read(out, w.length, true, H1_ASKED_OTHER, piece_all, NULL, &m);
    if (m.result == H1_E_FIELD_BYTE) {
        /* A control byte in a value is sent as the caller gave it, and our own reader refuses
           it. It ends no line. */
        bool control = false;

        for (size_t i = 0; i < part[3]; i++)
            control |= start[3][i] < 0x20 || start[3][i] == 0x7f;
        must(control);
    }
    else if (m.head_ok) {
        must(m.field_count == 1);
        must(m.request.method.length == part[0]);
        must(memcmp(m.head + m.request.method.offset, start[0], part[0]) == 0);
        must(m.request.target.length == part[1]);
        must(memcmp(m.head + m.request.target.offset, start[1], part[1]) == 0);
        must(m.fields[0].name.length == part[2]);
        must(memcmp(m.head + m.fields[0].name.offset, start[2], part[2]) == 0);
        must(m.fields[0].value.length <= part[3]);
        must(m.consumed == w.length);
    }
    else {
        must(m.result == H1_E_LINE_SIZE); /* nothing else may be wrong with it */
    }
    message_free(&m);
    free(out);
    return 0;
}
