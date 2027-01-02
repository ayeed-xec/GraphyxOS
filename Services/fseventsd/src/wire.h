/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What FSEvents.framework and fseventsd say to each other, without the Mach header of a message:
 * the request for a stream, and a batch of events. The format is ours and both sides come with the
 * same system, so there is one version at a time. Kernel-free. Both readers trust nothing but the
 * length they are given.
 */

#ifndef FSEVENTSD_WIRE_H
#define FSEVENTSD_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIRE_VERSION 1
#define WIRE_PATHS_MAX 1024     /* of one stream */
#define WIRE_REQUEST_MAX 131072 /* bytes */
#define WIRE_BATCH_MAX 65536    /* bytes */
#define WIRE_PATH_BYTES 1024    /* MAXPATHLEN, with the 0 */

/* ---- the request ---- */

/* The paths follow one another, each with its 0. */
struct wire_request {
    uint32_t version;
    uint32_t create_flags; /* kFSEventStreamCreateFlag... */
    uint64_t since;        /* kFSEventStreamEventIdSinceNow is all ones */
    uint64_t latency;      /* microseconds */
    uint64_t session;      /* the client's number for it; each batch says it */
    uint32_t path_count;
    uint32_t path_bytes;
};
_Static_assert(sizeof(struct wire_request) == 40, "wire format");

/*
 * Checks a request and copies its head. *paths is the first path, in the message. Each path begins
 * with / and is shorter than MAXPATHLEN. Returns false for a request that is not exactly so.
 */
bool wire_read_request(const void *message, size_t length, struct wire_request *head,
                       const char **paths);

/* ---- a batch ---- */

struct wire_batch {
    uint32_t version;
    uint32_t count;
    uint64_t sequence; /* the client's answer names it */
    uint64_t session;  /* of the request */
};
_Static_assert(sizeof(struct wire_batch) == 24, "wire format");

/* An event in a batch; its path follows, with its 0, and zeros up to a multiple of 8. */
struct wire_event {
    uint64_t id;
    uint64_t ino;   /* 0: not known */
    uint32_t flags; /* kFSEventStreamEventFlag... */
    uint32_t path_bytes;
};
_Static_assert(sizeof(struct wire_event) == 24, "wire format");

/* A batch that is being made, in the form it is sent in. */
struct batch {
    unsigned char *bytes; /* WIRE_BATCH_MAX of them */
    size_t used;
    uint32_t count;
};

void batch_begin(struct batch *batch);
/* length: of the path without the 0, less than MAXPATHLEN. An empty batch has room for any. */
bool batch_fits(const struct batch *batch, size_t length);
/* Only what fits. */
void batch_add(struct batch *batch, const struct wire_event *event, const char *path,
               size_t length);
/* Writes the head. The bytes [0, used) are the message. */
void batch_finish(struct batch *batch, uint64_t session, uint64_t sequence);

struct batch_reader {
    const unsigned char *bytes;
    size_t left;
    uint32_t count; /* events that were not read yet */
};

/* Checks the whole batch first, so that a client gets all of its events or none. */
bool batch_open(struct batch_reader *reader, const void *message, size_t length,
                struct wire_batch *head);
/* False at the end. *path is in the message. */
bool batch_next(struct batch_reader *reader, struct wire_event *event, const char **path);

#endif
