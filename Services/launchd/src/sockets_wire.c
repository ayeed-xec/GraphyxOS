/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "sockets_wire.h"

#include <string.h>

#define REQUEST_VERSION 1u
#define ANSWER_MARK 0x736f636bu
#define ERROR_MAX 255u /* above every errno value */
#define MODE_MAX 0777u

enum entry_flag {
    FLAG_CONNECTS = 1u << 0,
    FLAG_MODE = 1u << 1,
    FLAG_OWNER = 1u << 2,
    FLAG_GROUP = 1u << 3,
    FLAG_ALL = (1u << 4) - 1,
};

static void put(unsigned char **at, uint64_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        (*at)[i] = (unsigned char)(value >> (8 * (bytes - 1 - i)));
    }
    *at += bytes;
}

static uint64_t take(const unsigned char **at, size_t bytes)
{
    uint64_t value = 0;

    for (size_t i = 0; i < bytes; i++) {
        value = value << 8 | (*at)[i];
    }
    *at += bytes;
    return value;
}

/* Without its NUL. The empty text is not allowed: it would read as none. */
static bool text_length(const char *text, size_t max, size_t *length)
{
    *length = text != NULL ? strnlen(text, max) : 0;
    return text == NULL || (*length != 0 && *length < max);
}

static bool entry_size(const struct socket_entry *entry, size_t *size)
{
    size_t node;
    size_t service;
    size_t path;

    if (!text_length(entry->node, SOCKET_NODE_MAX, &node) ||
        !text_length(entry->service, SOCKET_SERVICE_MAX, &service) ||
        !text_length(entry->path, SOCKET_PATH_MAX, &path)) {
        return false;
    }
    *size = SOCKETS_ENTRY_BYTES + node + service + path;
    return true;
}

size_t sockets_request_size(const struct socket_entry *entries, size_t count)
{
    size_t size = SOCKETS_HEADER_BYTES;

    if (count == 0 || count > JOB_SOCKETS_MAX) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        size_t bytes;

        if (!entry_size(&entries[i], &bytes)) {
            return 0;
        }
        size += bytes;
    }
    return size;
}

static void put_text(unsigned char **at, const char *text)
{
    size_t length = text != NULL ? strlen(text) : 0;

    if (length != 0) {
        memcpy(*at, text, length);
        *at += length;
    }
}

void sockets_request_encode(enum sockets_request_kind kind, const struct socket_entry *entries,
                            size_t count, unsigned char *bytes)
{
    unsigned char *at = bytes;

    put(&at, sockets_request_size(entries, count), 4);
    put(&at, REQUEST_VERSION, 1);
    put(&at, kind, 1);
    put(&at, count, 2);
    for (size_t i = 0; i < count; i++) {
        const struct socket_entry *e = &entries[i];

        put(&at, e->id, 4);
        put(&at, e->type, 1);
        put(&at, e->family, 1);
        put(&at, (uint64_t)e->protocol, 1);
        put(&at,
            (e->connects ? FLAG_CONNECTS : 0u) | (e->mode_set ? FLAG_MODE : 0u) |
                (e->owner_set ? FLAG_OWNER : 0u) | (e->group_set ? FLAG_GROUP : 0u),
            1);
        put(&at, e->mode, 4);
        put(&at, e->owner, 4);
        put(&at, e->group, 4);
        put(&at, e->device, 8);
        put(&at, e->inode, 8);
        put(&at, e->node != NULL ? strlen(e->node) : 0, 1);
        put(&at, e->service != NULL ? strlen(e->service) : 0, 1);
        put(&at, e->path != NULL ? strlen(e->path) : 0, 1);
        put_text(&at, e->node);
        put_text(&at, e->service);
        put_text(&at, e->path);
    }
}

size_t sockets_request_length(const unsigned char *header)
{
    uint64_t length = take(&header, 4);

    return length > SOCKETS_HEADER_BYTES && length <= SOCKETS_REQUEST_MAX ? (size_t)length : 0;
}

static bool take_text(const unsigned char **at, const unsigned char *end, size_t length, char *to,
                      size_t max, const char **text)
{
    *text = NULL;
    if (length == 0) {
        return true;
    }
    if (length >= max || (size_t)(end - *at) < length || memchr(*at, '\0', length) != NULL) {
        return false;
    }
    memcpy(to, *at, length);
    to[length] = '\0';
    *at += length;
    *text = to;
    return true;
}

static bool entry_allowed(const struct socket_entry *e, enum sockets_request_kind kind)
{
    if (e->path != NULL && (e->path[0] != '/' || e->path[strlen(e->path) - 1] == '/')) {
        return false;
    }
    if (kind == SOCKETS_REMOVE) {
        return e->path != NULL;
    }
    return (e->path != NULL) == (e->family == SOCKET_UNIX) && e->mode <= MODE_MAX &&
           (e->family != SOCKET_ANY || e->connects) &&
           (!e->connects || e->path != NULL || (e->node != NULL && e->service != NULL));
}

bool sockets_request_decode(const unsigned char *bytes, size_t length,
                            struct sockets_request *request)
{
    const unsigned char *at = bytes;
    const unsigned char *end = bytes + length;
    uint64_t kind;

    if (length < SOCKETS_HEADER_BYTES || sockets_request_length(bytes) != length) {
        return false;
    }
    at += 4;
    if (take(&at, 1) != REQUEST_VERSION) {
        return false;
    }
    kind = take(&at, 1);
    request->count = (size_t)take(&at, 2);
    if ((kind != SOCKETS_MAKE && kind != SOCKETS_REMOVE) || request->count == 0 ||
        request->count > JOB_SOCKETS_MAX) {
        return false;
    }
    request->kind = (enum sockets_request_kind)kind;
    for (size_t i = 0; i < request->count; i++) {
        struct socket_entry *e = &request->entries[i];
        uint64_t type;
        uint64_t family;
        uint64_t flags;
        size_t node;
        size_t service;
        size_t path;

        if ((size_t)(end - at) < SOCKETS_ENTRY_BYTES) {
            return false;
        }
        memset(e, 0, sizeof(*e));
        e->id = (uint32_t)take(&at, 4);
        type = take(&at, 1);
        family = take(&at, 1);
        e->protocol = (int)take(&at, 1);
        flags = take(&at, 1);
        if (type < SOCKET_STREAM || type > SOCKET_SEQPACKET || family > SOCKET_UNIX ||
            (flags & ~(uint64_t)FLAG_ALL) != 0) {
            return false;
        }
        e->type = (enum socket_type)type;
        e->family = (enum socket_family)family;
        e->connects = (flags & FLAG_CONNECTS) != 0;
        e->mode_set = (flags & FLAG_MODE) != 0;
        e->owner_set = (flags & FLAG_OWNER) != 0;
        e->group_set = (flags & FLAG_GROUP) != 0;
        e->mode = (uint32_t)take(&at, 4);
        e->owner = (uint32_t)take(&at, 4);
        e->group = (uint32_t)take(&at, 4);
        e->device = take(&at, 8);
        e->inode = take(&at, 8);
        node = (size_t)take(&at, 1);
        service = (size_t)take(&at, 1);
        path = (size_t)take(&at, 1);
        if (!take_text(&at, end, node, request->texts[i].node, SOCKET_NODE_MAX, &e->node) ||
            !take_text(&at, end, service, request->texts[i].service, SOCKET_SERVICE_MAX,
                       &e->service) ||
            !take_text(&at, end, path, request->texts[i].path, SOCKET_PATH_MAX, &e->path) ||
            !entry_allowed(e, request->kind)) {
            return false;
        }
    }
    return at == end;
}

void socket_answer_encode(const struct socket_answer *answer, unsigned char *bytes)
{
    put(&bytes, ANSWER_MARK, 4);
    put(&bytes, answer->id, 4);
    put(&bytes, (uint64_t)answer->error, 4);
    put(&bytes, answer->device, 8);
    put(&bytes, answer->inode, 8);
}

bool socket_answer_decode(const unsigned char *bytes, struct socket_answer *answer)
{
    uint64_t mark = take(&bytes, 4);
    uint64_t error;

    answer->id = (uint32_t)take(&bytes, 4);
    error = take(&bytes, 4);
    answer->device = take(&bytes, 8);
    answer->inode = take(&bytes, 8);
    answer->error = error <= ERROR_MAX ? (int)error : 0;
    return mark == ANSWER_MARK && error <= ERROR_MAX;
}
