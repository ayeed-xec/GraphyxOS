/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Random messages through both parsers.
 *   check ROUNDS SEED          compare ROUNDS messages
 *   check --seeds DIR COUNT    write COUNT messages as fuzzer seeds
 * A message is put together from pieces that are right, nearly right and
 * wrong, and then sometimes damaged.
 */

#include "compare.h"

static uint64_t state;

static uint32_t draw(uint32_t below)
{
    /* splitmix64 */
    uint64_t z = (state += 0x9e3779b97f4a7c15u);

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return (uint32_t)((z ^ (z >> 31)) >> 32) % below;
}

static uint8_t input[65536];
static size_t length;

static void add(const void *bytes, size_t n)
{
    if (n > sizeof input - length)
        n = sizeof input - length;
    memcpy(input + length, bytes, n);
    length += n;
}

static void add_text(const char *text)
{
    add(text, strlen(text));
}

#define PICK(list) (list)[draw(sizeof(list) / sizeof(list)[0])]

static void add_line_end(void)
{
    add_text(draw(40) == 0 ? "\n" : "\r\n");
}

static void add_field(bool wrong)
{
    static const char *const good[] = {
        "X: 1",
        "Server: a b",
        "x-empty:",
        "Connection: close",
        "Connection: keep-alive",
        "connection: x, Close",
        "Connection: upgrade",
        "Set-Cookie: a=b; path=/",
        "X:\t tab \t",
        "Via: 1.1 \xe9",
        "X: a\r\n b",
        "X:\r\n\tb\r\n \r\n c",
        "!#$%&'*+-.^_`|~: t",
    };
    static const char *const bad[] = {
        "nocolon", "Name : 1", ": 1",     "A(B: 1", "X: \x01",
        "X: \x7f", " fold",    "X: a\rb", "\tX: 1", "X\xe9: 1",
    };

    add_text(wrong ? PICK(bad) : PICK(good));
    add_line_end();
}

static void add_body_bytes(uint32_t n)
{
    static const uint8_t bytes[] = "abc\r\n0;: \xff";

    for (uint32_t i = 0; i < n; i++)
        add(&bytes[draw(sizeof bytes)], 1);
}

static void add_message(unsigned kind)
{
    static const char *const status[] = {
        "HTTP/1.1 200 OK", "HTTP/1.1 200 OK",  "HTTP/1.0 200 OK",  "HTTP/1.1 404 Not Found",
        "HTTP/1.1 204 No", "HTTP/1.1 304 No",  "HTTP/1.1 100 Go",  "HTTP/1.1 101 Switch",
        "HTTP/1.1 200",    "HTTP/1.1  201  x", "HTTP/1.9 200 \tx", "HTTP/1.1 999 ",
    };
    static const char *const bad_status[] = {
        "HTTP/2.0 200 OK", "HTTP/1.1 20 OK", "HTTP/1.1 2000", "HTTP/1.1 099 x", "http/1.1 200 OK",
        "HTTP/1.1 200OK",  "HTTP/1.1",       "HTT",           "ICY 200 OK",     "HTTP/1.1 200 \x02",
    };
    static const char *const request[] = {
        "GET / HTTP/1.1",       "POST /a?b=c HTTP/1.1",
        "OPTIONS * HTTP/1.0",   "M-SEARCH http://h/ HTTP/1.1",
        "CONNECT h:1 HTTP/1.1",
    };
    static const char *const bad_request[] = {
        "GET  / HTTP/1.1", "GET /",          "GET / HTTP/1.1 ",
        "G@T / HTTP/1.1",  "GET / HTTP/3.1", " / HTTP/1.1",
    };
    static const char *const lengths[] = {
        "5",
        "5",
        "0",
        "05",
        "5, 5",
        "5,6",
        "",
        "-1",
        "+5",
        "5x",
        "9223372036854775807",
        "9223372036854775808",
        "99999999999999999999999",
        ",",
        "5,",
    };
    static const char *const codings[] = {
        "chunked",          "chunked",  "Chunked", "gzip, chunked",
        "chunked, chunked", "identity", "",        "chunked ;x",
    };
    static const char *const sizes[] = {
        "0x1", "",   "g",  "00000000000000001", "8000000000000000", "7fffffffffffffff",
        "-1",  " 1", "1 ",
    };
    static const char *const extensions[] = {";a",  " ;a=b",   ";a=\"\r\"",
                                             ";\n", "\t; x;y", ";\x01\xff"};
    bool chunked = false;
    uint32_t n;
    char text[64];

    for (n = draw(8); n > 6; n--)
        add_line_end();
    if (kind == 3)
        add_text(draw(12) == 0 ? PICK(bad_request) : PICK(request));
    else
        add_text(draw(12) == 0 ? PICK(bad_status) : PICK(status));
    add_line_end();
    for (n = draw(5); n > 0; n--)
        add_field(draw(40) == 0);
    for (n = draw(3); n > 0; n--) {
        if (draw(2) == 0) {
            add_text(draw(2) == 0 ? "Content-Length:" : "content-LENGTH: ");
            add_text(draw(3) == 0 ? PICK(lengths) : "5");
        }
        else {
            add_text("Transfer-Encoding: ");
            add_text(draw(5) == 0 ? PICK(codings) : "chunked");
            chunked = true;
        }
        add_line_end();
        if (draw(3) != 0)
            break;
    }
    if (draw(50) == 0) {
        for (n = draw(3000); n > 0; n--)
            add_text("N:v\r\n");
    }
    add_line_end();
    if (!chunked) {
        add_body_bytes(draw(12));
        return;
    }
    for (n = draw(4); n > 0; n--) {
        uint32_t size = 1 + draw(40);

        if (draw(25) == 0)
            add_text(PICK(sizes));
        snprintf(text, sizeof text, draw(2) ? "%x" : "%04X", size);
        add_text(text);
        if (draw(5) == 0)
            add_text(PICK(extensions));
        if (draw(100) == 0) {
            add_text(";");
            for (uint32_t i = 4080 + draw(40); i > 0; i--)
                add_text("e");
        }
        add_text(draw(60) == 0 ? "\n" : "\r\n");
        add_body_bytes(draw(40) == 0 ? size + 1 : size);
        add_text(draw(60) == 0 ? "\r" : "\r\n");
    }
    add_text("0\r\n");
    for (n = draw(3); n > 0; n--)
        add_field(draw(20) == 0);
    if (draw(20) != 0)
        add_line_end();
    if (draw(3) == 0)
        add_body_bytes(draw(9));
}

static void damage(void)
{
    static const uint8_t bytes[] = {0, '\r', '\n', ' ', '\t', ':', ',', ';', '0', 0x7f, 0xff, 'H'};
    size_t at;

    if (length == 0)
        return;
    at = draw((uint32_t)length);
    switch (draw(4)) {
    case 0:
        input[at] = PICK(bytes);
        break;
    case 1:
        memmove(input + at, input + at + 1, length - at - 1);
        length--;
        break;
    case 2:
        if (length < sizeof input) {
            memmove(input + at + 1, input + at, length - at);
            input[at] = PICK(bytes);
            length++;
        }
        break;
    default:
        length = at;
        break;
    }
}

int main(int argc, char **argv)
{
    unsigned long rounds, done, accepted = 0, refused = 0, cut = 0;
    unsigned long failed = 0;

    if (argc == 4 && strcmp(argv[1], "--seeds") == 0) {
        rounds = strtoul(argv[3], NULL, 10);
        state = 7;
        for (unsigned long i = 0; i < rounds; i++) {
            char path[4096];
            uint8_t head[2] = {(uint8_t)(i % 4), (uint8_t)i};
            FILE *f;

            length = 0;
            add_message((unsigned)(i % 4));
            snprintf(path, sizeof path, "%s/seed-%05lu", argv[2], i);
            f = fopen(path, "wbx");
            if (!f || fwrite(head, 1, 2, f) != 2 || fwrite(input, 1, length, f) != length ||
                fclose(f) != 0) {
                perror(path);
                return 1;
            }
        }
        return 0;
    }

    rounds = argc > 1 ? strtoul(argv[1], NULL, 10) : 100000;
    state = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    for (done = 0; done < rounds && failed < 10; done++) {
        unsigned kind = draw(4);
        struct message m;

        length = 0;
        add_message(kind);
        while (draw(3) == 0)
            damage();
        if (!compare(input, length, kind, draw(UINT32_MAX))) {
            failed++;
            printf("  round %lu:", done);
            for (size_t k = 0; k < length && k < 400; k++)
                printf(" %02x", input[k]);
            printf("\n");
        }
        message_read(input, length, kind == 3, H1_ASKED_OTHER, piece_all, NULL, &m);
        if (m.result == H1_OK)
            accepted++;
        else if (m.result == H1_E_CUT)
            cut++;
        else
            refused++;
        message_free(&m);
    }
    printf("accepted %lu, refused %lu, cut %lu\n", accepted, refused, cut);
    /* A generator that makes only one kind of message proves nothing. */
    if (accepted < done / 10 || refused < done / 10 || cut < done / 50) {
        printf("the mix of messages is too narrow\n");
        failed++;
    }
    printf("cfnetwork_http1_diff: %lu rounds, %lu failed\n", rounds, failed);
    return failed != 0;
}
