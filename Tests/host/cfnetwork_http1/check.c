/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The HTTP/1 core against values written by hand from RFC 9112, RFC 9110 and
 * ADR-532. The inputs named after a case are the bytes the server of probe
 * R83 sent (Tests/probes/cfnetwork/loading/main.m). No expected value here
 * comes from running the code under test.
 *
 * Every case is read whole, cut once at every byte, and in pieces of 1, 2, 3
 * and 7 bytes; all readings must agree.
 */

#include "reader.h"

#include <stdio.h>

static unsigned passed, failed;

static void check(bool ok, const char *name, const char *what)
{
    if (ok) {
        passed++;
        return;
    }
    failed++;
    printf("FAIL %s: %s\n", name, what);
}

/* Pieces of a fixed size, and two pieces cut at one place. */
static size_t piece_fixed(void *context, size_t left)
{
    (void)left;
    return *(size_t *)context;
}

struct cut_once {
    size_t at;
    bool done;
};

static size_t piece_cut_once(void *context, size_t left)
{
    struct cut_once *cut = context;

    if (cut->done || cut->at == 0 || cut->at >= left)
        return left;
    cut->done = true;
    return cut->at;
}

/* True when two readings of the same input say the same. */
static bool message_same(const struct message *a, const struct message *b)
{
    if (a->result != b->result || a->head_ok != b->head_ok)
        return false;
    if (a->result != H1_OK && !a->head_ok)
        return true;
    if (a->field_count != b->field_count || a->response.status != b->response.status ||
        a->response.minor != b->response.minor || a->request.minor != b->request.minor)
        return false;
    for (size_t i = 0; i < a->field_count; i++) {
        const struct h1_field *x = &a->fields[i], *y = &b->fields[i];

        if (x->name.length != y->name.length || x->value.length != y->value.length ||
            memcmp(a->head + x->name.offset, b->head + y->name.offset, x->name.length) != 0 ||
            memcmp(a->head + x->value.offset, b->head + y->value.offset, x->value.length) != 0)
            return false;
    }
    if (a->result != H1_OK)
        return true;
    if (a->framing.kind != b->framing.kind || a->framing.length != b->framing.length ||
        a->framing.keep_alive != b->framing.keep_alive || a->proof != b->proof ||
        a->consumed != b->consumed || a->body_length != b->body_length ||
        a->trailer_count != b->trailer_count)
        return false;
    return a->body_length == 0 || memcmp(a->body, b->body, a->body_length) == 0;
}

static const char *result_name(enum h1_result r)
{
    switch (r) {
    case H1_OK:
        return "OK";
    case H1_MORE:
        return "MORE";
    case H1_E_START_LINE:
        return "E_START_LINE";
    case H1_E_BARE_CR:
        return "E_BARE_CR";
    case H1_E_FIELD_LINE:
        return "E_FIELD_LINE";
    case H1_E_FIELD_BYTE:
        return "E_FIELD_BYTE";
    case H1_E_HEAD_SIZE:
        return "E_HEAD_SIZE";
    case H1_E_LINE_SIZE:
        return "E_LINE_SIZE";
    case H1_E_FIELD_COUNT:
        return "E_FIELD_COUNT";
    case H1_E_LENGTH:
        return "E_LENGTH";
    case H1_E_LENGTHS_DIFFER:
        return "E_LENGTHS_DIFFER";
    case H1_E_LENGTH_AND_CHUNKED:
        return "E_LENGTH_AND_CHUNKED";
    case H1_E_CODING:
        return "E_CODING";
    case H1_E_CHUNK_SIZE:
        return "E_CHUNK_SIZE";
    case H1_E_CHUNK_LINE:
        return "E_CHUNK_LINE";
    case H1_E_CHUNK_END:
        return "E_CHUNK_END";
    case H1_E_CUT:
        return "E_CUT";
    case H1_E_REQUEST:
        return "E_REQUEST";
    }
    return "?";
}

struct text {
    char bytes[8192];
    size_t length;
};

static void put_raw(struct text *t, const char *s)
{
    size_t n = strlen(s);

    if (n > sizeof t->bytes - 1 - t->length)
        n = sizeof t->bytes - 1 - t->length;
    memcpy(t->bytes + t->length, s, n);
    t->length += n;
    t->bytes[t->length] = '\0';
}

/* Bytes as text: a byte that does not print, and a backslash, as \xNN. */
static void put_bytes(struct text *t, const uint8_t *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        char one[8];

        if (bytes[i] >= 0x20 && bytes[i] < 0x7f && bytes[i] != '\\')
            snprintf(one, sizeof one, "%c", bytes[i]);
        else
            snprintf(one, sizeof one, "\\x%02x", (unsigned)bytes[i]);
        put_raw(t, one);
    }
}

static void put_fields(struct text *t, const uint8_t *block, const struct h1_field *fields,
                       size_t count)
{
    put_raw(t, "{");
    for (size_t i = 0; i < count; i++) {
        if (i)
            put_raw(t, "|");
        put_bytes(t, block + fields[i].name.offset, fields[i].name.length);
        put_raw(t, ": ");
        put_bytes(t, block + fields[i].value.offset, fields[i].value.length);
    }
    put_raw(t, "}");
}

/*
 * One line that says everything a reading found:
 *   OK 200 1.1 [reason] {Name: value|...} KIND keep=1 body[...] trailers{...} proof=P left=N
 * for a request `GET /target 1.1` stands in place of the status and reason;
 * a refusal is its name alone.
 */
static void describe(const struct message *m, size_t input_length, struct text *t)
{
    static const char *const kinds[] = {"NONE", "LENGTH", "CHUNKED", "CLOSE"};
    static const char *const proofs[] = {"NONE", "NO_BODY", "LENGTH", "LAST_CHUNK", "CONNECTION"};
    char number[64];

    t->length = 0;
    t->bytes[0] = '\0';
    put_raw(t, result_name(m->result));
    if (m->result != H1_OK)
        return;
    put_raw(t, " ");
    if (m->is_request) {
        put_bytes(t, m->head + m->request.method.offset, m->request.method.length);
        put_raw(t, " ");
        put_bytes(t, m->head + m->request.target.offset, m->request.target.length);
        snprintf(number, sizeof number, " 1.%u ", (unsigned)m->request.minor);
        put_raw(t, number);
    }
    else {
        snprintf(number, sizeof number, "%u 1.%u [", (unsigned)m->response.status,
                 (unsigned)m->response.minor);
        put_raw(t, number);
        put_bytes(t, m->head + m->response.reason.offset, m->response.reason.length);
        put_raw(t, "] ");
    }
    put_fields(t, m->head, m->fields, m->field_count);
    put_raw(t, " ");
    put_raw(t, kinds[m->framing.kind]);
    if (m->framing.kind == H1_BODY_LENGTH) {
        snprintf(number, sizeof number, "=%llu", (unsigned long long)m->framing.length);
        put_raw(t, number);
    }
    if (m->framing.interim)
        put_raw(t, " interim");
    if (m->framing.switching)
        put_raw(t, " switching");
    put_raw(t, m->framing.keep_alive ? " keep=1" : " keep=0");
    put_raw(t, " body[");
    put_bytes(t, m->body, m->body_length);
    put_raw(t, "] trailers");
    put_fields(t, m->trailer_block, m->trailers, m->trailer_count);
    snprintf(number, sizeof number, " proof=%s left=%zu", proofs[m->proof],
             input_length - m->consumed);
    put_raw(t, number);
}

/* Read the input in every way and hold all readings against the first. */
static void every_way(const char *name, const uint8_t *input, size_t length, bool is_request,
                      enum h1_asked asked, const char *expected)
{
    static const size_t sizes[] = {1, 2, 3, 7};
    struct message whole, other;
    struct text got;
    bool same = true;

    message_read(input, length, is_request, asked, piece_all, NULL, &whole);
    describe(&whole, length, &got);
    if (strcmp(got.bytes, expected) != 0) {
        failed++;
        printf("FAIL %s:\n  expected %s\n  got      %s\n", name, expected, got.bytes);
    }
    else {
        passed++;
    }
    for (size_t at = 1; at < length; at++) {
        struct cut_once cut = {at, false};

        message_read(input, length, is_request, asked, piece_cut_once, &cut, &other);
        if (!message_same(&whole, &other)) {
            printf("FAIL %s: cut at %zu reads as %s\n", name, at, result_name(other.result));
            same = false;
        }
        message_free(&other);
    }
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        size_t size = sizes[i];

        message_read(input, length, is_request, asked, piece_fixed, &size, &other);
        if (!message_same(&whole, &other)) {
            printf("FAIL %s: pieces of %zu read as %s\n", name, size, result_name(other.result));
            same = false;
        }
        message_free(&other);
    }
    check(same, name, "the readings differ with the cut");
    message_free(&whole);
}

#define RESPONSE(name, input, expected)                                                            \
    every_way(name, (const uint8_t *)(input), sizeof(input) - 1, false, H1_ASKED_OTHER, expected)
#define RESPONSE_TO(name, asked, input, expected)                                                  \
    every_way(name, (const uint8_t *)(input), sizeof(input) - 1, false, asked, expected)
#define REQUEST(name, input, expected)                                                             \
    every_way(name, (const uint8_t *)(input), sizeof(input) - 1, true, H1_ASKED_OTHER, expected)

#define CHUNKED "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
#define CHUNKED_HEAD "OK 200 1.1 [OK] {Transfer-Encoding: chunked} CHUNKED keep=1 "

/* The responses of probe R83 `framing`, and what ADR-532 makes of each. */
static void measured_cases(void)
{
    RESPONSE("length-too-long", "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc", "E_CUT");
    RESPONSE("length-too-short", "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nabcdef",
             "OK 200 1.1 [OK] {Content-Length: 2} LENGTH=2 keep=1 body[ab] trailers{} "
             "proof=LENGTH left=4");
    RESPONSE("length-none", "HTTP/1.1 200 OK\r\n\r\nabc",
             "OK 200 1.1 [OK] {} CLOSE keep=0 body[abc] trailers{} proof=CONNECTION left=0");
    RESPONSE("length-negative", "HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nabc", "E_LENGTH");
    RESPONSE("length-text", "HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\nabc", "E_LENGTH");
    RESPONSE("length-overflow",
             "HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\nabc", "E_LENGTH");
    RESPONSE("length-twice-same",
             "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc",
             "OK 200 1.1 [OK] {Content-Length: 3|Content-Length: 3} LENGTH=3 keep=1 body[abc] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("length-twice-other",
             "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 2\r\n\r\nabc",
             "E_LENGTHS_DIFFER");
    RESPONSE("length-list", "HTTP/1.1 200 OK\r\nContent-Length: 3, 3\r\n\r\nabc",
             "OK 200 1.1 [OK] {Content-Length: 3, 3} LENGTH=3 keep=1 body[abc] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("length-and-chunked",
             "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n"
             "3\r\nabc\r\n0\r\n\r\n",
             "E_LENGTH_AND_CHUNKED");
    RESPONSE("chunked", CHUNKED "3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abcde] trailers{} proof=LAST_CHUNK left=0");
    /* Row D16: skipped, as the modern loader does; the classic one refuses. */
    RESPONSE("chunk-extension", CHUNKED "3;x=y\r\nabc\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-upper-hex", CHUNKED "A\r\nabcdefghij\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abcdefghij] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-leading-zero", CHUNKED "0003\r\nabc\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-0x", CHUNKED "0x3\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-bad-size", CHUNKED "zz\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-negative", CHUNKED "-3\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-huge", CHUNKED "ffffffffffffffffff\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-missing-crlf", CHUNKED "3\r\nabcd\r\n0\r\n\r\n", "E_CHUNK_END");
    RESPONSE("chunk-bare-lf", CHUNKED "3\nabc\n0\n\n", "E_CHUNK_LINE");
    /* Row D3: the classic loader gives 200 here. */
    RESPONSE("chunk-no-end", CHUNKED "3\r\nabc\r\n", "E_CUT");
    RESPONSE("chunk-cut", CHUNKED "9\r\nabc", "E_CUT");
    RESPONSE("chunk-end-cut", CHUNKED "3\r\nabc\r\n0\r\n", "E_CUT");
    RESPONSE("chunk-trailers", CHUNKED "3\r\nabc\r\n0\r\nX-Trailer: t\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{X-Trailer: t} proof=LAST_CHUNK left=0");
    RESPONSE("chunked-upper",
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n",
             "OK 200 1.1 [OK] {Transfer-Encoding: Chunked} CHUNKED keep=1 body[abc] trailers{} "
             "proof=LAST_CHUNK left=0");
    /* Row D15. */
    RESPONSE("chunked-identity", "HTTP/1.1 200 OK\r\nTransfer-Encoding: identity\r\n\r\nabc",
             "E_CODING");
    RESPONSE("chunked-gzip-list",
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n",
             "E_CODING");
    RESPONSE("chunked-on-1.0",
             "HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n",
             "E_CODING");
    RESPONSE("cut-status", "HTTP/1.1 2", "E_CUT");
    RESPONSE("cut-head", "HTTP/1.1 200 OK\r\nX: 1\r\n", "E_CUT");
    /* Row D2: the classic loader makes a 200 with the input as its body. */
    RESPONSE("garbage", "garbage\r\n\r\n", "E_START_LINE");
    RESPONSE("status-text", "HTTP/1.1 abc OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-long", "HTTP/1.1 2000 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-000", "HTTP/1.1 000 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-999", "HTTP/1.1 999 OK\r\nContent-Length: 1\r\n\r\na",
             "OK 999 1.1 [OK] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("status-no-reason", "HTTP/1.1 200\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("status-icy", "ICY 200 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-2.0", "HTTP/2.0 200 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-9.9", "HTTP/9.9 200 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-lower", "http/1.1 200 OK\r\nContent-Length: 1\r\n\r\na", "E_START_LINE");
    RESPONSE("status-extra-space", "HTTP/1.1  200  OK\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("leading-crlf", "\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("bare-lf", "HTTP/1.1 200 OK\nContent-Length: 1\n\na",
             "OK 200 1.1 [OK] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("header-fold", "HTTP/1.1 200 OK\r\nX-A: 1\r\n 2\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {X-A: 1 2|Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");
    /* Row D13. */
    RESPONSE("header-no-colon", "HTTP/1.1 200 OK\r\nbroken\r\nContent-Length: 1\r\n\r\na",
             "E_FIELD_LINE");
    RESPONSE("header-space-colon", "HTTP/1.1 200 OK\r\nContent-Length : 1\r\n\r\na",
             "E_FIELD_LINE");
    RESPONSE("header-nul", "HTTP/1.1 200 OK\r\nX-A: 1\0002\r\nContent-Length: 1\r\n\r\na",
             "E_FIELD_BYTE");
    /* Row D4. */
    RESPONSE("header-bare-cr", "HTTP/1.1 200 OK\r\nX-A: 1\rX-B: 2\r\nContent-Length: 1\r\n\r\na",
             "E_BARE_CR");
    RESPONSE("header-latin", "HTTP/1.1 200 OK\r\nX-A: caf\xe9\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {X-A: caf\\xe9|Content-Length: 1} LENGTH=1 keep=1 body[a] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("header-utf8", "HTTP/1.1 200 OK\r\nX-A: caf\xc3\xa9\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {X-A: caf\\xc3\\xa9|Content-Length: 1} LENGTH=1 keep=1 body[a] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("header-duplicate",
             "HTTP/1.1 200 OK\r\nX-A: 1\r\nx-a: 2\r\nContent-Length: 1\r\n\r\na",
             "OK 200 1.1 [OK] {X-A: 1|x-a: 2|Content-Length: 1} LENGTH=1 keep=1 body[a] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("no-content-body", "HTTP/1.1 204 No\r\nContent-Length: 3\r\n\r\nabc",
             "OK 204 1.1 [No] {Content-Length: 3} NONE keep=1 body[] trailers{} "
             "proof=NO_BODY left=3");
    RESPONSE("not-modified-body", "HTTP/1.1 304 No\r\nContent-Length: 3\r\n\r\nabc",
             "OK 304 1.1 [No] {Content-Length: 3} NONE keep=1 body[] trailers{} "
             "proof=NO_BODY left=3");
    RESPONSE("continue-first",
             "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na",
             "OK 100 1.1 [Continue] {} NONE interim keep=1 body[] trailers{} proof=NO_BODY "
             "left=39");
    RESPONSE("early-hints",
             "HTTP/1.1 103 Early\r\nLink: </x>\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n"
             "\r\na",
             "OK 103 1.1 [Early] {Link: </x>} NONE interim keep=1 body[] trailers{} "
             "proof=NO_BODY left=39");
    RESPONSE("only-continue", "HTTP/1.1 100 Continue\r\n\r\n",
             "OK 100 1.1 [Continue] {} NONE interim keep=1 body[] trailers{} proof=NO_BODY "
             "left=0");
    RESPONSE("switching", "HTTP/1.1 101 Switch\r\nUpgrade: x\r\nConnection: Upgrade\r\n\r\nabc",
             "OK 101 1.1 [Switch] {Upgrade: x|Connection: Upgrade} NONE switching keep=0 body[] "
             "trailers{} proof=NO_BODY left=3");
    RESPONSE_TO("head-with-body", H1_ASKED_HEAD, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n",
                "OK 200 1.1 [OK] {Content-Length: 3} NONE keep=1 body[] trailers{} "
                "proof=NO_BODY left=0");
    RESPONSE("extra-then-next", "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nokHTTP/1.1 200 OK\r\n",
             "OK 200 1.1 [OK] {Content-Length: 2} LENGTH=2 keep=1 body[ok] trailers{} "
             "proof=LENGTH left=17");
}

/* Cases from the grammar that the probe did not ask. */
static void grammar_cases(void)
{
    char garbage[301];

    memset(garbage, 'g', 300);
    garbage[300] = '\0';
    every_way("garbage-long", (const uint8_t *)garbage, 300, false, H1_ASKED_OTHER, "E_START_LINE");

    RESPONSE("status-1.0", "HTTP/1.0 200 OK\r\n\r\nabc",
             "OK 200 1.0 [OK] {} CLOSE keep=0 body[abc] trailers{} proof=CONNECTION left=0");
    RESPONSE("status-1.7", "HTTP/1.7 200 OK\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("status-099", "HTTP/1.1 099 No\r\n\r\n", "E_START_LINE");
    RESPONSE("status-100", "HTTP/1.1 100\r\n\r\n",
             "OK 100 1.1 [] {} NONE interim keep=1 body[] trailers{} proof=NO_BODY left=0");
    RESPONSE("status-two-digits", "HTTP/1.1 20 OK\r\n\r\n", "E_START_LINE");
    RESPONSE("status-glued", "HTTP/1.1 200OK\r\n\r\n", "E_START_LINE");
    RESPONSE("status-no-space", "HTTP/1.1200 OK\r\n\r\n", "E_START_LINE");
    RESPONSE("status-tab", "HTTP/1.1\t200 OK\r\n\r\n", "E_START_LINE");
    RESPONSE("status-no-minor", "HTTP/1. 200 OK\r\n\r\n", "E_START_LINE");
    RESPONSE("status-short", "HTTP\r\n\r\n", "E_START_LINE");
    RESPONSE("status-blank-line", " \r\nHTTP/1.1 200 OK\r\n\r\n", "E_START_LINE");
    RESPONSE("reason-spaces", "HTTP/1.1 200 Not  Quite \t\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [Not  Quite] {Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("reason-tab-first", "HTTP/1.1 200 \tx\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [\\x09x] {Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("reason-control", "HTTP/1.1 200 a\x01z\r\n\r\n", "E_START_LINE");
    RESPONSE("reason-latin", "HTTP/1.1 200 \xe9\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [\\xe9] {Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("status-bare-cr", "HTTP/1.1 200 O\rK\r\n\r\n", "E_BARE_CR");
    RESPONSE("end-bare-cr", "HTTP/1.1 200 OK\r\n\rX", "E_BARE_CR");
    RESPONSE("mixed-line-ends", "HTTP/1.1 200 OK\nContent-Length: 1\r\n\na",
             "OK 200 1.1 [OK] {Content-Length: 1} LENGTH=1 keep=1 body[a] trailers{} "
             "proof=LENGTH left=0");

    RESPONSE("value-blanks", "HTTP/1.1 200 OK\r\nX:\t a  b \t\r\nY:\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {X: a  b|Y: |Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("name-empty", "HTTP/1.1 200 OK\r\n: 1\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("name-tab-colon", "HTTP/1.1 200 OK\r\nX\t: 1\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("name-slash", "HTTP/1.1 200 OK\r\nX/Y: 1\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("name-all-token-bytes",
             "HTTP/1.1 200 OK\r\n!#$%&'*+-.^_`|~09azAZ: 1\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {!#$%&'*+-.^_`|~09azAZ: 1|Content-Length: 0} LENGTH=0 keep=1 "
             "body[] trailers{} proof=LENGTH left=0");
    RESPONSE("value-delete", "HTTP/1.1 200 OK\r\nX: a\x7f\r\n\r\n", "E_FIELD_BYTE");
    RESPONSE("fold-first", "HTTP/1.1 200 OK\r\n X: 1\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("fold-tab-twice",
             "HTTP/1.1 200 OK\r\nX: a\r\n\tb \r\n  c\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {X: a b c|Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("fold-onto-empty", "HTTP/1.1 200 OK\r\nX:\r\n b\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {X: b|Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("fold-of-blanks", "HTTP/1.1 200 OK\r\nX: a\r\n \t \r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {X: a|Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("fold-bad-byte", "HTTP/1.1 200 OK\r\nX: a\r\n b\x01\r\n\r\n", "E_FIELD_BYTE");
    RESPONSE("fold-of-length", "HTTP/1.1 200 OK\r\nContent-Length:\r\n 2\r\n\r\nabc",
             "OK 200 1.1 [OK] {Content-Length: 2} LENGTH=2 keep=1 body[ab] trailers{} "
             "proof=LENGTH left=1");

    RESPONSE("length-zero", "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\nabc",
             "OK 200 1.1 [OK] {Content-Length: 0} LENGTH=0 keep=1 body[] trailers{} "
             "proof=LENGTH left=3");
    RESPONSE("length-leading-zeros",
             "HTTP/1.1 200 OK\r\nContent-Length: 0000000000000000000002"
             "\r\n\r\nab",
             "OK 200 1.1 [OK] {Content-Length: 0000000000000000000002} LENGTH=2 keep=1 body[ab] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("length-largest", "HTTP/1.1 200 OK\r\nContent-Length: 9223372036854775807\r\n\r\na",
             "E_CUT");
    RESPONSE("length-2^63", "HTTP/1.1 200 OK\r\nContent-Length: 9223372036854775808\r\n\r\na",
             "E_LENGTH");
    RESPONSE("length-2^64", "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\na",
             "E_LENGTH");
    RESPONSE("length-plus", "HTTP/1.1 200 OK\r\nContent-Length: +1\r\n\r\na", "E_LENGTH");
    RESPONSE("length-inner-space", "HTTP/1.1 200 OK\r\nContent-Length: 1 0\r\n\r\na", "E_LENGTH");
    RESPONSE("length-empty", "HTTP/1.1 200 OK\r\nContent-Length:\r\n\r\na", "E_LENGTH");
    RESPONSE("length-empty-element", "HTTP/1.1 200 OK\r\nContent-Length: 1,\r\n\r\na", "E_LENGTH");
    RESPONSE("length-list-other", "HTTP/1.1 200 OK\r\nContent-Length: 1, 2\r\n\r\nab",
             "E_LENGTHS_DIFFER");
    RESPONSE("length-same-value-other-digits",
             "HTTP/1.1 200 OK\r\nContent-Length: 1\r\ncontent-length: 01\r\n\r\nab",
             "OK 200 1.1 [OK] {Content-Length: 1|content-length: 01} LENGTH=1 keep=1 body[a] "
             "trailers{} proof=LENGTH left=1");
    RESPONSE("length-other-then-bad",
             "HTTP/1.1 200 OK\r\nContent-Length: 5,6\r\nContent-Length: x\r\n\r\na", "E_LENGTH");
    RESPONSE("length-hex", "HTTP/1.1 200 OK\r\nContent-Length: 0x1\r\n\r\na", "E_LENGTH");

    RESPONSE("coding-twice",
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n"
             "0\r\n\r\n",
             "E_CODING");
    RESPONSE("coding-chunked-twice",
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, chunked\r\n\r\n0\r\n\r\n", "E_CODING");
    RESPONSE("coding-chunked-not-last",
             "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, gzip\r\n\r\n0\r\n\r\n", "E_CODING");
    RESPONSE("coding-unknown", "HTTP/1.1 200 OK\r\nTransfer-Encoding: x\r\n\r\n", "E_CODING");
    RESPONSE("coding-empty", "HTTP/1.1 200 OK\r\nTransfer-Encoding:\r\n\r\n", "E_CODING");
    RESPONSE("coding-parameter", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked;q=1\r\n\r\n",
             "E_CODING");
    RESPONSE("coding-on-1.0-with-length",
             "HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 1\r\n\r\n",
             "E_CODING");
    /* Fields that frame nothing are not judged: RFC 9112 6.3 rule 1. */
    RESPONSE("no-body-bad-fields",
             "HTTP/1.1 304 No\r\nTransfer-Encoding: gzip\r\nContent-Length: x\r\n\r\n",
             "OK 304 1.1 [No] {Transfer-Encoding: gzip|Content-Length: x} NONE keep=1 body[] "
             "trailers{} proof=NO_BODY left=0");
    RESPONSE_TO("head-chunked", H1_ASKED_HEAD,
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n",
                "OK 200 1.1 [OK] {Transfer-Encoding: chunked} NONE keep=1 body[] trailers{} "
                "proof=NO_BODY left=0");
    RESPONSE_TO("connect-200", H1_ASKED_CONNECT,
                "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",
                "OK 200 1.1 [OK] {Content-Length: 5} NONE switching keep=0 body[] trailers{} "
                "proof=NO_BODY left=5");
    /* Any 2xx opens the tunnel, a 204 too: RFC 9110 9.3.6. */
    RESPONSE_TO("connect-204", H1_ASKED_CONNECT, "HTTP/1.1 204 No\r\n\r\nx",
                "OK 204 1.1 [No] {} NONE switching keep=0 body[] trailers{} proof=NO_BODY left=1");
    RESPONSE_TO("connect-407", H1_ASKED_CONNECT, "HTTP/1.1 407 No\r\nContent-Length: 2\r\n\r\nno",
                "OK 407 1.1 [No] {Content-Length: 2} LENGTH=2 keep=1 body[no] trailers{} "
                "proof=LENGTH left=0");

    RESPONSE("keep-close", "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {Connection: close|Content-Length: 0} LENGTH=0 keep=0 body[] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("keep-close-in-list",
             "HTTP/1.1 200 OK\r\nConnection: x ,\tCLOSE\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {Connection: x ,\\x09CLOSE|Content-Length: 0} LENGTH=0 keep=0 "
             "body[] trailers{} proof=LENGTH left=0");
    RESPONSE("keep-not-a-token",
             "HTTP/1.1 200 OK\r\nConnection: closed\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.1 [OK] {Connection: closed|Content-Length: 0} LENGTH=0 keep=1 body[] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("keep-1.0", "HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.0 [OK] {Content-Length: 0} LENGTH=0 keep=0 body[] trailers{} "
             "proof=LENGTH left=0");
    RESPONSE("keep-1.0-asked",
             "HTTP/1.0 200 OK\r\nConnection: Keep-Alive\r\nContent-Length: 0\r\n\r\n",
             "OK 200 1.0 [OK] {Connection: Keep-Alive|Content-Length: 0} LENGTH=0 keep=1 body[] "
             "trailers{} proof=LENGTH left=0");
    RESPONSE("keep-1.0-both",
             "HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nConnection: close\r\n"
             "Content-Length: 0\r\n\r\n",
             "OK 200 1.0 [OK] {Connection: keep-alive|Connection: close|Content-Length: 0} "
             "LENGTH=0 keep=0 body[] trailers{} proof=LENGTH left=0");

    RESPONSE("chunk-size-blank", CHUNKED "3 \r\nabc\r\n0\r\n\r\n", "E_CHUNK_LINE");
    RESPONSE("chunk-blank-extension", CHUNKED "3 \t;x\r\nabc\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-blank-first", CHUNKED " 3\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-empty-size", CHUNKED "\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-extension-only", CHUNKED ";x\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-extension-bare-cr", CHUNKED "3;x\ry\r\nabc\r\n0\r\n\r\n", "E_CHUNK_LINE");
    RESPONSE("chunk-extension-bare-lf", CHUNKED "3;x\nabc\r\n0\r\n\r\n", "E_CHUNK_LINE");
    RESPONSE("chunk-extension-quoted", CHUNKED "3;a=\"b;c\";d\r\nabc\r\n0;e\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-16-digits", CHUNKED "0000000000000003\r\nabc\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[abc] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-17-digits", CHUNKED "00000000000000003\r\nabc\r\n0\r\n\r\n", "E_CHUNK_SIZE");
    RESPONSE("chunk-largest", CHUNKED "7fffffffffffffff\r\nabc", "E_CUT");
    RESPONSE("chunk-2^63", CHUNKED "8000000000000000\r\nabc", "E_CHUNK_SIZE");
    RESPONSE("chunk-data-then-lf", CHUNKED "3\r\nabc\n0\r\n\r\n", "E_CHUNK_END");
    RESPONSE("chunk-data-cr-then-byte", CHUNKED "3\r\nabc\rX0\r\n\r\n", "E_CHUNK_END");
    RESPONSE("chunk-data-holds-crlf", CHUNKED "4\r\n\r\n0\r\r\n0\r\n\r\n",
             CHUNKED_HEAD "body[\\x0d\\x0a0\\x0d] trailers{} proof=LAST_CHUNK left=0");
    RESPONSE("chunk-last-then-more", CHUNKED "0\r\n\r\nHTTP/1.1 200",
             CHUNKED_HEAD "body[] trailers{} proof=LAST_CHUNK left=12");
    RESPONSE("chunk-last-of-zeros", CHUNKED "000\r\n\r\n",
             CHUNKED_HEAD "body[] trailers{} proof=LAST_CHUNK left=0");
    /* Trailers are read under the rules of a head and never joined to it. */
    RESPONSE("trailer-length", CHUNKED "1\r\na\r\n0\r\nContent-Length: 99\r\nX: 1\r\n y\r\n\r\nZ",
             CHUNKED_HEAD "body[a] trailers{Content-Length: 99|X: 1 y} proof=LAST_CHUNK left=1");
    RESPONSE("trailer-no-colon", CHUNKED "0\r\nbroken\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("trailer-bare-cr", CHUNKED "0\r\nX: 1\rY\r\n\r\n", "E_BARE_CR");
    RESPONSE("trailer-fold-first", CHUNKED "0\r\n X: 1\r\n\r\n", "E_FIELD_LINE");
    RESPONSE("trailer-bare-lf", CHUNKED "0\r\nX: 1\n\n",
             CHUNKED_HEAD "body[] trailers{X: 1} proof=LAST_CHUNK left=0");
    RESPONSE("trailer-cut", CHUNKED "0\r\nX: 1\r\n", "E_CUT");

    REQUEST("request-get", "GET /a?b HTTP/1.1\r\nHost: h\r\n\r\nrest",
            "OK GET /a?b 1.1 {Host: h} NONE keep=1 body[] trailers{} proof=NO_BODY left=4");
    REQUEST("request-post", "POST / HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc",
            "OK POST / 1.1 {Content-Length: 3} LENGTH=3 keep=1 body[abc] trailers{} "
            "proof=LENGTH left=0");
    REQUEST("request-chunked",
            "PUT /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n1\r\na\r\n"
            "0\r\n\r\n",
            "OK PUT /x 1.1 {Transfer-Encoding: chunked} CHUNKED keep=1 body[a] trailers{} "
            "proof=LAST_CHUNK left=0");
    REQUEST("request-1.0", "GET / HTTP/1.0\r\n\r\n",
            "OK GET / 1.0 {} NONE keep=0 body[] trailers{} proof=NO_BODY left=0");
    REQUEST("request-leading-lines", "\r\n\nGET / HTTP/1.1\r\n\r\n",
            "OK GET / 1.1 {} NONE keep=1 body[] trailers{} proof=NO_BODY left=0");
    REQUEST("request-star", "OPTIONS * HTTP/1.1\r\n\r\n",
            "OK OPTIONS * 1.1 {} NONE keep=1 body[] trailers{} proof=NO_BODY left=0");
    REQUEST("request-two-spaces", "GET  / HTTP/1.1\r\n\r\n", "E_START_LINE");
    REQUEST("request-no-version", "GET /\r\n\r\n", "E_START_LINE");
    REQUEST("request-2.0", "GET / HTTP/2.0\r\n\r\n", "E_START_LINE");
    REQUEST("request-long-version", "GET / HTTP/1.11\r\n\r\n", "E_START_LINE");
    REQUEST("request-space-in-target", "GET /a b HTTP/1.1\r\n\r\n", "E_START_LINE");
    REQUEST("request-bad-method", "G(T / HTTP/1.1\r\n\r\n", "E_START_LINE");
    REQUEST("request-no-method", " / HTTP/1.1\r\n\r\n", "E_START_LINE");
    REQUEST("request-trailing-space", "GET / HTTP/1.1 \r\n\r\n", "E_START_LINE");
    REQUEST("request-length-and-chunked",
            "POST / HTTP/1.1\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n",
            "E_LENGTH_AND_CHUNKED");
    REQUEST("request-cut", "GET / HTTP/1.1\r\nHost: h\r\n", "E_CUT");
}

/* A buffer that is built in steps. */
struct build {
    uint8_t *bytes;
    size_t length, room;
};

static void add(struct build *b, const void *bytes, size_t length)
{
    if (length > b->room - b->length) {
        b->room = (b->length + length) * 2;
        b->bytes = realloc(b->bytes, b->room);
        if (!b->bytes)
            abort();
    }
    memcpy(b->bytes + b->length, bytes, length);
    b->length += length;
}

static void add_text(struct build *b, const char *text)
{
    add(b, text, strlen(text));
}

static void add_fill(struct build *b, char byte, size_t count)
{
    for (size_t i = 0; i < count; i++)
        add(b, &byte, 1);
}

static size_t size_4093 = 4093;

/* Read a large input whole and in pieces of 4093 bytes; both must say `expected`. */
static void large(const char *name, struct build *b, bool is_request, enum h1_result expected,
                  size_t field_count)
{
    struct message whole, pieces;

    message_read(b->bytes, b->length, is_request, H1_ASKED_OTHER, piece_all, NULL, &whole);
    message_read(b->bytes, b->length, is_request, H1_ASKED_OTHER, piece_fixed, &size_4093, &pieces);
    if (whole.result != expected)
        printf("  %s: got %s, expected %s\n", name, result_name(whole.result),
               result_name(expected));
    check(whole.result == expected, name, "wrong result");
    check(expected != H1_OK || whole.field_count == field_count, name, "wrong number of fields");
    check(message_same(&whole, &pieces), name, "pieces of 4093 bytes read differently");
    message_free(&whole);
    message_free(&pieces);
    free(b->bytes);
    memset(b, 0, sizeof *b);
}

/* Row D8 and the threat table: every limit at its value and one step over. */
static void limits(void)
{
    struct build b = {0};

    /* A line of exactly 64 KiB: "X: " and 65,533 bytes of value. */
    add_text(&b, "HTTP/1.1 200 OK\r\nX: ");
    add_fill(&b, 'v', H1_MAX_LINE - 3);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("line-64KiB", &b, false, H1_OK, 2);

    add_text(&b, "HTTP/1.1 200 OK\r\nX: ");
    add_fill(&b, 'v', H1_MAX_LINE - 2);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("line-64KiB-and-1", &b, false, H1_E_LINE_SIZE, 0);

    /* The same for a line that never ends, a start line and a folded line. */
    add_text(&b, "HTTP/1.1 200 OK\r\nX: ");
    add_fill(&b, 'v', H1_MAX_LINE - 2);
    large("line-without-end", &b, false, H1_E_LINE_SIZE, 0);

    add_text(&b, "HTTP/1.1 200 ");
    add_fill(&b, 'r', H1_MAX_LINE - 13);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("reason-64KiB", &b, false, H1_OK, 1);

    add_text(&b, "HTTP/1.1 200 ");
    add_fill(&b, 'r', H1_MAX_LINE - 12);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("reason-64KiB-and-1", &b, false, H1_E_LINE_SIZE, 0);

    add_text(&b, "HTTP/1.1 200 OK\r\nX: 1\r\n ");
    add_fill(&b, 'v', H1_MAX_LINE - 1);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("fold-64KiB", &b, false, H1_OK, 2);

    add_text(&b, "HTTP/1.1 200 OK\r\nX: 1\r\n ");
    add_fill(&b, 'v', H1_MAX_LINE);
    add_text(&b, "\r\nContent-Length: 0\r\n\r\n");
    large("fold-64KiB-and-1", &b, false, H1_E_LINE_SIZE, 0);

    /* 2,000 fields and 2,001; folded lines do not count. */
    add_text(&b, "HTTP/1.1 200 OK\r\n");
    for (unsigned i = 0; i < H1_MAX_FIELDS - 1; i++)
        add_text(&b, "A: 1\r\n b\r\n");
    add_text(&b, "Content-Length: 0\r\n\r\n");
    large("fields-2000", &b, false, H1_OK, H1_MAX_FIELDS);

    add_text(&b, "HTTP/1.1 200 OK\r\n");
    for (unsigned i = 0; i < H1_MAX_FIELDS; i++)
        add_text(&b, "A: 1\r\n");
    add_text(&b, "Content-Length: 0\r\n\r\n");
    large("fields-2001", &b, false, H1_E_FIELD_COUNT, 0);

    add_text(&b, "HTTP/1.1 200 OK\r\n");
    for (unsigned i = 0; i < H1_MAX_FIELDS; i++)
        add_text(&b, "A: 1\r\n");
    add_text(&b, "B");
    large("fields-2001-begun", &b, false, H1_E_FIELD_COUNT, 0);

    /* A head of exactly 1 MiB: 17 bytes, then lines of 1,024 bytes, then the rest. */
    for (int over = 0; over < 2; over++) {
        size_t target = H1_MAX_HEAD + (size_t)over;

        add_text(&b, "HTTP/1.1 200 OK\r\n");
        while (target - b.length >= 1024 + 2 + 8) {
            add_text(&b, "X: ");
            add_fill(&b, 'v', 1019);
            add_text(&b, "\r\n");
        }
        size_t value = target - b.length - 3 - 4;

        add_text(&b, "Y: ");
        add_fill(&b, 'v', value);
        add_text(&b, "\r\n\r\n");
        check(b.length == target, "head-1MiB", "the test built a head of the wrong size");
        large(over ? "head-1MiB-and-1" : "head-1MiB", &b, false, over ? H1_E_HEAD_SIZE : H1_OK,
              1024);
    }

    /* Empty lines before the start line are part of the head. */
    add_fill(&b, '\n', H1_MAX_HEAD);
    large("head-of-empty-lines", &b, false, H1_E_HEAD_SIZE, 0);

    /* A request has the same limits. */
    add_text(&b, "GET /");
    add_fill(&b, 'a', H1_MAX_LINE - 14);
    add_text(&b, " HTTP/1.1\r\n\r\n");
    large("target-64KiB", &b, true, H1_OK, 0);

    add_text(&b, "GET /");
    add_fill(&b, 'a', H1_MAX_LINE - 13);
    add_text(&b, " HTTP/1.1\r\n\r\n");
    large("target-64KiB-and-1", &b, true, H1_E_LINE_SIZE, 0);

    /* A chunk line of 4 KiB and one byte more; an extension without end. */
    add_text(&b, CHUNKED "1;");
    add_fill(&b, 'e', H1_MAX_CHUNK_LINE - 2);
    add_text(&b, "\r\na\r\n0\r\n\r\n");
    large("chunk-line-4KiB", &b, false, H1_OK, 1);

    add_text(&b, CHUNKED "1;");
    add_fill(&b, 'e', H1_MAX_CHUNK_LINE - 1);
    add_text(&b, "\r\na\r\n0\r\n\r\n");
    large("chunk-line-4KiB-and-1", &b, false, H1_E_CHUNK_LINE, 0);

    add_text(&b, CHUNKED "1;");
    add_fill(&b, 'e', 100000);
    large("chunk-extension-without-end", &b, false, H1_E_CHUNK_LINE, 0);

    /* Trailers have the limits of a head. */
    add_text(&b, CHUNKED "0\r\n");
    for (unsigned i = 0; i < H1_MAX_FIELDS; i++)
        add_text(&b, "T: 1\r\n");
    add_text(&b, "\r\n");
    large("trailers-2000", &b, false, H1_OK, 1);

    add_text(&b, CHUNKED "0\r\n");
    for (unsigned i = 0; i < H1_MAX_FIELDS + 1; i++)
        add_text(&b, "T: 1\r\n");
    add_text(&b, "\r\n");
    large("trailers-2001", &b, false, H1_E_FIELD_COUNT, 0);

    add_text(&b, CHUNKED "0\r\nT: ");
    add_fill(&b, 'v', H1_MAX_LINE - 2);
    add_text(&b, "\r\n\r\n");
    large("trailer-line-64KiB-and-1", &b, false, H1_E_LINE_SIZE, 0);

    add_text(&b, CHUNKED "0\r\n");
    while (b.length < H1_MAX_HEAD + 100) {
        add_text(&b, "T: ");
        add_fill(&b, 'v', 1019);
        add_text(&b, "\r\n");
    }
    add_text(&b, "\r\n");
    large("trailers-over-1MiB", &b, false, H1_E_HEAD_SIZE, 0);

    /* A table smaller than the limit refuses what does not fit. */
    {
        uint8_t head[] = "HTTP/1.1 200 OK\r\nA: 1\r\nB: 2\r\nC: 3\r\n\r\n";
        struct h1_field two[2];
        struct h1_response response;

        check(h1_response_parse(head, sizeof head - 1, &response, two, 2) == H1_E_FIELD_COUNT,
              "table-of-two", "a third field was not refused");
    }
}

/* The bytes of RFC 9110 5.6.2 that make a token. */
static bool token_byte(unsigned c)
{
    static const char marks[] = "!#$%&'*+-.^_`|~";

    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c != 0 && strchr(marks, (int)c) != NULL);
}

/* Every byte value in a field name and in a field value of a response. */
static void every_byte_read(void)
{
    for (unsigned c = 0; c < 256; c++) {
        uint8_t input[64];
        size_t length;
        struct message m;
        enum h1_result expected;
        char name[32];

        /* In a name: "X?Y: 1". */
        length = (size_t)snprintf((char *)input, sizeof input, "HTTP/1.1 200 OK\r\nX_Y: 1\r\n\r\n");
        input[18] = (uint8_t)c;
        if (token_byte(c) || c == ':')
            expected = H1_OK; /* a colon ends the name at X */
        else if (c == '\r')
            expected = H1_E_BARE_CR;
        else
            expected = H1_E_FIELD_LINE; /* a line feed leaves "X" without a colon */
        message_read(input, length, false, H1_ASKED_OTHER, piece_all, NULL, &m);
        snprintf(name, sizeof name, "name-byte-%02x", c);
        check(m.result == expected, name, result_name(m.result));
        if (expected == H1_OK && m.result == H1_OK)
            check(m.fields[0].name.length == (c == ':' ? 1u : 3u), name, "wrong name");
        message_free(&m);

        /* In a value: "X: a?b". */
        length = (size_t)snprintf((char *)input, sizeof input, "HTTP/1.1 200 OK\r\nX: a_b\r\n\r\n");
        input[21] = (uint8_t)c;
        if (c == '\t' || c == ' ' || (c >= 0x21 && c != 0x7f))
            expected = H1_OK;
        else if (c == '\r')
            expected = H1_E_BARE_CR;
        else if (c == '\n')
            expected = H1_E_FIELD_LINE; /* the next line is "b" */
        else
            expected = H1_E_FIELD_BYTE;
        message_read(input, length, false, H1_ASKED_OTHER, piece_all, NULL, &m);
        snprintf(name, sizeof name, "value-byte-%02x", c);
        check(m.result == expected, name, result_name(m.result));
        if (expected == H1_OK && m.result == H1_OK)
            check(m.fields[0].value.length == 3 &&
                      m.head[m.fields[0].value.offset + 1] == (uint8_t)c,
                  name, "wrong value");
        message_free(&m);
    }
}

/* Every byte value at each of 17 places of a longer value: the scans read eight at a time. */
static void every_byte_far(void)
{
    static const char head[] = "HTTP/1.1 200 OK\r\nX: aaaaaaaaaaaaaaaaa\r\n\r\n";

    for (size_t place = 20; place < 37; place++) {
        unsigned wrong = 0;

        for (unsigned c = 0; c < 256; c++) {
            uint8_t input[sizeof head];
            struct message m;
            bool edge = place == 20 || place == 36;
            enum h1_result expected = H1_OK;

            memcpy(input, head, sizeof head);
            input[place] = (uint8_t)c;
            if (c == '\r')
                expected = H1_E_BARE_CR;
            else if (c == '\n' && place != 36)
                expected = H1_E_FIELD_LINE; /* the rest is a line without a colon */
            else if (c != '\n' && c != '\t' && (c < 0x20 || c == 0x7f))
                expected = H1_E_FIELD_BYTE;
            message_read(input, sizeof head - 1, false, H1_ASKED_OTHER, piece_all, NULL, &m);
            if (m.result != expected)
                wrong++;
            else if (expected == H1_OK && c != '\n' &&
                     m.fields[0].value.length != (edge && (c == ' ' || c == '\t') ? 16u : 17u))
                wrong++;
            message_free(&m);
        }
        check(wrong == 0, "value-place", "a byte was judged wrongly");
    }
}

/* Row D1: every byte value in each place of a request that is written. */
static void every_byte_written(void)
{
    for (unsigned c = 0; c < 256; c++) {
        uint8_t out[64];
        uint8_t part[3] = {'a', (uint8_t)c, 'b'};
        struct h1_writer w;
        char name[32];
        bool valid;

        snprintf(name, sizeof name, "write-method-%02x", c);
        valid = token_byte(c);
        h1_writer_start(&w, out, sizeof out);
        h1_write_request_line(&w, part, 3, (const uint8_t *)"/", 1);
        check(h1_write_end(&w) == (valid ? H1_OK : H1_E_REQUEST), name, "wrong verdict");
        check(valid ? (w.length == 18 && out[1] == c &&
                       memcmp(out + 3, " / HTTP/1.1\r\n\r\n", 15) == 0)
                    : w.length == 0,
              name, "wrong bytes");

        snprintf(name, sizeof name, "write-target-%02x", c);
        valid = c >= 0x21 && c != 0x7f;
        h1_writer_start(&w, out, sizeof out);
        h1_write_request_line(&w, (const uint8_t *)"GET", 3, part, 3);
        check(h1_write_end(&w) == (valid ? H1_OK : H1_E_REQUEST), name, "wrong verdict");
        check(valid ? (w.length == 20 && out[5] == c) : w.length == 0, name, "wrong bytes");

        snprintf(name, sizeof name, "write-name-%02x", c);
        valid = token_byte(c);
        h1_writer_start(&w, out, sizeof out);
        h1_write_field(&w, part, 3, (const uint8_t *)"v", 1);
        check(h1_write_end(&w) == (valid ? H1_OK : H1_E_REQUEST), name, "wrong verdict");
        check(valid ? (w.length == 10 && memcmp(out + 3, ": v\r\n\r\n", 7) == 0) : w.length == 0,
              name, "wrong bytes");

        snprintf(name, sizeof name, "write-value-%02x", c);
        valid = c != 0 && c != '\r' && c != '\n';
        h1_writer_start(&w, out, sizeof out);
        h1_write_field(&w, (const uint8_t *)"N", 1, part, 3);
        check(h1_write_end(&w) == (valid ? H1_OK : H1_E_REQUEST), name, "wrong verdict");
        check(valid ? (w.length == 10 && out[4] == c) : w.length == 0, name, "wrong bytes");

        snprintf(name, sizeof name, "write-reason-%02x", c);
        valid = c == '\t' || c == ' ' || (c >= 0x21 && c != 0x7f);
        h1_writer_start(&w, out, sizeof out);
        h1_write_status_line(&w, 200, part, 3);
        check(h1_write_end(&w) == (valid ? H1_OK : H1_E_REQUEST), name, "wrong verdict");
        check(valid ? (w.length == 20 && out[14] == c) : w.length == 0, name, "wrong bytes");
    }
}

static void writer(void)
{
    uint8_t out[128];
    struct h1_writer w;
    static const char request[] = "POST /a?b HTTP/1.1\r\nHost: h\r\nX: \r\n\r\n";
    static const char response[] = "HTTP/1.1 404 Not Found\r\n\r\n";
    uint8_t line[18];

    h1_writer_start(&w, out, sizeof out);
    h1_write_request_line(&w, (const uint8_t *)"POST", 4, (const uint8_t *)"/a?b", 4);
    h1_write_field(&w, (const uint8_t *)"Host", 4, (const uint8_t *)"h", 1);
    h1_write_field(&w, (const uint8_t *)"X", 1, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_OK, "write-request", "refused");
    check(w.length == sizeof request - 1 && memcmp(out, request, w.length) == 0, "write-request",
          "wrong bytes");

    h1_writer_start(&w, out, sizeof out);
    h1_write_status_line(&w, 404, (const uint8_t *)"Not Found", 9);
    check(h1_write_end(&w) == H1_OK, "write-response", "refused");
    check(w.length == sizeof response - 1 && memcmp(out, response, w.length) == 0, "write-response",
          "wrong bytes");

    /* Empty parts, and a status that is no status. */
    h1_writer_start(&w, out, sizeof out);
    h1_write_request_line(&w, (const uint8_t *)"", 0, (const uint8_t *)"/", 1);
    check(h1_write_end(&w) == H1_E_REQUEST && w.length == 0, "write-empty-method", "accepted");
    h1_writer_start(&w, out, sizeof out);
    h1_write_request_line(&w, (const uint8_t *)"GET", 3, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_E_REQUEST && w.length == 0, "write-empty-target", "accepted");
    h1_writer_start(&w, out, sizeof out);
    h1_write_field(&w, (const uint8_t *)"", 0, (const uint8_t *)"v", 1);
    check(h1_write_end(&w) == H1_E_REQUEST && w.length == 0, "write-empty-name", "accepted");
    h1_writer_start(&w, out, sizeof out);
    h1_write_status_line(&w, 99, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_E_REQUEST && w.length == 0, "write-status-99", "accepted");
    h1_writer_start(&w, out, sizeof out);
    h1_write_status_line(&w, 1000, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_E_REQUEST && w.length == 0, "write-status-1000", "accepted");

    /* After a refusal nothing more is written. */
    h1_writer_start(&w, out, sizeof out);
    h1_write_request_line(&w, (const uint8_t *)"GET", 3, (const uint8_t *)"/", 1);
    h1_write_field(&w, (const uint8_t *)"X", 1, (const uint8_t *)"a\r\nY: b", 7);
    h1_write_field(&w, (const uint8_t *)"Z", 1, (const uint8_t *)"c", 1);
    check(h1_write_end(&w) == H1_E_REQUEST, "write-after-refusal", "accepted");
    check(w.length == 16, "write-after-refusal", "bytes were written after the refusal");

    /* A head that exactly fills the buffer, and one byte less room. */
    h1_writer_start(&w, out, sizeof request - 1);
    h1_write_request_line(&w, (const uint8_t *)"POST", 4, (const uint8_t *)"/a?b", 4);
    h1_write_field(&w, (const uint8_t *)"Host", 4, (const uint8_t *)"h", 1);
    h1_write_field(&w, (const uint8_t *)"X", 1, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_OK, "write-exact-room", "refused");
    memset(out, 0xee, sizeof out);
    h1_writer_start(&w, out, sizeof request - 2);
    h1_write_request_line(&w, (const uint8_t *)"POST", 4, (const uint8_t *)"/a?b", 4);
    h1_write_field(&w, (const uint8_t *)"Host", 4, (const uint8_t *)"h", 1);
    h1_write_field(&w, (const uint8_t *)"X", 1, (const uint8_t *)"", 0);
    check(h1_write_end(&w) == H1_E_HEAD_SIZE, "write-no-room", "accepted");
    check(out[sizeof request - 2] == 0xee, "write-no-room", "wrote past the room");

    check(h1_chunk_line(line, 1) == 3 && memcmp(line, "1\r\n", 3) == 0, "chunk-line-1", "wrong");
    check(h1_chunk_line(line, 0x1f0) == 5 && memcmp(line, "1f0\r\n", 5) == 0, "chunk-line-1f0",
          "wrong");
    check(h1_chunk_line(line, UINT64_MAX) == 18 && memcmp(line, "ffffffffffffffff\r\n", 18) == 0,
          "chunk-line-max", "wrong");
    check(h1_chunk_line(line, (uint64_t)1 << 60) == 18 &&
              memcmp(line, "1000000000000000\r\n", 18) == 0,
          "chunk-line-2^60", "wrong");
}

/* The public error of every refusal (ADR-532). */
static void errors(void)
{
    static const struct {
        enum h1_result result;
        int code;
    } codes[] = {
        {H1_OK, 0},
        {H1_MORE, 0},
        {H1_E_START_LINE, -1017},
        {H1_E_BARE_CR, -1017},
        {H1_E_FIELD_LINE, -1017},
        {H1_E_FIELD_BYTE, -1017},
        {H1_E_HEAD_SIZE, -1103},
        {H1_E_LINE_SIZE, -1103},
        {H1_E_FIELD_COUNT, -1103},
        {H1_E_LENGTH, -1017},
        {H1_E_LENGTHS_DIFFER, -1017},
        {H1_E_LENGTH_AND_CHUNKED, -1005},
        {H1_E_CODING, -1017},
        {H1_E_CHUNK_SIZE, -1017},
        {H1_E_CHUNK_LINE, -1017},
        {H1_E_CHUNK_END, -1017},
        {H1_E_CUT, -1005},
        {H1_E_REQUEST, -1000},
    };

    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++)
        check(h1_url_error(codes[i].result) == codes[i].code, result_name(codes[i].result),
              "wrong public error");
}

/* Which statuses have a body, for each kind of request: RFC 9112 6.3. */
static void framing_matrix(void)
{
    for (unsigned status = 100; status <= 999; status++) {
        for (int asked = H1_ASKED_OTHER; asked <= H1_ASKED_CONNECT; asked++) {
            char input[64], name[32];
            struct message m;
            bool interim = status < 200 && status != 101;
            bool switching = status == 101 || (asked == H1_ASKED_CONNECT && status / 100 == 2);
            bool has_body = status >= 200 && status != 204 && status != 304 &&
                            asked != H1_ASKED_HEAD && !switching;
            size_t length = (size_t)snprintf(
                input, sizeof input, "HTTP/1.1 %u X\r\nContent-Length: 2\r\n\r\nab", status);

            message_read((const uint8_t *)input, length, false, (enum h1_asked)asked, piece_all,
                         NULL, &m);
            snprintf(name, sizeof name, "status-%u-asked-%d", status, asked);
            check(m.result == H1_OK && m.response.status == status &&
                      m.framing.interim == interim && m.framing.switching == switching &&
                      m.body_length == (has_body ? 2u : 0u) &&
                      m.framing.kind == (has_body ? H1_BODY_LENGTH : H1_BODY_NONE) &&
                      m.proof == (has_body ? H1_PROOF_LENGTH : H1_PROOF_NO_BODY) &&
                      m.framing.keep_alive == !switching,
                  name, "wrong framing");
            message_free(&m);
        }
    }
}

int main(void)
{
    measured_cases();
    grammar_cases();
    limits();
    every_byte_read();
    every_byte_far();
    every_byte_written();
    writer();
    errors();
    framing_matrix();
    printf("cfnetwork_http1: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
