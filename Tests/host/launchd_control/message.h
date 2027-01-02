/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Control messages made and shown without control_wire.c, so that a mistake there
 * cannot hide on both sides.
 */

#ifndef MESSAGE_H
#define MESSAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESSAGE_ROOM (3u * 1024u * 1024u)
/* Where the top dictionary of a message begins. */
#define MESSAGE_VALUE_AT 24u

struct message {
    unsigned char *bytes; /* MESSAGE_ROOM of them */
    size_t length;
};

void message_init(struct message *m);
void message_free(struct message *m);
/* A request with an empty dictionary. */
void message_begin(struct message *m, uint64_t id);
/*
 * Adds to the top dictionary: a key, a type, a value, and so on up to NULL.
 * "s" string, "i" int64_t, "u" uint64_t, "b" int, "d" const void * and size_t,
 * "0" null (no value), "p" const void * and size_t: a value as its bytes, as the dictionary
 * of another message from MESSAGE_VALUE_AT on.
 */
void message_add(struct message *m, ...);
/* Bytes at the end, with no change to any count. */
void message_raw(struct message *m, const void *bytes, size_t length);
void message_u32(struct message *m, uint32_t value);
void message_set_u32(struct message *m, size_t offset, uint32_t value);
/* The body length of the header, after message_raw. */
void message_seal(struct message *m);

/*
 * A reply as text: {version:1u error:0 services:[{label:"a" pid:5}]}. For free();
 * NULL when it is no reply with this id.
 */
char *reply_text(const unsigned char *bytes, size_t length, uint64_t id);

/* A generator that gives the same numbers everywhere. */
uint32_t next_random(uint32_t *seed);
/* A few small changes to the bytes, which stay within room. */
size_t mutate(unsigned char *bytes, size_t length, size_t room, uint32_t *seed);

#endif
