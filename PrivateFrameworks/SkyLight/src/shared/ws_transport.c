/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of the WS-20 Mach transport: the connection table, the
 * bounded queues, the identity check and the death notices, over host
 * callbacks. The design is Docs/design/WS20-MACH-TRANSPORT.md; the contract is
 * ws_transport.h.
 */

#include "ws_transport.h"
#include "ws_types.h"

#include <stdlib.h>
#include <string.h>

struct ws_transport_conn {
    bool used;
    ws_client_id id;
    uint64_t key;            /* the peer's identity, fixed at accept */
    uint8_t *bytes;          /* ring of WS_TRANSPORT_QUEUE_BYTES */
    size_t head, tail, fill; /* read at head, written at tail */
    bool dead;               /* the peer is gone; nothing new is accepted */
};

struct ws_transport {
    struct ws_transport_host host;
    struct ws_transport_conn conns[WS_TRANSPORT_CONNECTIONS_MAX];
    uint32_t next_id;
    uint8_t scratch[WS_TRANSPORT_QUEUE_BYTES]; /* delivery of one wrapping message */
    size_t scratch_len;                        /* its length, until consume */
};

static struct ws_transport_conn *conn_of(struct ws_transport *t, ws_client_id id)
{
    if (id == 0 || id > WS_TRANSPORT_CONNECTIONS_MAX)
        return NULL;
    struct ws_transport_conn *c = &t->conns[id - 1];
    return c->used && !c->dead ? c : NULL;
}

enum ws_status ws_transport_create(struct ws_transport **out, const struct ws_transport_host *host)
{
    if (out == NULL || host == NULL || host->deliver == NULL || host->died == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    struct ws_transport *t = calloc(1, sizeof *t);
    if (t == NULL)
        return WS_ERR_NO_MEMORY;
    t->host = *host;
    t->next_id = 1;
    *out = t;
    return WS_OK;
}

void ws_transport_destroy(struct ws_transport *t)
{
    if (t == NULL)
        return;
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++)
        free(t->conns[i].bytes);
    free(t);
}

enum ws_status ws_transport_accept(struct ws_transport *t, uint64_t key, ws_client_id *out)
{
    if (out != NULL)
        *out = 0;
    if (t == NULL || out == NULL)
        return WS_ERR_INVALID;
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++) {
        if (t->conns[i].used)
            continue;
        uint8_t *bytes = calloc(1, WS_TRANSPORT_QUEUE_BYTES);
        if (bytes == NULL)
            return WS_ERR_NO_MEMORY;
        struct ws_transport_conn *c = &t->conns[i];
        c->used = true;
        c->id = t->next_id;
        c->key = key;
        c->bytes = bytes;
        c->head = c->tail = c->fill = 0;
        c->dead = false;
        *out = c->id;
        if (++t->next_id > WS_TRANSPORT_CONNECTIONS_MAX)
            t->next_id = 1; /* ids are small; a slot is reused only once free */
        return WS_OK;
    }
    return WS_ERR_LIMIT;
}

void ws_transport_disconnect(struct ws_transport *t, ws_client_id id)
{
    if (t == NULL)
        return;
    struct ws_transport_conn *c = conn_of(t, id);
    if (c == NULL)
        return;
    c->dead = true;
    t->host.died(t->host.context, id);
}

enum ws_transport_send ws_transport_send(struct ws_transport *t, const void *bytes, size_t length)
{
    if (t == NULL || bytes == NULL || length == 0)
        return WS_TRANSPORT_GONE;
    /* A dialed transport owns exactly one connection, slot 0; the machine half
     * keeps its own per-connection table above this core. */
    struct ws_transport_conn *c = &t->conns[0];
    if (!c->used || c->dead)
        return WS_TRANSPORT_GONE;
    if (length > WS_TRANSPORT_QUEUE_BYTES - c->fill)
        return WS_TRANSPORT_FULL;
    if (c->tail + length <= WS_TRANSPORT_QUEUE_BYTES) {
        memcpy(c->bytes + c->tail, bytes, length);
    }
    else {
        size_t first = WS_TRANSPORT_QUEUE_BYTES - c->tail;
        memcpy(c->bytes + c->tail, bytes, first);
        memcpy(c->bytes, (const uint8_t *)bytes + first, length - first);
    }
    c->tail = (c->tail + length) % WS_TRANSPORT_QUEUE_BYTES;
    c->fill += length;
    return WS_TRANSPORT_OK;
}

bool ws_transport_take(struct ws_transport *t, const void **out, size_t *length)
{
    if (t == NULL || out == NULL || length == NULL)
        return false;
    struct ws_transport_conn *c = &t->conns[0];
    *out = NULL;
    *length = 0;
    if (!c->used || c->dead || c->fill < 16)
        return false;
    /* The wire's length field sits at offset 8, little endian (ws_wire.h);
     * read it through the ring without assuming contiguity. */
    uint32_t whole = 0;
    for (size_t i = 0; i < 4; i++)
        whole |= (uint32_t)c->bytes[(c->head + 8 + i) % WS_TRANSPORT_QUEUE_BYTES] << (8 * i);
    if (whole < 16 || whole > WS_TRANSPORT_QUEUE_BYTES || whole > c->fill)
        return false; /* a partial tail reports "nothing whole yet" */
    /* A message may wrap; deliver through the linear scratch only then. */
    if (c->head + whole <= WS_TRANSPORT_QUEUE_BYTES) {
        *out = c->bytes + c->head;
    }
    else {
        size_t first = WS_TRANSPORT_QUEUE_BYTES - c->head;
        memcpy(t->scratch, c->bytes + c->head, first);
        memcpy(t->scratch + first, c->bytes, whole - first);
        *out = t->scratch;
    }
    *length = whole;
    t->scratch_len = whole;
    return true;
}

void ws_transport_consume(struct ws_transport *t)
{
    if (t == NULL)
        return;
    struct ws_transport_conn *c = &t->conns[0];
    if (!c->used || t->scratch_len == 0)
        return;
    c->fill -= t->scratch_len;
    c->head = (c->head + t->scratch_len) % WS_TRANSPORT_QUEUE_BYTES;
    t->scratch_len = 0;
}

void ws_transport_writable(struct ws_transport *t)
{
    (void)t; /* the machine half retries its staged sends above this core */
}

size_t ws_transport_pending(const struct ws_transport *t)
{
    if (t == NULL)
        return 0;
    return t->conns[0].fill;
}

enum ws_status ws_transport_dial(struct ws_transport **out, const struct ws_transport_host *host,
                                 uint64_t peer_key)
{
    if (out == NULL || host == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    enum ws_status st = ws_transport_create(out, host);
    if (st != WS_OK)
        return st;
    ws_client_id id = 0;
    st = ws_transport_accept(*out, peer_key, &id);
    if (st != WS_OK) {
        ws_transport_destroy(*out);
        *out = NULL;
    }
    return st;
}

void ws_transport_close(struct ws_transport *t)
{
    ws_transport_destroy(t);
}
