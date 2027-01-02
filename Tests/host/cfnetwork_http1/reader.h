/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CFNETWORK_TEST_READER_H
#define CFNETWORK_TEST_READER_H

/*
 * Reads one message with the HTTP/1 core the way a connection would: the
 * input arrives in pieces, and every piece and every buffer handed to the
 * core is a block of exactly its size, so that a sanitizer sees any read or
 * write one byte outside it. Used by the suites and by the fuzz targets.
 */

#include "http1.h"

#include <stdlib.h>
#include <string.h>

struct message {
    enum h1_result result; /* H1_OK, or why the message was refused */
    bool head_ok;          /* the head was parsed; the values below hold */
    bool is_request;
    struct h1_response response;
    struct h1_request request;
    struct h1_framing framing;
    uint8_t *head; /* the head as the parser left it; spans point here */
    struct h1_field *fields;
    size_t field_count;
    uint8_t *body;
    size_t body_length;
    uint8_t *trailer_block;
    struct h1_field *trailers;
    size_t trailer_count;
    enum h1_proof proof;
    size_t consumed; /* input bytes that belong to the message */
};

/* How large the next piece is, given how much is left (at least 1). */
typedef size_t (*piece_size)(void *context, size_t left);

/* A block of exactly `length` bytes. A block of none is real, and no byte of it may be read. */
static void *exact_copy(const uint8_t *bytes, size_t length)
{
    uint8_t *copy = malloc(length);

    if (!copy && length)
        abort();
    if (length)
        memcpy(copy, bytes, length);
    return copy;
}

static uint8_t *joined(uint8_t *old, size_t old_length, const uint8_t *more, size_t more_length)
{
    uint8_t *block = malloc(old_length + more_length);

    if (!block && old_length + more_length)
        abort();
    if (old_length)
        memcpy(block, old, old_length);
    if (more_length)
        memcpy(block + old_length, more, more_length);
    free(old);
    return block;
}

static void message_free(struct message *m)
{
    free(m->head);
    free(m->fields);
    free(m->body);
    free(m->trailer_block);
    free(m->trailers);
    memset(m, 0, sizeof *m);
}

/*
 * Read one message from input[0, length). `asked` matters for a response
 * only. The caller frees the result with message_free.
 */
static void message_read(const uint8_t *input, size_t length, bool is_request, enum h1_asked asked,
                         piece_size next_size, void *context, struct message *m)
{
    enum { IN_HEAD, IN_BODY, IN_TRAILERS, FINISHED } phase = IN_HEAD;
    struct h1_head_state find = {0};
    struct h1_body body;
    uint8_t *collected = NULL; /* the head, or the trailer block, so far */
    size_t collected_length = 0;
    size_t arrived = 0;

    memset(m, 0, sizeof *m);
    memset(&body, 0, sizeof body);
    m->is_request = is_request;
    m->result = H1_MORE;

    while (phase != FINISHED && arrived < length) {
        size_t size = next_size(context, length - arrived);
        uint8_t *piece;
        size_t at = 0;

        if (size == 0 || size > length - arrived)
            size = length - arrived;
        piece = exact_copy(input + arrived, size);
        arrived += size;

        while (phase != FINISHED) {
            if (phase == IN_HEAD || phase == IN_TRAILERS) {
                size_t end = 0;
                enum h1_result r;

                if (at == size)
                    break;
                collected = joined(collected, collected_length, piece + at, size - at);
                collected_length += size - at;
                at = size;
                r = h1_head_find(&find,
                                 phase == IN_HEAD
                                     ? (is_request ? H1_HEAD_REQUEST : H1_HEAD_RESPONSE)
                                     : H1_HEAD_TRAILERS,
                                 collected, collected_length, &end);
                if (r == H1_MORE)
                    break;
                if (r != H1_OK) {
                    m->result = r;
                    phase = FINISHED;
                    break;
                }

                /* What came after the block goes back to be read as the next part. */
                size_t extra = collected_length - end;
                uint8_t *block = exact_copy(collected, end);
                struct h1_field *table = malloc(sizeof *table * (H1_MAX_FIELDS + 1));
                size_t count = 0;

                if (!table)
                    abort();
                at = size - extra;
                free(collected);
                collected = NULL;
                collected_length = 0;
                memset(&find, 0, sizeof find);
                if (phase == IN_TRAILERS) {
                    r = h1_trailers_parse(block, end, table, H1_MAX_FIELDS, &count);
                    m->trailer_block = block;
                    m->trailers = table;
                    m->trailer_count = count;
                    if (r != H1_OK) {
                        m->result = r;
                        phase = FINISHED;
                        break;
                    }
                    h1_body_trailers_read(&body);
                    phase = IN_BODY;
                    continue;
                }
                m->head = block;
                m->fields = table;
                if (is_request) {
                    r = h1_request_parse(block, end, &m->request, table, H1_MAX_FIELDS);
                    count = m->request.field_count;
                }
                else {
                    r = h1_response_parse(block, end, &m->response, table, H1_MAX_FIELDS);
                    count = m->response.field_count;
                }
                if (r != H1_OK) {
                    m->result = r;
                    phase = FINISHED;
                    break;
                }
                m->field_count = count;
                m->head_ok = true;
                r = is_request
                        ? h1_request_framing(block, &m->request, table, &m->framing)
                        : h1_response_framing(block, &m->response, table, asked, &m->framing);
                if (r != H1_OK) {
                    m->result = r;
                    phase = FINISHED;
                    break;
                }
                h1_body_start(&body, &m->framing);
                phase = IN_BODY;
                continue;
            }

            /* IN_BODY: the rest of the piece, as a block of exactly its size. */
            uint8_t *rest = exact_copy(piece + at, size - at);
            size_t used = 0, offset = 0, count = 0;
            enum h1_body_event event = h1_body_feed(&body, rest, size - at, &used, &offset, &count);

            if (used > size - at || offset > used || count > used - offset)
                abort(); /* the decoder claimed bytes it was not given */
            if (event == H1_BODY_DATA) {
                m->body = joined(m->body, m->body_length, rest + offset, count);
                m->body_length += count;
            }
            free(rest);
            at += used;
            if (event == H1_BODY_ERROR) {
                m->result = h1_body_result(&body);
                phase = FINISHED;
            }
            else if (event == H1_BODY_END) {
                m->result = H1_OK;
                m->proof = h1_body_proof(&body);
                phase = FINISHED;
            }
            else if (event == H1_BODY_TRAILERS) {
                phase = IN_TRAILERS;
            }
            else if (event == H1_BODY_MORE) {
                break;
            }
        }
        if (phase == FINISHED)
            m->consumed = arrived - (size - at);
        free(piece);
    }

    if (phase != FINISHED) {
        /* The connection ended. */
        m->consumed = length;
        if (phase == IN_BODY) {
            /* A body that needs no more bytes ends without any arriving. */
            size_t used, offset, count;
            uint8_t *none = exact_copy(input, 0);
            enum h1_body_event event = h1_body_feed(&body, none, 0, &used, &offset, &count);

            free(none);
            if (event == H1_BODY_END) {
                m->result = H1_OK;
                m->proof = h1_body_proof(&body);
            }
            else {
                m->result = h1_body_end_of_input(&body, &m->proof);
            }
        }
        else {
            m->result = H1_E_CUT;
        }
    }
    free(collected);
}

/* Everything in one piece. */
static size_t piece_all(void *context, size_t left)
{
    (void)context;
    return left;
}

#endif /* CFNETWORK_TEST_READER_H */
