/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of the WS-20 Mach transport: the connection table, the
 * bounded per-connection queue, the length check and the death path. No Mach
 * call and no global state: the whole state is in struct ws_transport.
 */

#include "ws_transport.h"

#include <stdlib.h>
#include <string.h>

struct ws_transport_slot {
    bool used;
    ws_client_id id;
    uint8_t *queue;
    size_t head;
    size_t fill;
};

struct ws_transport {
    struct ws_transport_host host;
    struct ws_transport_slot slots[WS_TRANSPORT_CONNECTIONS_MAX];
    uint32_t next_id;
};

static struct ws_transport_slot *slot_of(const struct ws_transport *t, ws_client_id client)
{
    if (t == NULL || client == 0)
        return NULL;
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++) {
        struct ws_transport_slot *slot = (struct ws_transport_slot *)&t->slots[i];
        if (slot->used && slot->id == client)
            return slot;
    }
    return NULL;
}

static void end_slot(struct ws_transport *t, struct ws_transport_slot *slot)
{
    ws_client_id id = slot->id;
    free(slot->queue);
    memset(slot, 0, sizeof *slot);
    t->host.died(t->host.context, id);
}

static uint32_t read_length(const uint8_t *header)
{
    return (uint32_t)header[8] | ((uint32_t)header[9] << 8) | ((uint32_t)header[10] << 16) |
           ((uint32_t)header[11] << 24);
}

enum ws_status ws_transport_create(struct ws_transport **out, const struct ws_transport_host *host)
{
    if (out == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    if (host == NULL || host->died == NULL)
        return WS_ERR_INVALID;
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
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++) {
        if (t->slots[i].used) {
            free(t->slots[i].queue);
            t->slots[i].queue = NULL;
            t->slots[i].used = false;
        }
    }
    free(t);
}

void ws_transport_close(struct ws_transport *t)
{
    ws_transport_destroy(t);
}

enum ws_status ws_transport_accept(struct ws_transport *t, ws_client_id *out)
{
    if (t == NULL || out == NULL)
        return WS_ERR_INVALID;
    *out = 0;
    if (t->next_id == 0)
        return WS_ERR_LIMIT;
    struct ws_transport_slot *free_slot = NULL;
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++) {
        if (!t->slots[i].used) {
            free_slot = &t->slots[i];
            break;
        }
    }
    if (free_slot == NULL)
        return WS_ERR_LIMIT;
    uint8_t *queue = calloc(1, WS_TRANSPORT_QUEUE_BYTES);
    if (queue == NULL)
        return WS_ERR_NO_MEMORY;
    free_slot->used = true;
    free_slot->id = (ws_client_id)t->next_id;
    free_slot->queue = queue;
    free_slot->head = 0;
    free_slot->fill = 0;
    *out = free_slot->id;
    t->next_id++;
    return WS_OK;
}

enum ws_status ws_transport_dial(struct ws_transport **out, const struct ws_transport_host *host,
                                 ws_client_id *out_id)
{
    if (out == NULL || out_id == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    *out_id = 0;
    struct ws_transport *t = NULL;
    enum ws_status st = ws_transport_create(&t, host);
    if (st != WS_OK)
        return st;
    ws_client_id id = 0;
    st = ws_transport_accept(t, &id);
    if (st != WS_OK) {
        ws_transport_destroy(t);
        return st;
    }
    *out = t;
    *out_id = id;
    return WS_OK;
}

void ws_transport_disconnect(struct ws_transport *t, ws_client_id client)
{
    struct ws_transport_slot *slot = slot_of(t, client);
    if (slot != NULL)
        end_slot(t, slot);
}

enum ws_transport_send ws_transport_send(struct ws_transport *t, ws_client_id client,
                                         const void *bytes, size_t length)
{
    if (t == NULL || bytes == NULL || length == 0 || length > WS_TRANSPORT_QUEUE_BYTES)
        return WS_TRANSPORT_INVALID;
    struct ws_transport_slot *slot = slot_of(t, client);
    if (slot == NULL)
        return WS_TRANSPORT_GONE;
    if (length > WS_TRANSPORT_QUEUE_BYTES - slot->fill)
        return WS_TRANSPORT_FULL;
    size_t tail = slot->head + slot->fill;
    if (tail + length > WS_TRANSPORT_QUEUE_BYTES) {
        if (slot->fill > 0)
            memmove(slot->queue, slot->queue + slot->head, slot->fill);
        slot->head = 0;
        tail = slot->fill;
    }
    memcpy(slot->queue + tail, bytes, length);
    slot->fill += length;
    return WS_TRANSPORT_OK;
}

bool ws_transport_take(struct ws_transport *t, ws_client_id client, const void **out,
                       size_t *length)
{
    if (t == NULL || out == NULL || length == NULL)
        return false;
    *out = NULL;
    *length = 0;
    struct ws_transport_slot *slot = slot_of(t, client);
    if (slot == NULL || slot->fill < WS_TRANSPORT_MESSAGE_MIN)
        return false;
    uint32_t whole = read_length(slot->queue + slot->head);
    if (whole < WS_TRANSPORT_MESSAGE_MIN || whole > WS_TRANSPORT_MESSAGE_MAX) {
        end_slot(t, slot);
        return false;
    }
    if ((size_t)whole > slot->fill)
        return false;
    *out = slot->queue + slot->head;
    *length = (size_t)whole;
    return true;
}

void ws_transport_consume(struct ws_transport *t, ws_client_id client)
{
    struct ws_transport_slot *slot = slot_of(t, client);
    if (slot == NULL || slot->fill < WS_TRANSPORT_MESSAGE_MIN)
        return;
    uint32_t whole = read_length(slot->queue + slot->head);
    if (whole < WS_TRANSPORT_MESSAGE_MIN || whole > WS_TRANSPORT_MESSAGE_MAX) {
        end_slot(t, slot);
        return;
    }
    if ((size_t)whole > slot->fill)
        return;
    slot->head += (size_t)whole;
    slot->fill -= (size_t)whole;
    if (slot->fill == 0)
        slot->head = 0;
}

size_t ws_transport_pending(const struct ws_transport *t, ws_client_id client)
{
    const struct ws_transport_slot *slot = slot_of(t, client);
    return slot == NULL ? 0 : slot->fill;
}
