/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hand-written cases for the reference parser. The expected values come from the project
 * rules, not from running the parser.
 */

#include "reference.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define F(name) (1u << REF_##name)
#define ALL ((size_t) - 1) /* consumed: the whole input */

#define HEAD_LIMIT 1048576u
#define LINE_LIMIT 65536u

/* Common starts of an input. */
#define RESP "HTTP/1.1 200 OK\r\n"                                 /* 17 bytes */
#define CH "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" /* 47 bytes */

static int passed, failed;
static bool case_ok;
static const char *case_name;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            case_ok = false;                                                                       \
            printf("FAIL %s: %s (line %d)\n", case_name, #condition, __LINE__);                    \
        }                                                                                          \
    } while (0)

static void begin(const char *name)
{
    case_name = name;
    case_ok = true;
}

static void finish(struct ref_message *m)
{
    ref_free(m);
    if (case_ok) {
        passed++;
    }
    else {
        failed++;
    }
}

static bool bytes_are(const struct ref_bytes *bytes, const char *text)
{
    size_t length = strlen(text);
    return bytes->length == length && (length == 0 || memcmp(bytes->data, text, length) == 0);
}

/* Do the pairs read as "name:value\n" for each pair equal the text? */
static bool pairs_are(const struct ref_pair *pairs, size_t count, const char *text)
{
    size_t at = 0, length = strlen(text);
    for (size_t i = 0; i < count; i++) {
        const struct ref_bytes *parts[2] = {&pairs[i].name, &pairs[i].value};
        for (int k = 0; k < 2; k++) {
            size_t n = parts[k]->length;
            if (length - at < n + 1 || (n > 0 && memcmp(text + at, parts[k]->data, n) != 0)) {
                return false;
            }
            at += n;
            if (text[at] != (k == 0 ? ':' : '\n')) {
                return false;
            }
            at++;
        }
    }
    return at == length;
}

/* The faults must hold every bit of "must" and nothing outside must | maybe. */
static void check_faults(const struct ref_message *m, uint32_t must, uint32_t maybe, bool cut)
{
    CHECK((m->faults & must) == must);
    CHECK((m->faults & ~(must | maybe)) == 0);
    CHECK(m->cut == cut);
}

struct test {
    const char *name;
    bool request;
    enum ref_asked asked;
    const char *input;
    size_t input_length;
    uint32_t faults, maybe; /* required faults; faults that are allowed in addition */
    bool cut;
    bool head; /* expected head_ok */
    /* checked when head is set and faults == 0: */
    int status, minor;
    const char *reason, *method, *target, *fields; /* NULL: not checked */
    enum ref_body kind;
    uint64_t length;
    bool interim, switching, keep;
    /* checked when faults == 0 and !cut: */
    const char *body, *trailers; /* NULL: must be empty */
    enum ref_proof proof;
    size_t consumed;
};

#define IN(text) .input = text, .input_length = sizeof(text) - 1
#define OK200 .head = true, .status = 200, .minor = 1
#define CLOSE_BODY .kind = REF_BODY_CLOSE, .proof = REF_PROOF_CONNECTION, .consumed = ALL
#define NO_BODY .kind = REF_BODY_NONE, .proof = REF_PROOF_NO_BODY
#define CHUNKED OK200, .kind = REF_BODY_CHUNKED, .keep = true
#define LAST_CHUNK CHUNKED, .proof = REF_PROOF_LAST_CHUNK
#define REQ .request = true

static const struct test tests[] = {
    /* ---- rules A, B: lines ---- */
    {"crlf lines", IN(RESP "Content-Length: 5\r\n\r\nhello"), OK200, .reason = "OK",
     .fields = "Content-Length:5\n", .kind = REF_BODY_LENGTH, .length = 5, .keep = true,
     .body = "hello", .proof = REF_PROOF_LENGTH, .consumed = 43},
    {"bare lf lines", IN("HTTP/1.1 200 OK\nContent-Length: 5\n\nhelloEXTRA"), OK200, .reason = "OK",
     .fields = "Content-Length:5\n", .kind = REF_BODY_LENGTH, .length = 5, .keep = true,
     .body = "hello", .proof = REF_PROOF_LENGTH, .consumed = 40},
    {"mixed line ends", IN("HTTP/1.1 200 OK\r\nA: b\nC: d\r\n\n"), OK200, .fields = "A:b\nC:d\n",
     CLOSE_BODY},
    {"leading empty lines", IN("\r\n\n\r\nHTTP/1.1 204 No Content\r\n\r\n"), .head = true,
     .status = 204, .minor = 1, .reason = "No Content", .fields = "", NO_BODY, .keep = true,
     .consumed = ALL},
    {"leading empty lines request", REQ, IN("\r\n\nGET / HTTP/1.1\r\n\r\n"), .head = true,
     .minor = 1, .method = "GET", .target = "/", NO_BODY, .keep = true, .consumed = ALL},
    {"bare cr in value", IN(RESP "A: b\rc\r\n\r\n"), .faults = F(BARE_CR), .maybe = F(FIELD_BYTE)},
    {"bare cr in reason", IN("HTTP/1.1 200 O\rK\r\n\r\n"), .faults = F(BARE_CR),
     .maybe = F(START_LINE)},
    {"cr cr lf", IN("HTTP/1.1 200 OK\r\r\n\r\n"), .faults = F(BARE_CR), .maybe = F(START_LINE)},
    {"bare cr in name", IN(RESP "A\rB: c\r\n\r\n"), .faults = F(BARE_CR), .maybe = F(FIELD_LINE)},
    {"bare cr in target", REQ, IN("GET /a\rb HTTP/1.1\r\n\r\n"), .faults = F(BARE_CR),
     .maybe = F(START_LINE)},
    {"blank line is not empty", IN(RESP "A: b\r\n \r\n\r\n"), OK200, .fields = "A:b\n", CLOSE_BODY},
    {"blank line after start line", IN(RESP " \r\n\r\n"), .faults = F(FIELD_LINE)},
    {"tab line after start line", IN(RESP "\t\r\n\r\n"), .faults = F(FIELD_LINE)},

    /* ---- rule G: incomplete heads ---- */
    {"empty input", IN(""), .cut = true},
    {"empty input request", REQ, IN(""), .cut = true},
    {"only empty lines", IN("\r\n\r\n\n"), .cut = true},
    {"head without end", IN(RESP "A: b\r\n"), .cut = true},
    {"head ends in cr", IN(RESP "A: b\r\n\r"), .cut = true},
    {"line ends in cr", IN(RESP "A: b\r"), .cut = true},
    {"start line unfinished", IN("HTTP/1.1 200 OK"), .cut = true},
    {"incomplete bare cr", IN(RESP "A: b\rc"), .faults = F(BARE_CR)},
    {"incomplete cr cr", IN(RESP "A: b\r\r"), .faults = F(BARE_CR)},
    {"incomplete bare cr request", REQ, IN("GET / HTTP/1.1\r\nA: b\rc\r\n"), .faults = F(BARE_CR)},
    {"prefix H", IN("H"), .cut = true},
    {"prefix HTT", IN("HTT"), .cut = true},
    {"prefix HTTP/1.", IN("HTTP/1."), .cut = true},
    {"prefix wrong", IN("HTTX"), .faults = F(START_LINE)},
    {"prefix wrong first byte", IN("XTTP/1.1 200 OK\r\n"), .faults = F(START_LINE)},
    {"prefix wrong after empty line", IN("\r\nX"), .faults = F(START_LINE)},
    {"prefix wrong version", IN("HTTP/2 200 OK\r\nA: b\r\n"), .faults = F(START_LINE)},
    {"incomplete bad field line", IN(RESP "bad line\r\n"), .cut = true},
    {"incomplete bad field byte", IN(RESP "A: \x01\r\n"), .cut = true},
    {"incomplete bad status", IN("HTTP/1.1 2x0 OK\r\n"), .cut = true},
    {"incomplete request no prefix check", REQ, IN("\x01"), .cut = true},
    {"incomplete request bad line", REQ, IN("GET  / HTTP/1.1\r\nbad\r\n"), .cut = true},

    /* ---- rule D: response start line ---- */
    {"minor 0", IN("HTTP/1.0 200 OK\r\n\r\nabc"), .head = true, .status = 200, .minor = 0,
     .reason = "OK", .fields = "", .body = "abc", CLOSE_BODY},
    {"minor 9 is 1", IN("HTTP/1.9 200 OK\r\nContent-Length: 0\r\n\r\n"), OK200,
     .kind = REF_BODY_LENGTH, .length = 0, .keep = true, .proof = REF_PROOF_LENGTH,
     .consumed = ALL},
    {"no reason, no space", IN("HTTP/1.1 200\r\n\r\n"), OK200, .reason = "", CLOSE_BODY},
    {"no reason, space", IN("HTTP/1.1 200 \r\n\r\n"), OK200, .reason = "", CLOSE_BODY},
    {"reason only blanks", IN("HTTP/1.1 200  \t \r\n\r\n"), OK200, .reason = "", CLOSE_BODY},
    {"many spaces", IN("HTTP/1.1   404   Not  Found \t\r\n\r\n"), .head = true, .status = 404,
     .minor = 1, .reason = "Not  Found", CLOSE_BODY},
    {"reason high bytes", IN("HTTP/1.1 200 caf\xc3\xa9\tx~!\r\n\r\n"), OK200,
     .reason = "caf\xc3\xa9\tx~!", CLOSE_BODY},
    {"status 999", IN("HTTP/1.1 999 X\r\n\r\n"), .head = true, .status = 999, .minor = 1,
     .reason = "X", CLOSE_BODY},
    {"status 200OK", IN("HTTP/1.1 200OK\r\n\r\n"), .faults = F(START_LINE)},
    {"status 099", IN("HTTP/1.1 099 Low\r\n\r\n"), .faults = F(START_LINE)},
    {"status 000", IN("HTTP/1.1 000\r\n\r\n"), .faults = F(START_LINE)},
    {"status 4 digits", IN("HTTP/1.1 2000 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"status 2 digits", IN("HTTP/1.1 20 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"status letter", IN("HTTP/1.1 2x0 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"status missing", IN("HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"no space before status", IN("HTTP/1.1200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"tab before status", IN("HTTP/1.1\t200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"tab after status", IN("HTTP/1.1 200\tOK\r\n\r\n"), .faults = F(START_LINE)},
    {"lower case version", IN("http/1.1 200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"major 2", IN("HTTP/2.0 200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"minor not a digit", IN("HTTP/1.x 200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"minor two digits", IN("HTTP/1.10 200 OK\r\n\r\n"), .faults = F(START_LINE)},
    {"reason control byte", IN("HTTP/1.1 200 O\x01K\r\n\r\n"), .faults = F(START_LINE)},
    {"reason del byte", IN("HTTP/1.1 200 O\x7f\r\n\r\n"), .faults = F(START_LINE)},
    {"reason nul byte",
     IN("HTTP/1.1 200 O\x00"
        "K\r\n\r\n"),
     .faults = F(START_LINE)},
    {"start line and field line", IN("HTTP/1.1 200OK\r\nnocolon\r\n\r\n"),
     .faults = F(START_LINE) | F(FIELD_LINE)},

    /* ---- rule E: request start line ---- */
    {"request get", REQ, IN("GET / HTTP/1.1\r\nHost: a\r\n\r\nGET"), .head = true, .minor = 1,
     .method = "GET", .target = "/", .fields = "Host:a\n", NO_BODY, .keep = true, .consumed = 27},
    {"request post 1.0", REQ,
     IN("POST /p HTTP/1.0\r\nContent-Length: 3\r\nConnection: keep-alive\r\n\r\nabcX"),
     .head = true, .minor = 0, .method = "POST", .target = "/p", .kind = REF_BODY_LENGTH,
     .length = 3, .keep = true, .body = "abc", .proof = REF_PROOF_LENGTH, .consumed = 66},
    {"request all token bytes", REQ, IN("M!#$%&'*+-.^_`|~9 * HTTP/1.1\r\n\r\n"), .head = true,
     .minor = 1, .method = "M!#$%&'*+-.^_`|~9", .target = "*", NO_BODY, .keep = true,
     .consumed = ALL},
    {"request target high bytes", REQ, IN("GET /\xff\x80~! HTTP/1.1\r\n\r\n"), .head = true,
     .minor = 1, .method = "GET", .target = "/\xff\x80~!", NO_BODY, .keep = true, .consumed = ALL},
    {"request chunked", REQ,
     IN("PUT /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n"), .head = true,
     .minor = 1, .method = "PUT", .target = "/x", .kind = REF_BODY_CHUNKED, .keep = true,
     .body = "abc", .proof = REF_PROOF_LAST_CHUNK, .consumed = ALL},
    {"request 1.0 no keep-alive", REQ, IN("GET / HTTP/1.0\r\n\r\n"), .head = true, .minor = 0,
     NO_BODY, .keep = false, .consumed = ALL},
    {"request close", REQ, IN("GET / HTTP/1.1\r\nConnection: close\r\n\r\n"), .head = true,
     .minor = 1, NO_BODY, .keep = false, .consumed = ALL},
    {"request two spaces", REQ, IN("GET  / HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request two spaces before version", REQ, IN("GET /  HTTP/1.1\r\n\r\n"),
     .faults = F(START_LINE)},
    {"request trailing space", REQ, IN("GET / HTTP/1.1 \r\n\r\n"), .faults = F(START_LINE)},
    {"request bad method byte", REQ, IN("G(T / HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request empty method", REQ, IN(" / HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request space in target", REQ, IN("GET /a b HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request del in target", REQ, IN("GET /\x7f HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request lower case version", REQ, IN("GET / http/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request no version", REQ, IN("GET /\r\n\r\n"), .faults = F(START_LINE)},
    {"request only method", REQ, IN("GET\r\n\r\n"), .faults = F(START_LINE)},
    {"request tab separator", REQ, IN("GET\t/ HTTP/1.1\r\n\r\n"), .faults = F(START_LINE)},
    {"request version 2", REQ, IN("GET / HTTP/2.0\r\n\r\n"), .faults = F(START_LINE)},
    {"request length and chunked", REQ,
     IN("POST / HTTP/1.1\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n"),
     .faults = F(LENGTH_AND_CHUNKED), .head = true},
    {"request lengths differ", REQ, IN("POST / HTTP/1.1\r\nContent-Length: 3, 4\r\n\r\n"),
     .faults = F(LENGTHS_DIFFER), .head = true},
    {"request bad length", REQ, IN("POST / HTTP/1.1\r\nContent-Length: 3x\r\n\r\n"),
     .faults = F(LENGTH), .head = true},
    {"request bad coding", REQ, IN("POST / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n"),
     .faults = F(CODING), .head = true},
    {"request body cut", REQ, IN("POST / HTTP/1.1\r\nContent-Length: 3\r\n\r\nab"), .cut = true,
     .head = true, .minor = 1, .kind = REF_BODY_LENGTH, .length = 3, .keep = true},

    /* ---- rule F: field lines ---- */
    {"value trimming", IN(RESP "A:b\r\nB:   \r\nC: \t x y \t\r\nD:\r\n\r\n"), OK200,
     .fields = "A:b\nB:\nC:x y\nD:\n", CLOSE_BODY},
    {"colon in value", IN(RESP "A: b:c\r\nx-Y_z.1: \"q\"\r\n\r\n"), OK200,
     .fields = "A:b:c\nx-Y_z.1:\"q\"\n", CLOSE_BODY},
    {"value high bytes", IN(RESP "A: \x80\xff\t~\r\n\r\n"), OK200, .fields = "A:\x80\xff\t~\n",
     CLOSE_BODY},
    {"continuation lines", IN(RESP "A: b\r\n  c  \r\n\td\r\nE:\r\n f\r\nG: g\r\n \r\n\r\n"), OK200,
     .fields = "A:b c d\nE:f\nG:g\n", CLOSE_BODY},
    {"no colon", IN(RESP "nocolon\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"empty name", IN(RESP ": v\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"space before colon", IN(RESP "A : b\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"tab before colon", IN(RESP "A\t: b\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"bad name byte", IN(RESP "A(B: c\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"continuation first", IN(RESP " A: b\r\nC: d\r\n\r\n"), .faults = F(FIELD_LINE)},
    {"nul in value",
     IN(RESP "A: b\x00"
             "c\r\n\r\n"),
     .faults = F(FIELD_BYTE)},
    {"del in value", IN(RESP "A: b\x7f\r\n\r\n"), .faults = F(FIELD_BYTE)},
    {"control in continuation", IN(RESP "A: b\r\n c\x01\r\n\r\n"), .faults = F(FIELD_BYTE)},
    {"field line and field byte", IN(RESP "A: \x1f\r\nnocolon\r\n\r\n"),
     .faults = F(FIELD_LINE) | F(FIELD_BYTE)},
    {"request field faults", REQ, IN("GET / HTTP/1.1\r\nA: \x0b\r\nB C: d\r\n\r\n"),
     .faults = F(FIELD_LINE) | F(FIELD_BYTE)},

    /* ---- rule I: framing ---- */
    {"100 ignores length fields",
     IN("HTTP/1.1 100 Continue\r\nTransfer-Encoding: gzip\r\nContent-Length: x\r\n\r\n" RESP
        "\r\n"),
     .head = true, .status = 100, .minor = 1, .reason = "Continue", NO_BODY, .interim = true,
     .keep = true, .consumed = 69},
    {"199 is interim", IN("HTTP/1.1 199 X\r\n\r\n"), .head = true, .status = 199, .minor = 1,
     NO_BODY, .interim = true, .keep = true, .consumed = ALL},
    {"101 switches", IN("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\nraw"),
     .head = true, .status = 101, .minor = 1, NO_BODY, .switching = true, .keep = false,
     .consumed = 56},
    {"204 ignores content-length", IN("HTTP/1.1 204 N\r\nContent-Length: 5\r\n\r\nhello"),
     .head = true, .status = 204, .minor = 1, NO_BODY, .keep = true, .consumed = 37},
    {"304 ignores transfer-encoding",
     IN("HTTP/1.1 304 N\r\nTransfer-Encoding: bogus\r\nConnection: close\r\n\r\n"), .head = true,
     .status = 304, .minor = 1, NO_BODY, .keep = false, .consumed = ALL},
    {"head asked", .asked = REF_ASKED_HEAD, IN(RESP "Content-Length: 100\r\n\r\n"), OK200, NO_BODY,
     .keep = true, .consumed = ALL},
    {"head asked ignores conflict", .asked = REF_ASKED_HEAD,
     IN(RESP "Content-Length: 1,2\r\nTransfer-Encoding: x\r\n\r\n"), OK200, NO_BODY, .keep = true,
     .consumed = ALL},
    {"connect 200 switches", .asked = REF_ASKED_CONNECT, IN(RESP "Content-Length: 5\r\n\r\ntunnel"),
     OK200, NO_BODY, .switching = true, .keep = false, .consumed = 38},
    {"connect 299 switches", .asked = REF_ASKED_CONNECT, IN("HTTP/1.1 299 X\r\n\r\n"), .head = true,
     .status = 299, .minor = 1, NO_BODY, .switching = true, .consumed = ALL},
    {"connect 300 has a body", .asked = REF_ASKED_CONNECT,
     IN("HTTP/1.1 300 X\r\nContent-Length: 2\r\n\r\nhi"), .head = true, .status = 300, .minor = 1,
     .kind = REF_BODY_LENGTH, .length = 2, .keep = true, .body = "hi", .proof = REF_PROOF_LENGTH,
     .consumed = ALL},
    {"chunked upper case", IN(RESP "transfer-ENCODING:  CHUNKED \r\n\r\n0\r\n\r\n"), LAST_CHUNK,
     .consumed = ALL},
    {"coding gzip", IN(RESP "Transfer-Encoding: gzip\r\n\r\n"), .faults = F(CODING), .head = true},
    {"coding gzip, chunked", IN(RESP "Transfer-Encoding: gzip, chunked\r\n\r\n"),
     .faults = F(CODING), .head = true},
    {"coding two fields",
     IN(RESP "Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n"
             "\r\n0\r\n\r\n"),
     .faults = F(CODING), .head = true},
    {"coding empty", IN(RESP "Transfer-Encoding:\r\n\r\n"), .faults = F(CODING), .head = true},
    {"coding with minor 0", IN("HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"),
     .faults = F(CODING), .head = true},
    {"length and chunked", IN(RESP "Transfer-Encoding: chunked\r\nContent-Length: abc\r\n\r\n"),
     .faults = F(LENGTH_AND_CHUNKED), .head = true},
    {"length and chunked, length first",
     IN(RESP "content-length: 5\r\nTransfer-Encoding: chunked\r\n\r\n"),
     .faults = F(LENGTH_AND_CHUNKED), .head = true},
    {"length and bad coding", IN(RESP "Transfer-Encoding: gzip\r\nContent-Length: 1\r\n\r\n"),
     .faults = F(CODING) | F(LENGTH_AND_CHUNKED), .head = true},
    {"length list equal", IN(RESP "Content-Length: 5 ,\t5\r\n\r\nhello"), OK200,
     .kind = REF_BODY_LENGTH, .length = 5, .keep = true, .body = "hello", .proof = REF_PROOF_LENGTH,
     .consumed = ALL},
    {"length two fields equal", IN(RESP "Content-Length: 5\r\ncontent-length: 005\r\n\r\nhello"),
     OK200, .kind = REF_BODY_LENGTH, .length = 5, .keep = true, .body = "hello",
     .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"length leading zeros", IN(RESP "Content-Length: 000000000000000000000000000002\r\n\r\nhi"),
     OK200, .kind = REF_BODY_LENGTH, .length = 2, .keep = true, .body = "hi",
     .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"length zero with rest", IN(RESP "Content-Length: 0\r\n\r\nrest"), OK200,
     .kind = REF_BODY_LENGTH, .length = 0, .keep = true, .proof = REF_PROOF_LENGTH, .consumed = 38},
    {"length then next message", IN(RESP "Content-Length: 2\r\n\r\nhiHTTP/1.1 404"), OK200,
     .kind = REF_BODY_LENGTH, .length = 2, .keep = true, .body = "hi", .proof = REF_PROOF_LENGTH,
     .consumed = 40},
    {"length max", IN(RESP "Content-Length: 9223372036854775807\r\n\r\nabc"), .cut = true, OK200,
     .kind = REF_BODY_LENGTH, .length = 9223372036854775807ull, .keep = true},
    {"length max plus one", IN(RESP "Content-Length: 9223372036854775808\r\n\r\n"),
     .faults = F(LENGTH), .head = true},
    {"length huge", IN(RESP "Content-Length: 99999999999999999999999999\r\n\r\n"),
     .faults = F(LENGTH), .head = true},
    {"length 2^64", IN(RESP "Content-Length: 18446744073709551616\r\n\r\n"), .faults = F(LENGTH),
     .head = true},
    {"length empty", IN(RESP "Content-Length:\r\n\r\n"), .faults = F(LENGTH), .head = true},
    {"length empty element", IN(RESP "Content-Length: 5,\r\n\r\n"), .faults = F(LENGTH),
     .head = true},
    {"length negative", IN(RESP "Content-Length: -1\r\n\r\n"), .faults = F(LENGTH), .head = true},
    {"length plus sign", IN(RESP "Content-Length: +5\r\n\r\n"), .faults = F(LENGTH), .head = true},
    {"length inner space", IN(RESP "Content-Length: 5 5\r\n\r\n"), .faults = F(LENGTH),
     .head = true},
    {"length hex", IN(RESP "Content-Length: 0x5\r\n\r\n"), .faults = F(LENGTH), .head = true},
    {"length bad and different", IN(RESP "Content-Length: 1, 2, x\r\n\r\n"), .faults = F(LENGTH),
     .head = true},
    {"lengths differ in list", IN(RESP "Content-Length: 5,6\r\n\r\n"), .faults = F(LENGTHS_DIFFER),
     .head = true},
    {"lengths differ in fields", IN(RESP "Content-Length: 5\r\nContent-Length: 6\r\n\r\n"),
     .faults = F(LENGTHS_DIFFER), .head = true},
    {"close body", IN(RESP "A: b\r\n\r\nall the rest\r\n"), OK200, .body = "all the rest\r\n",
     CLOSE_BODY},
    {"body cut", IN(RESP "Content-Length: 5\r\n\r\nhell"), .cut = true, OK200,
     .kind = REF_BODY_LENGTH, .length = 5, .keep = true},

    /* ---- rule I: keep_alive ---- */
    {"1.1 close", IN(RESP "Content-Length: 0\r\nConnection: close\r\n\r\n"), OK200,
     .kind = REF_BODY_LENGTH, .keep = false, .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"1.1 close in list", IN(RESP "Content-Length: 0\r\nConnection: Keep-Alive ,\tCLOSE\r\n\r\n"),
     OK200, .kind = REF_BODY_LENGTH, .keep = false, .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"1.1 close in second field",
     IN(RESP "Connection: foo\r\nContent-Length: 0\r\nconnection:  Close \r\n\r\n"), OK200,
     .kind = REF_BODY_LENGTH, .keep = false, .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"1.1 closed is not close", IN(RESP "Content-Length: 0\r\nConnection: closed\r\n\r\n"), OK200,
     .kind = REF_BODY_LENGTH, .keep = true, .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"1.0 keep-alive",
     IN("HTTP/1.0 200 OK\r\nContent-Length: 0\r\nConnection: Keep-Alive\r\n"
        "\r\n"),
     .head = true, .status = 200, .minor = 0, .kind = REF_BODY_LENGTH, .keep = true,
     .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"1.0 default", IN("HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n"), .head = true, .status = 200,
     .minor = 0, .kind = REF_BODY_LENGTH, .keep = false, .proof = REF_PROOF_LENGTH,
     .consumed = ALL},
    {"1.0 keep-alive and close",
     IN("HTTP/1.0 200 OK\r\nContent-Length: 0\r\nConnection: keep-alive, close\r\n\r\n"),
     .head = true, .status = 200, .minor = 0, .kind = REF_BODY_LENGTH, .keep = false,
     .proof = REF_PROOF_LENGTH, .consumed = ALL},
    {"close body never keeps alive", IN("HTTP/1.0 200 OK\r\nConnection: keep-alive\r\n\r\n"),
     .head = true, .status = 200, .minor = 0, CLOSE_BODY, .keep = false},

    /* ---- rule J: chunked ---- */
    {"chunked basic", IN(CH "5\r\nhello\r\n6;ext=1\r\n world\r\n0\r\nX-T: v\r\n\r\nNEXT"),
     LAST_CHUNK, .fields = "Transfer-Encoding:chunked\n", .body = "hello world",
     .trailers = "X-T:v\n", .consumed = 87},
    {"chunk hex upper", IN(CH "A\r\n0123456789\r\n0\r\n\r\n"), LAST_CHUNK, .body = "0123456789",
     .consumed = ALL},
    {"chunk hex lower", IN(CH "b\r\n0123456789a\r\n0\r\n\r\n"), LAST_CHUNK, .body = "0123456789a",
     .consumed = ALL},
    {"chunk 16 digits", IN(CH "000000000000000a\r\n0123456789\r\n0000000000000000\r\n\r\n"),
     LAST_CHUNK, .body = "0123456789", .consumed = ALL},
    {"chunk 17 digits", IN(CH "0000000000000000a\r\n0123456789\r\n0\r\n\r\n"),
     .faults = F(CHUNK_SIZE), .head = true},
    {"chunk 17 zeros", IN(CH "00000000000000000\r\n\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk size max", IN(CH "7fffffffffffffff\r\nabc"), .cut = true, CHUNKED},
    {"chunk size max plus one", IN(CH "8000000000000000\r\nabc"), .faults = F(CHUNK_SIZE),
     .head = true},
    {"chunk size all f", IN(CH "FFFFFFFFFFFFFFFF\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk size 0x3", IN(CH "0x3\r\nabc\r\n0\r\n\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk size zz", IN(CH "zz\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk size -3", IN(CH "-3\r\nabc\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk no digits before ext", IN(CH ";x\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk no digits before cr", IN(CH "\r\n0\r\n\r\n"), .faults = F(CHUNK_SIZE), .head = true},
    {"chunk lf after digits", IN(CH "5\nhello\r\n0\r\n\r\n"), .faults = F(CHUNK_LINE),
     .head = true},
    {"chunk space then cr", IN(CH "5 \r\nhello\r\n"), .faults = F(CHUNK_LINE), .head = true},
    {"chunk space then byte", IN(CH "5 x\r\nhello\r\n"), .faults = F(CHUNK_LINE), .head = true},
    {"chunk cr without lf", IN(CH "5\rXhello"), .faults = F(CHUNK_LINE), .head = true},
    {"chunk ext lf without cr", IN(CH "5;ext\nhello\r\n"), .faults = F(CHUNK_LINE), .head = true},
    {"chunk ext cr without lf", IN(CH "5;a\rb\r\nhello\r\n"), .faults = F(CHUNK_LINE),
     .head = true},
    {"chunk ext after blanks", IN(CH "5 \t ;ext \x01\x7f;\r\nhello\r\n0;last\r\n\r\n"), LAST_CHUNK,
     .body = "hello", .consumed = ALL},
    {"chunk end wrong byte", IN(CH "5\r\nhelloX\r\n0\r\n\r\n"), .faults = F(CHUNK_END),
     .head = true},
    {"chunk end cr without lf", IN(CH "5\r\nhello\rX"), .faults = F(CHUNK_END), .head = true},
    {"chunk end bare lf", IN(CH "5\r\nhello\n0\r\n\r\n"), .faults = F(CHUNK_END), .head = true},
    {"chunk stops at first fault", IN(CH "1\r\naXX\r\nzz\r\n5\nq"), .faults = F(CHUNK_END),
     .head = true},
    {"chunked cut: nothing", IN(CH), .cut = true, CHUNKED},
    {"chunked cut: digits", IN(CH "5"), .cut = true, CHUNKED},
    {"chunked cut: cr", IN(CH "5\r"), .cut = true, CHUNKED},
    {"chunked cut: ext", IN(CH "5;ex"), .cut = true, CHUNKED},
    {"chunked cut: blanks", IN(CH "5 \t"), .cut = true, CHUNKED},
    {"chunked cut: data", IN(CH "5\r\nhel"), .cut = true, CHUNKED},
    {"chunked cut: before data end", IN(CH "5\r\nhello"), .cut = true, CHUNKED},
    {"chunked cut: in data end", IN(CH "5\r\nhello\r"), .cut = true, CHUNKED},
    {"chunked cut: after chunk", IN(CH "5\r\nhello\r\n"), .cut = true, CHUNKED},
    {"chunked cut: no trailer end", IN(CH "0\r\n"), .cut = true, CHUNKED},
    {"chunked cut: trailer end cr", IN(CH "0\r\n\r"), .cut = true, CHUNKED},
    {"chunked cut: in trailers", IN(CH "0\r\nT: v\r\n"), .cut = true, CHUNKED},
    {"chunked cut: bad trailer line not reported", IN(CH "0\r\nbad\r\n"), .cut = true, CHUNKED},
    {"trailer bare lf and continuation", IN(CH "0\r\nT: a\n b\r\nU:\n\nrest"), LAST_CHUNK,
     .fields = "Transfer-Encoding:chunked\n", .trailers = "T:a b\nU:\n", .consumed = 63},
    {"trailer block ends at once", IN(CH "0\r\n\nT: v\r\n\r\n"), LAST_CHUNK, .consumed = 51},
    {"trailer no colon", IN(CH "0\r\nbad\r\n\r\n"), .faults = F(FIELD_LINE), .head = true},
    {"trailer continuation first", IN(CH "0\r\n cont\r\n\r\n"), .faults = F(FIELD_LINE),
     .head = true},
    {"trailer bad byte", IN(CH "0\r\nT: \x01\r\n\r\n"), .faults = F(FIELD_BYTE), .head = true},
    {"trailer bare cr", IN(CH "0\r\nT: a\rb\r\n\r\n"), .faults = F(BARE_CR), .maybe = F(FIELD_BYTE),
     .head = true},
    {"trailer incomplete bare cr", IN(CH "0\r\nT: a\rb"), .faults = F(BARE_CR), .head = true},
};

static void run(const struct test *t)
{
    struct ref_message m;
    const uint8_t *input = (const uint8_t *)t->input;
    begin(t->name);
    if (t->request) {
        ref_parse_request(input, t->input_length, &m);
    }
    else {
        ref_parse_response(input, t->input_length, t->asked, &m);
    }
    check_faults(&m, t->faults, t->maybe, t->cut);
    CHECK(m.head_ok == t->head);
    if (t->head && t->faults == 0 && m.head_ok) {
        CHECK(m.status == t->status);
        CHECK(m.minor == t->minor);
        CHECK(t->reason == NULL || bytes_are(&m.reason, t->reason));
        CHECK(t->method == NULL || bytes_are(&m.method, t->method));
        CHECK(t->target == NULL || bytes_are(&m.target, t->target));
        CHECK(t->fields == NULL || pairs_are(m.fields, m.field_count, t->fields));
        CHECK(m.body_kind == t->kind);
        CHECK(t->kind != REF_BODY_LENGTH || m.length == t->length);
        CHECK(m.interim == t->interim);
        CHECK(m.switching == t->switching);
        CHECK(m.keep_alive == t->keep);
    }
    if (t->faults == 0 && !t->cut && m.faults == 0 && !m.cut) {
        CHECK(bytes_are(&m.body, t->body == NULL ? "" : t->body));
        CHECK(pairs_are(m.trailers, m.trailer_count, t->trailers == NULL ? "" : t->trailers));
        CHECK(m.proof == t->proof);
        CHECK(m.consumed == (t->consumed == ALL ? t->input_length : t->consumed));
    }
    finish(&m);
}

/* ---- large inputs, built in memory ---- */

struct buffer {
    uint8_t *data;
    size_t length, room;
};

static void put_fill(struct buffer *b, char c, size_t count)
{
    if (b->length + count > b->room) {
        b->room = (b->length + count) * 2;
        b->data = realloc(b->data, b->room);
        if (b->data == NULL) {
            abort();
        }
    }
    memset(b->data + b->length, c, count);
    b->length += count;
}

static void put(struct buffer *b, const char *text)
{
    size_t length = strlen(text);
    put_fill(b, ' ', length);
    memcpy(b->data + b->length - length, text, length);
}

/* Appends count times the 5 bytes "A:b\r\n". */
static void put_small_fields(struct buffer *b, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        put(b, "A:b\r\n");
    }
}

/* Appends good field lines that take exactly "bytes" bytes; no line is over 1003 bytes. */
static void put_field_bytes(struct buffer *b, size_t bytes)
{
    size_t lines = bytes / 1000, last = bytes % 1000;
    if (last != 0 && last < 4) {
        lines--;
        last += 1000;
    }
    for (size_t i = 0; i < lines; i++) {
        put(b, "A:");
        put_fill(b, 'x', 996);
        put(b, "\r\n");
    }
    if (last != 0) {
        put(b, "B:");
        put_fill(b, 'x', last - 4);
        put(b, "\r\n");
    }
}

/* Runs a response (or request) case on a buffer and checks only faults and cut. */
static struct ref_message start(const char *name, bool request, const struct buffer *b,
                                size_t length, uint32_t faults, bool cut)
{
    struct ref_message m;
    begin(name);
    if (request) {
        ref_parse_request(b->data, length, &m);
    }
    else {
        ref_parse_response(b->data, length, REF_ASKED_OTHER, &m);
    }
    check_faults(&m, faults, 0, cut);
    return m;
}

static void simple(const char *name, const struct buffer *b, size_t length, uint32_t faults,
                   bool cut)
{
    struct ref_message m = start(name, false, b, length, faults, cut);
    finish(&m);
}

static void line_size_cases(void)
{
    struct buffer b = {NULL, 0, 0};
    struct ref_message m;

    /* field line "A:" + 65534 x: content of exactly 65536 bytes */
    put(&b, RESP "A:");
    put_fill(&b, 'x', LINE_LIMIT - 2);
    simple("unfinished line of 65536", &b, b.length, 0, true);
    put(&b, "\r");
    simple("unfinished line of 65536 and cr", &b, b.length, 0, true);
    put(&b, "\n\r\n");
    m = start("field line of 65536", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.field_count == 1 && m.fields[0].value.length == LINE_LIMIT - 2);
    CHECK(m.body_kind == REF_BODY_CLOSE && m.consumed == b.length);
    finish(&m);

    /* one byte more */
    b.length = 0;
    put(&b, RESP "A:");
    put_fill(&b, 'x', LINE_LIMIT - 1);
    simple("unfinished line of 65537", &b, b.length, F(LINE_SIZE), false);
    put(&b, "\r\n\r\n");
    simple("field line of 65537", &b, b.length, F(LINE_SIZE), false);

    /* start line "HTTP/1.1 200 " + reason */
    b.length = 0;
    put(&b, "HTTP/1.1 200 ");
    put_fill(&b, 'r', LINE_LIMIT - 13);
    put(&b, "\r\n\r\n");
    m = start("start line of 65536", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.status == 200 && m.reason.length == LINE_LIMIT - 13);
    finish(&m);
    b.length = 0;
    put(&b, "HTTP/1.1 200 ");
    put_fill(&b, 'r', LINE_LIMIT - 12);
    put(&b, "\r\n\r\n");
    simple("start line of 65537", &b, b.length, F(LINE_SIZE), false);

    /* continuation line " " + x... */
    b.length = 0;
    put(&b, RESP "A: b\r\n ");
    put_fill(&b, 'x', LINE_LIMIT - 1);
    put(&b, "\r\n\r\n");
    m = start("continuation line of 65536", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.field_count == 1 && m.fields[0].value.length == LINE_LIMIT + 1);
    finish(&m);
    b.length = 0;
    put(&b, RESP "A: b\r\n ");
    put_fill(&b, 'x', LINE_LIMIT);
    put(&b, "\r\n\r\n");
    simple("continuation line of 65537", &b, b.length, F(LINE_SIZE), false);

    /* request line "GET /" + x... + " HTTP/1.1" */
    b.length = 0;
    put(&b, "GET /");
    put_fill(&b, 'x', LINE_LIMIT - 14);
    put(&b, " HTTP/1.1\r\n\r\n");
    m = start("request line of 65536", true, &b, b.length, 0, false);
    CHECK(m.head_ok && m.target.length == LINE_LIMIT - 13 && m.consumed == b.length);
    finish(&m);
    b.length = 0;
    put(&b, "GET /");
    put_fill(&b, 'x', LINE_LIMIT - 13);
    put(&b, " HTTP/1.1\r\n\r\n");
    m = start("request line of 65537", true, &b, b.length, F(LINE_SIZE), false);
    finish(&m);

    /* trailer line "T:" + x... */
    b.length = 0;
    put(&b, CH "0\r\nT:");
    put_fill(&b, 'x', LINE_LIMIT - 2);
    put(&b, "\r\n\r\n");
    m = start("trailer line of 65536", false, &b, b.length, 0, false);
    CHECK(m.trailer_count == 1 && m.trailers[0].value.length == LINE_LIMIT - 2);
    CHECK(m.consumed == b.length && m.proof == REF_PROOF_LAST_CHUNK);
    finish(&m);
    b.length = 0;
    put(&b, CH "0\r\nT:");
    put_fill(&b, 'x', LINE_LIMIT - 1);
    put(&b, "\r\n\r\n");
    simple("trailer line of 65537", &b, b.length, F(LINE_SIZE), false);
    free(b.data);
}

static void field_count_cases(void)
{
    struct buffer b = {NULL, 0, 0};
    struct ref_message m;

    put(&b, RESP);
    put_small_fields(&b, 2000);
    simple("2000 fields unfinished", &b, b.length, 0, true);
    put(&b, "\r");
    simple("2000 fields and cr", &b, b.length, 0, true);
    put(&b, "\n");
    m = start("2000 fields", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.field_count == 2000 && m.consumed == 17 + 2000 * 5 + 2);
    finish(&m);

    b.length = 17 + 2000 * 5;
    put(&b, "X");
    simple("2001st field line starts", &b, b.length, F(FIELD_COUNT), false);
    b.length = 17 + 2000 * 5;
    put(&b, " ");
    simple("2000 fields and a continuation start", &b, b.length, 0, true);
    put(&b, "c\r\n\td\r\n\r\n");
    m = start("2000 fields and continuation lines", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.field_count == 2000);
    CHECK(m.field_count == 2000 && bytes_are(&m.fields[1999].value, "b c d"));
    finish(&m);

    b.length = 17 + 2000 * 5;
    put(&b, "A:b\r\n\r\n");
    simple("2001 fields", &b, b.length, F(FIELD_COUNT), false);

    b.length = 0;
    put(&b, "GET / HTTP/1.1\r\n");
    put_small_fields(&b, 2001);
    put(&b, "\r\n");
    m = start("2001 fields request", true, &b, b.length, F(FIELD_COUNT), false);
    finish(&m);

    /* trailers: the count starts again */
    b.length = 0;
    put(&b, CH "0\r\n");
    put_small_fields(&b, 2000);
    put(&b, "\r\n");
    m = start("2000 trailers", false, &b, b.length, 0, false);
    CHECK(m.field_count == 1 && m.trailer_count == 2000 && m.consumed == b.length);
    finish(&m);
    b.length -= 2;
    put(&b, "A");
    simple("2001st trailer line starts", &b, b.length, F(FIELD_COUNT), false);
    put(&b, ":b\r\n\r\n");
    simple("2001 trailers", &b, b.length, F(FIELD_COUNT), false);
    free(b.data);
}

static void head_size_cases(void)
{
    struct buffer b = {NULL, 0, 0};
    struct ref_message m;

    /* head of exactly 1048576 bytes: 17 + fields + 2 */
    put(&b, RESP);
    put_field_bytes(&b, HEAD_LIMIT - 19);
    put(&b, "\r\nzz");
    m = start("head of 1048576", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.body_kind == REF_BODY_CLOSE && bytes_are(&m.body, "zz"));
    CHECK(m.consumed == HEAD_LIMIT + 2);
    finish(&m);
    simple("head of 1048576 without last lf", &b, HEAD_LIMIT - 1, 0, true);

    /* one byte more: 1048577 bytes */
    b.length = 0;
    put(&b, RESP);
    put_field_bytes(&b, HEAD_LIMIT - 18);
    put(&b, "\r\n");
    simple("head of 1048577", &b, b.length, F(HEAD_SIZE), false);
    simple("1048576 bytes without head end", &b, HEAD_LIMIT, F(HEAD_SIZE), false);
    simple("1048575 bytes without head end", &b, HEAD_LIMIT - 1, 0, true);

    /* leading empty lines count */
    b.length = 0;
    put(&b, "\r\n" RESP);
    put_field_bytes(&b, HEAD_LIMIT - 21);
    put(&b, "\r\n");
    m = start("head of 1048576 with leading empty line", false, &b, b.length, 0, false);
    CHECK(m.head_ok && m.consumed == HEAD_LIMIT);
    finish(&m);
    b.length = 0;
    put(&b, "\r\n" RESP);
    put_field_bytes(&b, HEAD_LIMIT - 20);
    put(&b, "\r\n");
    simple("head of 1048577 with leading empty line", &b, b.length, F(HEAD_SIZE), false);

    /* request: "GET / HTTP/1.1\r\n" is 16 bytes */
    b.length = 0;
    put(&b, "GET / HTTP/1.1\r\n");
    put_field_bytes(&b, HEAD_LIMIT - 18);
    put(&b, "\r\n");
    m = start("request head of 1048576", true, &b, b.length, 0, false);
    CHECK(m.head_ok && m.consumed == HEAD_LIMIT && m.proof == REF_PROOF_NO_BODY);
    finish(&m);
    b.length = 0;
    put(&b, "GET / HTTP/1.1\r\n");
    put_field_bytes(&b, HEAD_LIMIT - 17);
    put(&b, "\r\n");
    m = start("request head of 1048577", true, &b, b.length, F(HEAD_SIZE), false);
    finish(&m);

    /* trailer block, measured from its first byte (50 bytes come before it) */
    b.length = 0;
    put(&b, CH "0\r\n");
    put_field_bytes(&b, HEAD_LIMIT - 2);
    put(&b, "\r\n");
    m = start("trailer block of 1048576", false, &b, b.length, 0, false);
    CHECK(m.proof == REF_PROOF_LAST_CHUNK && m.consumed == 50 + HEAD_LIMIT);
    finish(&m);
    b.length = 0;
    put(&b, CH "0\r\n");
    put_field_bytes(&b, HEAD_LIMIT - 1);
    put(&b, "\r\n");
    simple("trailer block of 1048577", &b, b.length, F(HEAD_SIZE), false);
    simple("trailer block 1048576 bytes without end", &b, 50 + HEAD_LIMIT, F(HEAD_SIZE), false);
    simple("trailer block 1048575 bytes without end", &b, 50 + HEAD_LIMIT - 1, 0, true);
    free(b.data);
}

static void chunk_line_cases(void)
{
    struct buffer b = {NULL, 0, 0};
    struct ref_message m;

    /* "5;" + 4094 x: content of exactly 4096 bytes */
    put(&b, CH "5;");
    put_fill(&b, 'x', 4094);
    simple("unfinished chunk line of 4096", &b, b.length, 0, true);
    put(&b, "\r\nhello\r\n0\r\n\r\n");
    m = start("chunk line of 4096", false, &b, b.length, 0, false);
    CHECK(bytes_are(&m.body, "hello") && m.consumed == b.length);
    finish(&m);

    b.length = 0;
    put(&b, CH "5;");
    put_fill(&b, 'x', 4095);
    simple("unfinished chunk line of 4097", &b, b.length, F(CHUNK_LINE), false);
    put(&b, "\r\nhello\r\n0\r\n\r\n");
    simple("chunk line of 4097", &b, b.length, F(CHUNK_LINE), false);

    /* blanks count too: "5" + 4095 SP + ";" is 4097 bytes */
    b.length = 0;
    put(&b, CH "5");
    put_fill(&b, ' ', 4095);
    put(&b, ";\r\nhello\r\n0\r\n\r\n");
    simple("chunk line of 4097 with blanks", &b, b.length, F(CHUNK_LINE), false);
    free(b.data);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        run(&tests[i]);
    }
    line_size_cases();
    field_count_cases();
    head_size_cases();
    chunk_line_cases();
    printf("reference: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
