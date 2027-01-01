/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Slow and simple HTTP/1.1 message parser, used as the reference of a differential test. */

#ifndef CFNETWORK_HTTP1_DIFF_REFERENCE_H
#define CFNETWORK_HTTP1_DIFF_REFERENCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum ref_fault { /* bit numbers; faults is a mask of (1u << value) */
                 REF_START_LINE = 0,
                 REF_BARE_CR,
                 REF_FIELD_LINE,
                 REF_FIELD_BYTE,
                 REF_HEAD_SIZE,
                 REF_LINE_SIZE,
                 REF_FIELD_COUNT,
                 REF_LENGTH,
                 REF_LENGTHS_DIFFER,
                 REF_LENGTH_AND_CHUNKED,
                 REF_CODING,
                 REF_CHUNK_SIZE,
                 REF_CHUNK_LINE,
                 REF_CHUNK_END
};

enum ref_asked { REF_ASKED_OTHER, REF_ASKED_HEAD, REF_ASKED_CONNECT };
enum ref_body { REF_BODY_NONE, REF_BODY_LENGTH, REF_BODY_CHUNKED, REF_BODY_CLOSE };
enum ref_proof {
    REF_PROOF_NONE,
    REF_PROOF_NO_BODY,
    REF_PROOF_LENGTH,
    REF_PROOF_LAST_CHUNK,
    REF_PROOF_CONNECTION
};

struct ref_bytes {
    uint8_t *data;
    size_t length;
};

struct ref_pair {
    struct ref_bytes name, value;
};

struct ref_message {
    uint32_t faults; /* every fault found; 0 if none */
    bool cut;        /* no fault, but the input ended before the message was complete */
    /* valid when the head was complete and had no fault: */
    bool head_ok;
    int minor, status;               /* response (minor is also set for a request) */
    struct ref_bytes reason;         /* response */
    struct ref_bytes method, target; /* request */
    struct ref_pair *fields;
    size_t field_count;
    enum ref_body body_kind;
    uint64_t length;
    bool interim, switching, keep_alive;
    /* valid when faults == 0 and !cut: */
    struct ref_bytes body; /* decoded body bytes */
    struct ref_pair *trailers;
    size_t trailer_count;
    enum ref_proof proof;
    size_t consumed; /* input bytes that belong to the message; the rest is left over */
};

/* The input is everything the peer sent until the connection ended. */
void ref_parse_response(const uint8_t *input, size_t length, enum ref_asked asked,
                        struct ref_message *out);
void ref_parse_request(const uint8_t *input, size_t length, struct ref_message *out);
void ref_free(struct ref_message *message);

#endif
