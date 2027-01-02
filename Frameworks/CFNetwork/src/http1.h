/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CFNETWORK_HTTP1_H
#define CFNETWORK_HTTP1_H

/*
 * HTTP/1.1 messages as bytes: RFC 9112, with the choices of ADR-532.
 *
 * Nothing here allocates, calls the C library or reads past the length it was
 * given. State is in structures of fixed size, so a caller may stop at any
 * byte and go on later. The same file runs under a fuzzer (ADR-539).
 *
 * A head (start line and fields) is read in two steps. The caller collects
 * bytes in one buffer and asks h1_head_find after every read; that call goes
 * on where it stopped and enforces the limits. When it reports the length of
 * the head, one of the parse calls turns the buffer into spans. A body is
 * then decoded as a stream by h1_body_feed, which copies nothing.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The limits of ADR-532 (row D8) and of the threat table in the design. */
#define H1_MAX_HEAD ((size_t)1 << 20)       /* start line, fields and the empty line */
#define H1_MAX_LINE ((size_t)64 << 10)      /* one line without its end */
#define H1_MAX_FIELDS 2000u                 /* field lines; a folded line counts once */
#define H1_MAX_CHUNK_LINE ((size_t)4 << 10) /* a chunk size with its extensions */
#define H1_MAX_LENGTH INT64_MAX             /* a body or a chunk */

/*
 * Every refusal has one value here, is raised in one place in http1.c and has
 * one test. The comment names the row of ADR-532 and the public error.
 */
enum h1_result {
    H1_OK = 0,
    H1_MORE,                 /* the input ended before the element did */
    H1_E_START_LINE,         /* D2: not an HTTP/1.x status or request line, -1017 */
    H1_E_BARE_CR,            /* D4: CR without LF in a head, -1017 */
    H1_E_FIELD_LINE,         /* D13: no colon, space before it, bad name, -1017 */
    H1_E_FIELD_BYTE,         /* D13: NUL or a control byte in a value, -1017 */
    H1_E_HEAD_SIZE,          /* D8: head over 1 MiB, -1103 */
    H1_E_LINE_SIZE,          /* D8: line over 64 KiB, -1103 */
    H1_E_FIELD_COUNT,        /* D8: more fields than 2,000 or than the table, -1103 */
    H1_E_LENGTH,             /* D5: Content-Length is not a number that fits, -1017 */
    H1_E_LENGTHS_DIFFER,     /* two different lengths, -1017 */
    H1_E_LENGTH_AND_CHUNKED, /* both framings at once, -1005 as the classic loader */
    H1_E_CODING,             /* D15: a transfer coding other than one chunked, -1017 */
    H1_E_CHUNK_SIZE,         /* a chunk size that is no hex number that fits, -1017 */
    H1_E_CHUNK_LINE,         /* a chunk line over 4 KiB or with a bad end, -1017 */
    H1_E_CHUNK_END,          /* chunk data not followed by CR LF, -1017 */
    H1_E_CUT,                /* D3, rule e: the input ended inside a message, -1005 */
    H1_E_REQUEST             /* D1: a byte that may not be sent, -1000 */
};

/* The NSURLErrorDomain code of a refusal; 0 for H1_OK and H1_MORE. */
int h1_url_error(enum h1_result result);

struct h1_span {
    uint32_t offset; /* from the start of the head buffer */
    uint32_t length;
};

struct h1_field {
    struct h1_span name;
    struct h1_span value; /* without white space around it; folds joined by one space */
};

enum h1_head_kind { H1_HEAD_RESPONSE, H1_HEAD_REQUEST, H1_HEAD_TRAILERS };

/* Where h1_head_find stopped. Zero it before the first call for a head. */
struct h1_head_state {
    size_t position;   /* bytes looked at */
    size_t line_start; /* offset of the line that is being read */
    uint32_t lines;    /* field lines seen */
    uint8_t started;   /* the start line has begun */
    uint8_t checked;   /* bytes of the start line compared with "HTTP/1." */
};

/*
 * Looks for the end of a head in buffer[0, length). The caller passes the
 * same buffer with more bytes each time. H1_OK sets *head_length, which
 * includes the empty line. Empty lines before a start line are skipped and
 * are part of the head. For H1_HEAD_TRAILERS there is no start line.
 */
enum h1_result h1_head_find(struct h1_head_state *state, enum h1_head_kind kind,
                            const uint8_t *buffer, size_t length, size_t *head_length);

struct h1_response {
    uint8_t minor;         /* 0 or 1 */
    uint16_t status;       /* 100 to 999 */
    struct h1_span reason; /* may be empty */
    size_t field_count;
};

struct h1_request {
    struct h1_span method;
    struct h1_span target;
    uint8_t minor;
    size_t field_count;
};

/*
 * Parse a complete head. The buffer is changed: a folded value is joined in
 * place. Spans point into the buffer. More than `capacity` fields is
 * H1_E_FIELD_COUNT. `length` is what h1_head_find reported.
 */
enum h1_result h1_response_parse(uint8_t *buffer, size_t length, struct h1_response *response,
                                 struct h1_field *fields, size_t capacity);
enum h1_result h1_request_parse(uint8_t *buffer, size_t length, struct h1_request *request,
                                struct h1_field *fields, size_t capacity);
enum h1_result h1_trailers_parse(uint8_t *buffer, size_t length, struct h1_field *fields,
                                 size_t capacity, size_t *field_count);

/* True when the field's name is `name`, which is in lower case, without regard to case. */
bool h1_field_is(const uint8_t *buffer, const struct h1_field *field, const char *name);

enum h1_body_kind {
    H1_BODY_NONE,    /* the message ends with its head */
    H1_BODY_LENGTH,  /* Content-Length bytes */
    H1_BODY_CHUNKED, /* chunks, then trailers */
    H1_BODY_CLOSE    /* until the connection ends */
};

/* What the request was, as far as it decides the framing of its response. */
enum h1_asked { H1_ASKED_OTHER, H1_ASKED_HEAD, H1_ASKED_CONNECT };

struct h1_framing {
    enum h1_body_kind kind;
    uint64_t length; /* for H1_BODY_LENGTH */
    bool interim;    /* 1xx other than 101: another head follows */
    bool switching;  /* 101, or 2xx to CONNECT: the bytes after the head are not HTTP */
    bool keep_alive; /* the connection may serve another request after this message */
};

/* RFC 9112 6.3 with ADR-532. */
enum h1_result h1_response_framing(const uint8_t *buffer, const struct h1_response *response,
                                   const struct h1_field *fields, enum h1_asked asked,
                                   struct h1_framing *framing);
enum h1_result h1_request_framing(const uint8_t *buffer, const struct h1_request *request,
                                  const struct h1_field *fields, struct h1_framing *framing);

/* Rule e of the design: what proves that a body is complete. */
enum h1_proof {
    H1_PROOF_NONE,       /* not complete */
    H1_PROOF_NO_BODY,    /* the message has none */
    H1_PROOF_LENGTH,     /* the length was reached */
    H1_PROOF_LAST_CHUNK, /* the last chunk and the end of the trailers were read */
    H1_PROOF_CONNECTION  /* the connection ended; over TLS only with close_notify */
};

enum h1_body_event {
    H1_BODY_MORE,     /* all input was used; feed more */
    H1_BODY_DATA,     /* input[*offset, *offset + *count) is body */
    H1_BODY_TRAILERS, /* the last chunk was read; a trailer block follows */
    H1_BODY_END,      /* the body is complete; input after *used is not part of it */
    H1_BODY_ERROR     /* see h1_body_result */
};

struct h1_body {
    uint64_t remaining; /* of the length or of the chunk */
    uint32_t line;      /* bytes of the chunk line so far */
    uint8_t kind;
    uint8_t state;
    uint8_t digits;
    uint8_t result; /* enum h1_result once state is an error */
};

void h1_body_start(struct h1_body *body, const struct h1_framing *framing);

/*
 * Decode some input. *used is how much of the input this call took; call
 * again with the rest. After H1_BODY_TRAILERS the caller reads one trailer
 * block with h1_head_find and H1_HEAD_TRAILERS and then calls
 * h1_body_trailers_read.
 */
enum h1_body_event h1_body_feed(struct h1_body *body, const uint8_t *input, size_t length,
                                size_t *used, size_t *offset, size_t *count);
void h1_body_trailers_read(struct h1_body *body);
enum h1_result h1_body_result(const struct h1_body *body);

/* The connection ended. H1_OK with the proof, or H1_E_CUT. */
enum h1_result h1_body_end_of_input(const struct h1_body *body, enum h1_proof *proof);
/* The proof once H1_BODY_END was returned; H1_PROOF_NONE before. */
enum h1_proof h1_body_proof(const struct h1_body *body);

/*
 * Requests. Row D1: nothing is written when a method, target, name or value
 * holds a byte that could end a line or a message.
 */
bool h1_token_valid(const uint8_t *bytes, size_t length);  /* a method or a field name */
bool h1_target_valid(const uint8_t *bytes, size_t length); /* no control byte, no space */
bool h1_value_valid(const uint8_t *bytes, size_t length);  /* no CR, LF or NUL */

struct h1_writer {
    uint8_t *buffer;
    size_t capacity;
    size_t length;
    enum h1_result result; /* the first refusal; later calls write nothing */
};

void h1_writer_start(struct h1_writer *writer, uint8_t *buffer, size_t capacity);
void h1_write_request_line(struct h1_writer *writer, const uint8_t *method, size_t method_length,
                           const uint8_t *target, size_t target_length);
void h1_write_status_line(struct h1_writer *writer, unsigned status, const uint8_t *reason,
                          size_t reason_length);
void h1_write_field(struct h1_writer *writer, const uint8_t *name, size_t name_length,
                    const uint8_t *value, size_t value_length);
/* Writes the empty line. H1_OK means buffer[0, length) is a complete head. */
enum h1_result h1_write_end(struct h1_writer *writer);

/* The line before a chunk of `size` bytes, size > 0. Returns its length, at most 18. */
size_t h1_chunk_line(uint8_t line[18], uint64_t size);

#endif /* CFNETWORK_HTTP1_H */
