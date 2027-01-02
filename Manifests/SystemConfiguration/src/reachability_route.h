/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reading the kernel's answer to a route request (RTM_GET on a PF_ROUTE socket) as bytes, so
 * that a host test can hand it any answer. The layout is struct rt_msghdr of the pinned xnu
 * (bsd/net/route.h): a header of 92 bytes, then one socket address for each bit of rtm_addrs,
 * each padded to a multiple of four bytes.
 */

#ifndef REACHABILITY_ROUTE_H
#define REACHABILITY_ROUTE_H

#include <stddef.h>
#include <stdint.h>

#include "reachability_core.h"

enum {
    REACH_MESSAGE_HEADER = 92,
    REACH_MESSAGE_VERSION = 5, /* RTM_VERSION */
    REACH_MESSAGE_GET = 4,     /* RTM_GET */
};

struct reach_answer {
    int error;                /* rtm_errno: 0, or why the kernel found no route */
    uint32_t route_flags;     /* REACH_ROUTE_* */
    uint16_t interface_index; /* rtm_index; 0 when the answer names none */
    int32_t sequence;         /* rtm_seq, to match the answer to its request */
    int32_t pid;              /* rtm_pid */
};

/*
 * 0 and *answer filled when message is a whole, well-formed RTM_GET message; -1 otherwise, with
 * *answer untouched. Nothing outside message[0..length) is read.
 */
__attribute__((visibility("hidden"))) int reach_answer_read(const uint8_t *message, size_t length,
                                                            struct reach_answer *answer);

/*
 * The request for the route to one address. address is a sockaddr_in (16 bytes, family 2) or a
 * sockaddr_in6 (28 bytes, family 30) in the target's layout, with its own length in its first
 * byte. Returns the size of the request written to out, or 0 when the address is neither or
 * room is too small; then out is untouched.
 */
enum { REACH_REQUEST_MAX = REACH_MESSAGE_HEADER + 28 };

__attribute__((visibility("hidden"))) size_t reach_request_write(uint8_t *out, size_t room,
                                                                 const uint8_t *address,
                                                                 size_t address_length,
                                                                 int32_t sequence);

/*
 * Waits on fd, a routing socket, for the answer to the request with this sequence number from
 * this process, and skips every other message. The wait ends after limit_ms milliseconds in all,
 * however many other messages arrive in that time. 0 with *answer filled; -1 with errno set, and
 * ETIMEDOUT when the time is up.
 */
__attribute__((visibility("hidden"))) int
reach_answer_wait(int fd, int32_t sequence, int32_t pid, int limit_ms, struct reach_answer *answer);

#endif
