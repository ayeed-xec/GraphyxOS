/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CFNETWORK_HTTP1_DIFF_COMPARE_H
#define CFNETWORK_HTTP1_DIFF_COMPARE_H

/*
 * One input through the HTTP/1 core and through the reference (ADR-1050).
 * The core stops at the first fault it meets and the reference lists all of
 * them, so a refusal agrees when the reference has that fault in its list.
 */

#include "../cfnetwork_http1/reader.h"
#include "reference.h"

#include <stdio.h>

/* The reference's bit for a refusal of the core, or 0. */
static uint32_t fault_bit(enum h1_result r)
{
    switch (r) {
    case H1_E_START_LINE:
        return 1u << REF_START_LINE;
    case H1_E_BARE_CR:
        return 1u << REF_BARE_CR;
    case H1_E_FIELD_LINE:
        return 1u << REF_FIELD_LINE;
    case H1_E_FIELD_BYTE:
        return 1u << REF_FIELD_BYTE;
    case H1_E_HEAD_SIZE:
        return 1u << REF_HEAD_SIZE;
    case H1_E_LINE_SIZE:
        return 1u << REF_LINE_SIZE;
    case H1_E_FIELD_COUNT:
        return 1u << REF_FIELD_COUNT;
    case H1_E_LENGTH:
        return 1u << REF_LENGTH;
    case H1_E_LENGTHS_DIFFER:
        return 1u << REF_LENGTHS_DIFFER;
    case H1_E_LENGTH_AND_CHUNKED:
        return 1u << REF_LENGTH_AND_CHUNKED;
    case H1_E_CODING:
        return 1u << REF_CODING;
    case H1_E_CHUNK_SIZE:
        return 1u << REF_CHUNK_SIZE;
    case H1_E_CHUNK_LINE:
        return 1u << REF_CHUNK_LINE;
    case H1_E_CHUNK_END:
        return 1u << REF_CHUNK_END;
    default:
        return 0;
    }
}

static bool span_is(const uint8_t *block, struct h1_span s, struct ref_bytes r)
{
    return s.length == r.length &&
           (r.length == 0 || memcmp(block + s.offset, r.data, r.length) == 0);
}

static bool fields_are(const uint8_t *block, const struct h1_field *fields, size_t count,
                       const struct ref_pair *pairs, size_t pair_count)
{
    if (count != pair_count)
        return false;
    for (size_t i = 0; i < count; i++) {
        if (!span_is(block, fields[i].name, pairs[i].name) ||
            !span_is(block, fields[i].value, pairs[i].value))
            return false;
    }
    return true;
}

/* NULL when both agree, else what differs. */
static const char *difference(const struct message *m, const struct ref_message *r)
{
    static const enum ref_body kinds[] = {REF_BODY_NONE, REF_BODY_LENGTH, REF_BODY_CHUNKED,
                                          REF_BODY_CLOSE};
    static const enum ref_proof proofs[] = {REF_PROOF_NONE, REF_PROOF_NO_BODY, REF_PROOF_LENGTH,
                                            REF_PROOF_LAST_CHUNK, REF_PROOF_CONNECTION};

    if ((m->result == H1_OK) != (r->faults == 0 && !r->cut))
        return "one accepts, the other does not";
    if ((m->result == H1_E_CUT) != (r->faults == 0 && r->cut))
        return "one calls it cut, the other does not";
    if (m->result != H1_OK && m->result != H1_E_CUT && !(r->faults & fault_bit(m->result)))
        return "refused for a reason that the reference does not have";
    if (m->head_ok != r->head_ok)
        return "the head";
    if (!m->head_ok)
        return NULL;
    if (!fields_are(m->head, m->fields, m->field_count, r->fields, r->field_count))
        return "the fields";
    if (m->is_request) {
        if (m->request.minor != r->minor || !span_is(m->head, m->request.method, r->method) ||
            !span_is(m->head, m->request.target, r->target))
            return "the request line";
    }
    else if (m->response.minor != r->minor || m->response.status != r->status ||
             !span_is(m->head, m->response.reason, r->reason)) {
        return "the status line";
    }
    if (m->result != H1_OK)
        return NULL;
    if (kinds[m->framing.kind] != r->body_kind || m->framing.interim != r->interim ||
        m->framing.switching != r->switching || m->framing.keep_alive != r->keep_alive ||
        (m->framing.kind == H1_BODY_LENGTH && m->framing.length != r->length))
        return "the framing";
    if (m->body_length != r->body.length ||
        (m->body_length && memcmp(m->body, r->body.data, m->body_length) != 0))
        return "the body";
    if (!fields_are(m->trailer_block, m->trailers, m->trailer_count, r->trailers, r->trailer_count))
        return "the trailers";
    if (proofs[m->proof] != r->proof)
        return "the proof of the end";
    if (m->consumed != r->consumed)
        return "where the message ends";
    return NULL;
}

/* Pieces of changing size from a small generator; larger ones for a long input. */
struct mixed {
    uint32_t state;
    size_t length;
};

static size_t piece_mixed(void *context, size_t left)
{
    struct mixed *mixed = context;
    size_t most;

    (void)left;
    mixed->state = mixed->state * 1664525u + 1013904223u;
    most = ((mixed->state >> 16 & 3) == 0 ? 200 : 9) + mixed->length / 32;
    return 1 + (mixed->state >> 20) % most;
}

/* kind: 0 a response, 1 one to HEAD, 2 one to CONNECT, 3 a request. Prints and returns false on a
 * difference. */
static bool compare(const uint8_t *input, size_t length, unsigned kind, uint32_t seed)
{
    static const enum h1_asked asked[] = {H1_ASKED_OTHER, H1_ASKED_HEAD, H1_ASKED_CONNECT,
                                          H1_ASKED_OTHER};
    static const enum ref_asked ref_asked[] = {REF_ASKED_OTHER, REF_ASKED_HEAD, REF_ASKED_CONNECT};
    struct ref_message r;
    struct message whole, pieces;
    struct mixed mixed = {seed, length};
    const char *what;

    memset(&r, 0, sizeof r);
    if (kind == 3)
        ref_parse_request(input, length, &r);
    else
        ref_parse_response(input, length, ref_asked[kind], &r);
    message_read(input, length, kind == 3, asked[kind], piece_all, NULL, &whole);
    message_read(input, length, kind == 3, asked[kind], piece_mixed, &mixed, &pieces);
    what = difference(&whole, &r);
    if (!what && (what = difference(&pieces, &r)) != NULL)
        printf("in pieces: ");
    if (what)
        printf("difference: %s (kind %u, result %d, reference 0x%x%s)\n", what, kind,
               (int)whole.result, (unsigned)r.faults, r.cut ? " cut" : "");
    message_free(&whole);
    message_free(&pieces);
    ref_free(&r);
    return what == NULL;
}

#endif /* CFNETWORK_HTTP1_DIFF_COMPARE_H */
