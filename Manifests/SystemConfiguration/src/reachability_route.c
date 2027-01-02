/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "reachability_route.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* Flags of a route in the pinned xnu's bsd/net/route.h. */
enum {
    ROUTE_UP = 0x1,           /* RTF_UP */
    ROUTE_GATEWAY = 0x2,      /* RTF_GATEWAY */
    ROUTE_REJECT = 0x8,       /* RTF_REJECT */
    ROUTE_BLACKHOLE = 0x1000, /* RTF_BLACKHOLE */
    ROUTE_LOCAL = 0x200000,   /* RTF_LOCAL */
};

enum { ADDRESS_KINDS = 8 }; /* RTAX_MAX */

static uint16_t read16(const uint8_t *at)
{
    uint16_t value;

    memcpy(&value, at, sizeof(value));
    return value;
}

static int32_t read32(const uint8_t *at)
{
    int32_t value;

    memcpy(&value, at, sizeof(value));
    return value;
}

int reach_answer_read(const uint8_t *message, size_t length, struct reach_answer *answer)
{
    size_t said, at;
    uint32_t flags, addresses;
    unsigned kind;

    if (length < REACH_MESSAGE_HEADER) {
        return -1;
    }
    said = read16(message);
    if (said < REACH_MESSAGE_HEADER || said > length) {
        return -1;
    }
    if (message[2] != REACH_MESSAGE_VERSION || message[3] != REACH_MESSAGE_GET) {
        return -1;
    }
    flags = (uint32_t)read32(message + 8);
    addresses = (uint32_t)read32(message + 12);
    if (addresses >> ADDRESS_KINDS) {
        return -1;
    }

    /* Every address the header announces has to lie inside the message. */
    at = REACH_MESSAGE_HEADER;
    for (kind = 0; kind < ADDRESS_KINDS; kind++) {
        size_t size;

        if (!(addresses & (1u << kind))) {
            continue;
        }
        if (at >= said) {
            return -1;
        }
        size = message[at];
        size = size == 0 ? 4 : (size + 3) & ~(size_t)3;
        if (size > said - at) {
            return -1;
        }
        at += size;
    }

    answer->error = read32(message + 24);
    answer->interface_index = read16(message + 4);
    answer->pid = read32(message + 16);
    answer->sequence = read32(message + 20);
    answer->route_flags = 0;
    /* A route that refuses or drops packets does not lead anywhere. */
    if ((flags & ROUTE_UP) && !(flags & (ROUTE_REJECT | ROUTE_BLACKHOLE))) {
        answer->route_flags |= REACH_ROUTE_UP;
    }
    if (flags & ROUTE_GATEWAY) {
        answer->route_flags |= REACH_ROUTE_GATEWAY;
    }
    if (flags & ROUTE_LOCAL) {
        answer->route_flags |= REACH_ROUTE_LOCAL;
    }
    return 0;
}

size_t reach_request_write(uint8_t *out, size_t room, const uint8_t *address, size_t address_length,
                           int32_t sequence)
{
    enum { HOST = 0x4, DESTINATION = 0x1 }; /* RTF_HOST, RTA_DST */
    uint16_t size;
    int32_t field;

    if (address_length < 2 || address[0] != address_length) {
        return 0;
    }
    if (!(address_length == 16 && address[1] == 2) && !(address_length == 28 && address[1] == 30)) {
        return 0;
    }
    if (room < REACH_MESSAGE_HEADER + address_length) {
        return 0;
    }
    size = (uint16_t)(REACH_MESSAGE_HEADER + address_length);
    memset(out, 0, REACH_MESSAGE_HEADER);
    memcpy(out, &size, sizeof(size));
    out[2] = REACH_MESSAGE_VERSION;
    out[3] = REACH_MESSAGE_GET;
    field = ROUTE_UP | HOST;
    memcpy(out + 8, &field, sizeof(field));
    field = DESTINATION;
    memcpy(out + 12, &field, sizeof(field));
    memcpy(out + 20, &sequence, sizeof(sequence));
    memcpy(out + REACH_MESSAGE_HEADER, address, address_length);
    return size;
}

static int64_t now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int reach_answer_wait(int fd, int32_t sequence, int32_t pid, int limit_ms,
                      struct reach_answer *answer)
{
    uint8_t message[2048];
    struct reach_answer read_answer;
    int64_t end = now_ms() + limit_ms;

    for (;;) {
        struct pollfd wait = {.fd = fd, .events = POLLIN};
        int64_t left = end - now_ms();
        ssize_t got;
        int ready;

        if (left <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        ready = poll(&wait, 1, (int)left);
        if (ready == -1) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (ready == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        got = recv(fd, message, sizeof(message), MSG_DONTWAIT);
        if (got == -1) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return -1;
        }
        if (got == 0) {
            errno = ECONNRESET;
            return -1;
        }
        /* The socket also hears what others change; only the answer to this request counts. */
        if (reach_answer_read(message, (size_t)got, &read_answer) == 0 &&
            read_answer.sequence == sequence && read_answer.pid == pid) {
            *answer = read_answer;
            return 0;
        }
    }
}
