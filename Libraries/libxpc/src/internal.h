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

#include "bootstrap_protocol_types.h"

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
    struct xpc_pipe_state *pipe;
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
    /* The process the object was made in, counted in forks. */
    uint32_t fork_generation;
};

struct _xpc_object_s *xpc_object_alloc(xpc_type_t type);
xpc_object_t xpc_object_null(void);
/* Whether a fork lies between the object's creation and now: then the port
 * names in it are the parent's. */
bool xpc_object_is_foreign(const struct _xpc_object_s *object);
uint32_t xpc_fork_generation(void);

void *xpc_alloc(size_t size);
void *xpc_calloc(size_t count, size_t size);
char *xpc_strdup(const char *string);
char *xpc_strndup(const char *string, size_t length);
xpc_object_t xpc_string_create_owned(char *string);

/* The listener of a name of launchd's, or launchd's reason why there is none. */
kern_return_t xpc_connection_create_service(const char *name, dispatch_queue_t target_queue,
                                            xpc_connection_t *listener);
/* A send right to a service of this process's own, whose bundle is at `path`. */
kern_return_t xpc_bootstrap_look_up_bundle(const char *name, bundle_path_t path,
                                           mach_port_t *service);
void xpc_connection_dispose(xpc_object_t object);
void xpc_pipe_dispose(xpc_object_t object);
extern const struct _xpc_type_s xpc_type_pipe;

#define XPC_WIRE_MAGIC 0x57435058u
#define XPC_WIRE_VERSION 2u
#define XPC_MSG_FLAG_REPLY_EXPECTED 0x1u
#define XPC_MSG_FLAG_REPLY 0x2u
#define XPC_MSG_FLAG_CLOSE 0x4u
/* A Mach service's first message to a client: its message_id is that of the
 * first message this process took from it. What the client sent before went to
 * an earlier process of the service. */
#define XPC_MSG_FLAG_SESSION 0x8u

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
    bool inside; /* never out of line; then there are no ports */
};

bool xpc_serialize(xpc_object_t object, uint64_t message_id, uint16_t flags,
                   struct xpc_serialized *out);
xpc_object_t xpc_deserialize(const unsigned char *data, size_t length, mach_port_t *ports,
                             size_t port_count);
void xpc_serialized_dispose(struct xpc_serialized *serialized);

#endif
