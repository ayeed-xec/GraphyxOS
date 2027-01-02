/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The wire format of libxpc (Docs/spec/libxpc.md, "Wire format") for control
 * requests and their replies: kernel-free, no allocation while reading, and
 * nothing trusted. A request is checked whole, once, before any of it is used.
 */

#ifndef LAUNCHD_CONTROL_WIRE_H
#define LAUNCHD_CONTROL_WIRE_H

#include "alloc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CONTROL_REQUEST_MAX (1024u * 1024u + 64u * 1024u)
#define CONTROL_REPLY_MAX (1024u * 1024u)
#define CONTROL_DEPTH_MAX 16
#define CONTROL_VALUES_MAX 8192

struct control_view {
    const unsigned char *body; /* the dictionary, inside the caller's bytes */
    size_t length;
    uint64_t message_id;
};

/*
 * 0; EPROTO: not a request of this format; EMSGSIZE: over a limit above. body and
 * message_id are set whenever the header is a request's: such a client gets an answer.
 */
int control_view_init(struct control_view *view, const unsigned char *bytes, size_t length);
/*
 * A value of the top dictionary: 0, ENOENT, or EINVAL when it has another type. Strings
 * hold no NUL and are copied with one; E2BIG when they do not fit. Of two equal keys the
 * request is refused by control_view_init.
 */
int control_get_string(const struct control_view *view, const char *key, char *out, size_t size);
int control_get_int64(const struct control_view *view, const char *key, int64_t *out);
int control_get_uint64(const struct control_view *view, const char *key, uint64_t *out);
int control_get_bool(const struct control_view *view, const char *key, bool *out);
int control_get_data(const struct control_view *view, const char *key, const unsigned char **bytes,
                     size_t *length);

/*
 * A dictionary of plain values in the top dictionary, as its own bytes inside the caller's,
 * for what launchd keeps and hands on without reading it. Plain is: dictionary, array, string,
 * int64, uint64, double, bool, data, date, uuid, null. 0; ENOENT; EINVAL when it is no
 * dictionary, holds another value (a port, a descriptor of a file, shared memory, a connection,
 * an endpoint), is more than depth containers deep, or has a key twice in one of its
 * dictionaries, at any depth; E2BIG when it is longer than cap, or than 65535 bytes.
 */
int control_get_plain(const struct control_view *view, const char *key, unsigned depth, size_t cap,
                      const unsigned char **bytes, size_t *length);
/* The same check for bytes that stand alone: what control_put_plain may be given. */
int control_check_plain(const unsigned char *bytes, size_t length, unsigned depth, size_t cap);

/*
 * Writes a reply. Errors stick: after the first failed allocation or one byte over the
 * limit nothing changes and control_writer_finish says so. key is NULL in an array.
 */
struct control_writer {
    struct alloc mem;
    unsigned char *bytes;
    size_t length;
    size_t capacity;
    int error;
    unsigned depth;
    size_t counts[CONTROL_DEPTH_MAX]; /* where each open container has its count */
};

struct control_mark {
    size_t length;
    unsigned depth;
    uint32_t count;
};

void control_writer_init(struct control_writer *w, const struct alloc *mem);
void control_put_string(struct control_writer *w, const char *key, const char *value);
void control_put_int64(struct control_writer *w, const char *key, int64_t value);
void control_put_uint64(struct control_writer *w, const char *key, uint64_t value);
void control_put_bool(struct control_writer *w, const char *key, bool value);
void control_open_dictionary(struct control_writer *w, const char *key);
void control_open_array(struct control_writer *w, const char *key);
void control_close(struct control_writer *w);
/* A value that control_get_plain or control_encode_plist gave, as it is. */
void control_put_plain(struct control_writer *w, const char *key, const unsigned char *bytes,
                       size_t length);
/* For a list that may not fit, while the container of the mark is open: rewind drops all that came
 * after mark, and E2BIG. */
struct control_mark control_mark(const struct control_writer *w);
void control_rewind(struct control_writer *w, struct control_mark mark);
/* The payload with its header, which the caller frees with mem; 0, E2BIG or ENOMEM. */
int control_writer_finish(struct control_writer *w, uint64_t message_id, unsigned char **bytes,
                          size_t *length);
void control_writer_dispose(struct control_writer *w);

struct plist;
/*
 * A dictionary of a property list as plain bytes, allocated with mem. A date stays a date and
 * data stays data. 0; ENOMEM; EINVAL when it is no dictionary or deeper than depth; E2BIG.
 */
int control_encode_plist(const struct alloc *mem, const struct plist *dict, unsigned depth,
                         size_t cap, unsigned char **bytes, size_t *length);

#endif
