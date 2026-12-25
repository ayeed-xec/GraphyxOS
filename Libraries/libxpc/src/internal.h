// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef XPC_INTERNAL_H
#define XPC_INTERNAL_H

#include <Block.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <xpc/connection.h>
#include <xpc/endpoint.h>
#include <xpc/xpc.h>

#define XPC_IMMORTAL_REFCOUNT 0x40000000

struct _xpc_type_s {
    const char *name;
};

struct xpc_dict_entry {
    char *key;
    xpc_object_t value;
};

union xpc_payload {
    bool boolean;
    int64_t i64;
    uint64_t u64;
    double dbl;
    int64_t date;
    uint8_t uuid[16];
    struct {
        char *ptr;
        size_t len;
        int owned;
    } string;
    struct {
        unsigned char *bytes;
        size_t len;
    } data;
    struct {
        xpc_object_t *items;
        size_t count;
        size_t capacity;
    } array;
    struct {
        struct xpc_dict_entry *entries;
        size_t count;
        size_t capacity;
    } dict;
    struct {
        mach_port_t port;
    } endpoint;
    struct xpc_connection_state *connection;
    const char *error_desc;
};

struct _xpc_object_s {
    xpc_type_t type;
    int refcount;
    union xpc_payload u;
    xpc_object_t reply_connection;
    uint64_t reply_message_id;
    /* XPC_MSG_FLAG_REPLY on a dictionary from xpc_dictionary_create_reply(). */
    uint32_t message_flags;
};

struct _xpc_object_s *xpc_object_alloc(xpc_type_t type);
xpc_object_t xpc_object_null(void);

void *xpc_alloc(size_t size);
void *xpc_calloc(size_t count, size_t size);
char *xpc_strdup(const char *string);
char *xpc_strndup(const char *string, size_t length);
xpc_object_t xpc_string_create_owned(char *string);

void xpc_connection_dispose(xpc_object_t object);

#define XPC_WIRE_MAGIC 0x57435058u
#define XPC_WIRE_VERSION 2u
#define XPC_MSG_FLAG_REPLY_EXPECTED 0x1u
#define XPC_MSG_FLAG_REPLY 0x2u
#define XPC_MSG_FLAG_CLOSE 0x4u

/* Says nothing about the sender: who that is comes from the kernel. */

struct xpc_wire_header {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t body_length;
    uint32_t port_count;
    uint64_t message_id;
};

struct xpc_serialized {
    unsigned char *data;
    size_t length;
    mach_port_t *ports;
    size_t port_count;
    size_t port_capacity;
};

bool xpc_serialize(xpc_object_t object, uint64_t message_id, uint16_t flags,
                   struct xpc_serialized *out);
xpc_object_t xpc_deserialize(const unsigned char *data, size_t length, mach_port_t *ports,
                             size_t port_count);
void xpc_serialized_dispose(struct xpc_serialized *serialized);

#endif
