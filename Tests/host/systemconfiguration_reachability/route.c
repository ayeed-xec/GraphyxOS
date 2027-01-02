/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * reach_answer_read on messages written here byte by byte from struct rt_msghdr of the pinned
 * xnu (bsd/net/route.h), on every shortened copy of them, and on changed ones. Each message
 * sits in a block of exactly its size, so that ASan sees a read past its end.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "reachability_route.h"

static unsigned checks;
static int failures;

#define CHECK(what)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(what)) {                                                                             \
            printf("route.c:%d: %s\n", __LINE__, #what);                                           \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void put16(uint8_t *at, uint16_t value)
{
    memcpy(at, &value, 2);
}

static void put32(uint8_t *at, uint32_t value)
{
    memcpy(at, &value, 4);
}

/* A message with the header's fields and sockaddr_in addresses (16 bytes) for each bit. */
static uint8_t *message(uint32_t flags, uint32_t addresses, int error, size_t *length)
{
    size_t size = 92;
    unsigned kind;
    uint8_t *bytes;

    for (kind = 0; kind < 8; kind++) {
        if (addresses & (1u << kind)) {
            size += 16;
        }
    }
    bytes = calloc(1, size);
    if (bytes == NULL) {
        abort();
    }
    put16(bytes, (uint16_t)size); /* rtm_msglen */
    bytes[2] = 5;                 /* rtm_version */
    bytes[3] = 4;                 /* rtm_type: RTM_GET */
    put16(bytes + 4, 7);          /* rtm_index */
    put32(bytes + 8, flags);      /* rtm_flags */
    put32(bytes + 12, addresses); /* rtm_addrs */
    put32(bytes + 16, 321);       /* rtm_pid */
    put32(bytes + 20, 99);        /* rtm_seq */
    put32(bytes + 24, (uint32_t)error);
    size = 92;
    for (kind = 0; kind < 8; kind++) {
        if (addresses & (1u << kind)) {
            bytes[size] = 16;    /* sa_len */
            bytes[size + 1] = 2; /* sa_family: AF_INET */
            size += 16;
        }
    }
    *length = size;
    return bytes;
}

/* The same bytes in a block of their own size. */
static int read_exact(const uint8_t *bytes, size_t length, struct reach_answer *answer)
{
    uint8_t *copy = malloc(length ? length : 1);
    int result;

    if (copy == NULL) {
        abort();
    }
    memcpy(copy, bytes, length);
    result = reach_answer_read(copy, length, answer);
    free(copy);
    return result;
}

int main(void)
{
    struct reach_answer answer;
    size_t length, cut;
    uint8_t *bytes;

    /* A route through a router: RTF_UP | RTF_GATEWAY, destination, gateway and netmask. */
    bytes = message(0x1 | 0x2, 0x1 | 0x2 | 0x4, 0, &length);
    CHECK(length == 92 + 48);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == (REACH_ROUTE_UP | REACH_ROUTE_GATEWAY));
    CHECK(answer.interface_index == 7);
    CHECK(answer.pid == 321);
    CHECK(answer.sequence == 99);
    CHECK(answer.error == 0);

    /* Every shorter copy is refused and leaves the answer alone. */
    for (cut = 0; cut < length; cut++) {
        struct reach_answer before;

        memset(&before, 0x5a, sizeof(before));
        answer = before;
        CHECK(read_exact(bytes, cut, &answer) == -1);
        CHECK(memcmp(&answer, &before, sizeof(before)) == 0);
    }

    /* A length that says less than a header, or more than there is. */
    put16(bytes, 91);
    CHECK(read_exact(bytes, length, &answer) == -1);
    put16(bytes, (uint16_t)(length + 1));
    CHECK(read_exact(bytes, length, &answer) == -1);
    put16(bytes, (uint16_t)length);

    /* Another version, another type. */
    bytes[2] = 4;
    CHECK(read_exact(bytes, length, &answer) == -1);
    bytes[2] = 5;
    bytes[3] = 1;
    CHECK(read_exact(bytes, length, &answer) == -1);
    bytes[3] = 4;

    /* An address that says it is longer than what is left, and an address bit past the last. */
    bytes[92 + 32] = 20;
    CHECK(read_exact(bytes, length, &answer) == -1);
    bytes[92 + 32] = 16;
    put32(bytes + 12, 0x107);
    CHECK(read_exact(bytes, length, &answer) == -1);
    /* One address more announced than sent. */
    put32(bytes + 12, 0xf);
    CHECK(read_exact(bytes, length, &answer) == -1);
    put32(bytes + 12, 0x7);
    CHECK(read_exact(bytes, length, &answer) == 0);

    /* An address of length zero takes four bytes. */
    bytes[92 + 32] = 0;
    put16(bytes, (uint16_t)(92 + 36));
    CHECK(read_exact(bytes, 92 + 36, &answer) == 0);
    CHECK(read_exact(bytes, 92 + 35, &answer) == -1);
    free(bytes);

    /* A route on the link, and a route for an address of this machine (RTF_LOCAL). */
    bytes = message(0x1, 0x1, 0, &length);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == REACH_ROUTE_UP);
    free(bytes);
    bytes = message(0x1 | 0x4 | 0x200000, 0x1, 0, &length);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == (REACH_ROUTE_UP | REACH_ROUTE_LOCAL));
    free(bytes);

    /* Routes that lead nowhere: down, RTF_REJECT, RTF_BLACKHOLE. */
    bytes = message(0x2, 0x1, 0, &length);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == REACH_ROUTE_GATEWAY);
    free(bytes);
    bytes = message(0x1 | 0x8, 0x1, 0, &length);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == 0);
    free(bytes);
    bytes = message(0x1 | 0x1000, 0x1, 0, &length);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.route_flags == 0);
    free(bytes);

    /* The kernel's refusal: no addresses, ESRCH (3) in rtm_errno. */
    bytes = message(0, 0, 3, &length);
    CHECK(length == 92);
    CHECK(read_exact(bytes, length, &answer) == 0);
    CHECK(answer.error == 3);
    CHECK(answer.route_flags == 0);
    free(bytes);

    /* Requests: one for each address family, read back by the reader of answers. */
    {
        uint8_t four[16] = {16, 2, 0, 0, 192, 0, 2, 1};
        uint8_t six[28] = {28, 30};
        uint8_t request[REACH_REQUEST_MAX + 1];
        size_t room;

        memset(request, 0xee, sizeof(request));
        CHECK(reach_request_write(request, sizeof(request) - 1, four, 16, 41) == 92 + 16);
        CHECK(request[0] == 108 && request[1] == 0 && request[2] == 5 && request[3] == 4);
        CHECK(memcmp(request + 92, four, 16) == 0);
        CHECK(request[92 + 16] == 0xee);
        CHECK(read_exact(request, 92 + 16, &answer) == 0);
        CHECK(answer.sequence == 41 && answer.pid == 0 && answer.error == 0);
        CHECK(answer.route_flags == REACH_ROUTE_UP);

        memset(request, 0xee, sizeof(request));
        CHECK(reach_request_write(request, sizeof(request) - 1, six, 28, -5) == 92 + 28);
        CHECK(request[REACH_REQUEST_MAX] == 0xee);
        CHECK(read_exact(request, 92 + 28, &answer) == 0);
        CHECK(answer.sequence == -5);

        /* Too little room, by every amount: nothing is written. */
        for (room = 0; room < 92 + 28; room++) {
            memset(request, 0xee, sizeof(request));
            CHECK(reach_request_write(request, room, six, 28, 1) == 0);
            CHECK(request[0] == 0xee && request[91] == 0xee);
        }

        /* Addresses that are neither: a wrong length byte, a wrong family, a wrong size. */
        four[0] = 15;
        CHECK(reach_request_write(request, sizeof(request), four, 16, 1) == 0);
        four[0] = 16;
        four[1] = 30;
        CHECK(reach_request_write(request, sizeof(request), four, 16, 1) == 0);
        six[1] = 2;
        CHECK(reach_request_write(request, sizeof(request), six, 28, 1) == 0);
        CHECK(reach_request_write(request, sizeof(request), four, 0, 1) == 0);
        CHECK(reach_request_write(request, sizeof(request), four, 1, 1) == 0);
    }

    if (failures) {
        printf("systemconfiguration_reachability: route: %d of %u checks failed\n", failures,
               checks);
        return 1;
    }
    printf("systemconfiguration_reachability: route: %u checks passed\n", checks);
    return 0;
}
