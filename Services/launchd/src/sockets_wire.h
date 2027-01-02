/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What launchd and /usr/libexec/launchd_sockets say to each other over descriptor 3 of the
 * program. launchd sends one request and the program answers each entry of SOCKETS_MAKE
 * once, a socket that was made with its descriptor in the same message. SOCKETS_REMOVE has
 * no answer but the end of the program. Numbers have their most significant byte first.
 */

#ifndef LAUNCHD_SOCKETS_WIRE_H
#define LAUNCHD_SOCKETS_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sockets.h"

#define SOCKETS_PROGRAM "launchd_sockets"
#define SOCKETS_DESCRIPTOR 3

/* Each with its NUL. */
#define SOCKET_NODE_MAX 256u
#define SOCKET_SERVICE_MAX 64u
#define SOCKET_PATH_MAX 104u /* of sockaddr_un */

#define SOCKETS_HEADER_BYTES 8u
#define SOCKETS_ENTRY_BYTES 39u /* and the texts */
#define SOCKETS_REQUEST_MAX                                                                        \
    (SOCKETS_HEADER_BYTES + JOB_SOCKETS_MAX * (SOCKETS_ENTRY_BYTES + SOCKET_NODE_MAX +             \
                                               SOCKET_SERVICE_MAX + SOCKET_PATH_MAX))
#define SOCKETS_ANSWER_BYTES 28u

enum sockets_request_kind {
    SOCKETS_MAKE = 1,
    SOCKETS_REMOVE = 2, /* the path, when it still is the socket with device and inode */
};

/* Always one descriptor. SOCKET_ANY is only for one that connects. */
struct socket_entry {
    uint32_t id; /* comes back in the answer */
    enum socket_type type;
    enum socket_family family;
    int protocol;
    bool connects;
    const char *node; /* these three NULL when there is none */
    const char *service;
    const char *path;
    bool mode_set;
    uint32_t mode;
    bool owner_set;
    uint32_t owner;
    bool group_set;
    uint32_t group;
    uint64_t device; /* these two of SOCKETS_REMOVE */
    uint64_t inode;
};

struct sockets_request {
    enum sockets_request_kind kind;
    size_t count;
    struct socket_entry entries[JOB_SOCKETS_MAX];
    /* What the texts of a decoded one point to. */
    struct {
        char node[SOCKET_NODE_MAX];
        char service[SOCKET_SERVICE_MAX];
        char path[SOCKET_PATH_MAX];
    } texts[JOB_SOCKETS_MAX];
};

struct socket_answer {
    uint32_t id;
    int error;       /* 0, or an errno value; EAFNOSUPPORT: there is no address of that family */
    uint64_t device; /* these two of a path that was made */
    uint64_t inode;
};

/* How many bytes the request takes, or 0 when an entry or their number is not allowed. */
size_t sockets_request_size(const struct socket_entry *entries, size_t count);
/* bytes has room for that many. */
void sockets_request_encode(enum sockets_request_kind kind, const struct socket_entry *entries,
                            size_t count, unsigned char *bytes);
/* The length of the whole request from its first SOCKETS_HEADER_BYTES, or 0. */
size_t sockets_request_length(const unsigned char *header);
bool sockets_request_decode(const unsigned char *bytes, size_t length,
                            struct sockets_request *request);

void socket_answer_encode(const struct socket_answer *answer, unsigned char *bytes);
bool socket_answer_decode(const unsigned char *bytes, struct socket_answer *answer);

#endif
