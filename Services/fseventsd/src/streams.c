/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "streams.h"

#include "alloc.h"
#include "device.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS ((size_t)2 * STORE_EVENTS)
#define NO_OWNER UINT32_MAX /* of several users, or not known */
#define LATENCY_MAX ((uint64_t)1 << 50)

struct stored {
    uint64_t id;
    uint32_t owner;
    uint32_t hash;
    uint32_t flags;
    uint32_t text; /* where its path begins; ends with 0 */
    uint32_t length;
};

/* The events that wait, one for each directory. Only a stream that has some has one. */
struct store {
    uint32_t count;
    uint32_t used;
    uint16_t slots[SLOTS]; /* number in events, plus 1 */
    struct stored events[STORE_EVENTS];
    char text[STORE_TEXT];
};

struct watch {
    struct route route;
    const char *path;
    size_t length;
};

struct stream {
    struct stream *next, **link;
    struct stream *next_active, **link_active; /* NULL: not active */
    struct client client;
    uint32_t user; /* whose limit it counts for: the one that began it */
    void *port;
    uint32_t create_flags;
    uint64_t latency;
    uint64_t session;
    uint64_t due;
    uint64_t sent_at;
    uint64_t sequence;
    uint64_t last_seen; /* the event that was put in last */
    struct store *store;
    /* The client has to scan its paths: the flags, or 0, and the path to begin with. */
    uint32_t scan;
    uint32_t scan_next;
    uint64_t scan_id;
    bool in_flight;
    bool history_done; /* is to be said after the scan */
    bool flush;
    uint32_t count;
    struct watch watches[];
};

int streams_init(struct streams *all, const struct alloc *mem, const struct stream_ops *ops,
                 struct ids *ids)
{
    *all = (struct streams){.mem = mem, .ops = ops, .ids = ids, .routes.mem = mem};
    all->out = mem->alloc(mem->ctx, WIRE_BATCH_MAX);
    return all->out == NULL ? ENOMEM : 0;
}

static void activate(struct streams *all, struct stream *stream)
{
    if (stream->link_active != NULL) {
        return;
    }
    stream->next_active = all->active;
    stream->link_active = &all->active;
    if (all->active != NULL) {
        all->active->link_active = &stream->next_active;
    }
    all->active = stream;
}

static void deactivate(struct stream *stream)
{
    if (stream->link_active == NULL) {
        return;
    }
    *stream->link_active = stream->next_active;
    if (stream->next_active != NULL) {
        stream->next_active->link_active = stream->link_active;
    }
    stream->link_active = NULL;
}

static void drop_store(struct streams *all, struct stream *stream)
{
    all->mem->free(all->mem->ctx, stream->store);
    stream->store = NULL;
}

/* A scan that has not begun covers every event until it does, so nothing is stored for it. */
static void need_scan(struct streams *all, struct stream *stream, uint32_t flags, uint64_t now)
{
    if (stream->scan == 0 && stream->store == NULL) {
        stream->due = now;
    }
    drop_store(all, stream);
    stream->scan |= EVENT_MUST_SCAN | flags;
    stream->scan_next = 0;
    stream->scan_id = all->ids->next - 1;
    activate(all, stream);
}

int stream_add(struct streams *all, const struct client *client, const struct wire_request *head,
               const char *paths, void *port, uint64_t now, struct stream **out)
{
    const struct alloc *const mem = all->mem;
    const size_t size = sizeof(struct stream) + head->path_count * sizeof(struct watch);
    struct stream *stream;
    unsigned of_user = 0;
    char *text;
    int error = 0;

    if ((head->create_flags &
         (CREATE_WATCH_ROOT | CREATE_FILE_EVENTS | CREATE_MARK_SELF | CREATE_FULL_HISTORY)) != 0) {
        return ENOTSUP;
    }
    for (const struct stream *s = all->all; s != NULL; s = s->next) {
        of_user += s->user == client->uid;
    }
    if (all->count >= STREAMS_MAX || of_user >= STREAMS_USER_MAX) {
        return EAGAIN;
    }
    stream = mem->alloc(mem->ctx, size + head->path_bytes);
    if (stream == NULL) {
        return ENOMEM;
    }
    memset(stream, 0, size);
    text = (char *)stream + size;
    memcpy(text, paths, head->path_bytes);
    stream->client = *client;
    stream->user = client->uid;
    stream->port = port;
    stream->create_flags = head->create_flags;
    stream->latency = head->latency < LATENCY_MAX ? head->latency : LATENCY_MAX;
    stream->session = head->session;
    stream->count = head->path_count;
    for (uint32_t i = 0; i < head->path_count && error == 0; i++) {
        struct watch *const watch = &stream->watches[i];

        watch->route.stream = stream;
        watch->path = text;
        watch->length = strlen(text);
        error = route_add(&all->routes, &watch->route, text);
        text += strlen(text) + 1;
    }
    if (error != 0) {
        for (uint32_t i = 0; i < head->path_count; i++) {
            route_remove(&all->routes, &stream->watches[i].route);
        }
        mem->free(mem->ctx, stream);
        return error;
    }
    stream->next = all->all;
    stream->link = &all->all;
    if (all->all != NULL) {
        all->all->link = &stream->next;
    }
    all->all = stream;
    all->count++;
    if (head->since != SINCE_NOW) {
        /* There is no history yet (C2). Nothing was missed only if nothing came after it. */
        stream->history_done = true;
        stream->due = now;
        activate(all, stream);
        if (head->since < all->ids->next - 1) {
            need_scan(all, stream, 0, now);
        }
    }
    *out = stream;
    return 0;
}

void stream_remove(struct streams *all, struct stream *stream)
{
    for (uint32_t i = 0; i < stream->count; i++) {
        route_remove(&all->routes, &stream->watches[i].route);
    }
    deactivate(stream);
    *stream->link = stream->next;
    if (stream->next != NULL) {
        stream->next->link = stream->link;
    }
    all->count--;
    drop_store(all, stream);
    all->mem->free(all->mem->ctx, stream);
}

bool stream_answer(struct stream *stream, const struct client *client, uint64_t sequence)
{
    if (!stream->in_flight || sequence != stream->sequence) {
        return false;
    }
    stream->in_flight = false;
    stream->client = *client;
    return true;
}

void stream_flush(struct streams *all, struct stream *stream, const struct client *client)
{
    stream->client = *client;
    stream->flush = true;
    activate(all, stream);
}

uint64_t stream_latest(const struct stream *stream)
{
    return stream->last_seen > stream->scan_id ? stream->last_seen : stream->scan_id;
}

/* ---- the store ---- */

static uint32_t hash_path(const char *path, size_t length)
{
    uint32_t hash = 2166136261U;

    for (size_t i = 0; i < length; i++) {
        hash = (hash ^ (unsigned char)path[i]) * 16777619U;
    }
    return hash;
}

/* False when there is no room or no memory. */
static bool store_event(struct streams *all, struct stream *stream, const char *path, size_t length,
                        uint32_t owner, uint32_t flags, uint64_t id)
{
    const uint32_t hash = hash_path(path, length);
    struct store *store = stream->store;
    struct stored *event;
    size_t slot;

    if (store == NULL) {
        store = all->mem->alloc(all->mem->ctx, sizeof(*store));
        if (store == NULL) {
            return false;
        }
        store->count = 0;
        store->used = 0;
        memset(store->slots, 0, sizeof(store->slots));
        stream->store = store;
    }
    for (slot = hash % SLOTS; store->slots[slot] != 0; slot = (slot + 1) % SLOTS) {
        event = &store->events[store->slots[slot] - 1];
        if (event->hash == hash && event->length == length &&
            memcmp(store->text + event->text, path, length) == 0) {
            event->id = id;
            event->flags |= flags;
            event->owner = event->owner == owner ? owner : NO_OWNER;
            return true;
        }
    }
    if (store->count == STORE_EVENTS || STORE_TEXT - store->used < length + 1) {
        return false;
    }
    event = &store->events[store->count++];
    *event = (struct stored){.id = id,
                             .owner = owner,
                             .hash = hash,
                             .flags = flags,
                             .text = store->used,
                             .length = (uint32_t)length};
    memcpy(store->text + store->used, path, length);
    store->text[store->used + length] = 0;
    store->used += (uint32_t)length + 1;
    store->slots[slot] = (uint16_t)store->count;
    return true;
}

struct finding {
    struct streams *all;
    const struct device_file *file;
    size_t parent; /* length of the path of its directory */
    int32_t pid;
    uint32_t flags;
    uint64_t id;
    uint64_t now;
};

static void found(void *context, struct route *route)
{
    const struct finding *const f = context;
    const struct watch *const watch = (const struct watch *)(const void *)route;
    struct stream *const stream = route->stream;
    /* A change of the watched directory itself is told as one in it. */
    const size_t length = f->parent < watch->length ? watch->length : f->parent;
    const bool idle = stream->store == NULL && stream->scan == 0 && !stream->history_done;

    if (stream->last_seen == f->id ||
        ((stream->create_flags & CREATE_IGNORE_SELF) != 0 && stream->client.pid == f->pid)) {
        return;
    }
    stream->last_seen = f->id; /* one path of a stream may be inside another */
    if (stream->scan != 0 && stream->scan_next == 0) {
        stream->scan_id = f->id;
        return;
    }
    if (idle) {
        stream->due = f->now + stream->latency;
        if ((stream->create_flags & CREATE_NO_DEFER) != 0) {
            const uint64_t quiet = stream->sequence == 0 ? 0 : stream->sent_at + stream->latency;

            stream->due = quiet > f->now ? quiet : f->now;
        }
    }
    if (!store_event(f->all, stream, f->file->path, length,
                     f->file->known ? f->file->uid : NO_OWNER, f->flags, f->id)) {
        need_scan(f->all, stream, EVENT_USER_DROPPED, f->now);
        return;
    }
    activate(f->all, stream);
}

void streams_event(struct streams *all, const struct device_event *event, uint64_t now)
{
    for (unsigned i = 0; i < event->files; i++) {
        const struct device_file *const file = &event->file[i];
        struct finding f = {.all = all,
                            .file = file,
                            .parent = file->length,
                            .pid = event->pid,
                            .id = ids_take(all->ids),
                            .now = now};

        /* The change is somewhere below the directory, and that is all that is known. */
        if ((event->flags & DEVICE_DROPPED_BELOW) != 0 || (file->mode & DEVICE_TRUNCATED) != 0) {
            f.flags = EVENT_MUST_SCAN;
        }

        while (f.parent > 1 && file->path[f.parent - 1] != '/') {
            f.parent--;
        }
        if (f.parent > 1) {
            f.parent--;
        }
        route_find(&all->routes, file->path, file->length, found, &f);
    }
}

void streams_dropped(struct streams *all)
{
    ids_take(all->ids);
    for (struct stream *s = all->all; s != NULL; s = s->next) {
        need_scan(all, s, EVENT_KERNEL_DROPPED, 0);
    }
}

/* ---- sending ---- */

/* The length of the longest path of the stream that the directory is in; 0 if there is none. */
static size_t watched_by(const struct stream *stream, const char *path, size_t length)
{
    size_t best = 0;

    for (uint32_t i = 0; i < stream->count; i++) {
        const struct watch *const watch = &stream->watches[i];

        if (watch->length <= length && watch->length > best &&
            memcmp(watch->path, path, watch->length) == 0 &&
            (watch->length == 1 || watch->length == length || path[watch->length] == '/')) {
            best = watch->length;
        }
    }
    return best;
}

/*
 * The directory is not there any more, so nobody can say who might see it. Shortens the path to
 * the nearest one that the client may see; it named the watched one itself.
 */
static size_t nearest(const struct streams *all, const struct stream *stream, char *path,
                      size_t length)
{
    const size_t stop = watched_by(stream, path, length);

    while (length > stop) {
        do {
            length--;
        } while (length > stop && path[length] != '/');
        path[length] = 0;
        if (length > stop &&
            all->ops->look(all->ops->context, &stream->client, path) == SIGHT_YES) {
            break;
        }
    }
    return length;
}

static int by_id(const void *a, const void *b)
{
    const uint64_t x = ((const struct stored *)a)->id, y = ((const struct stored *)b)->id;

    return (x > y) - (x < y);
}

/* Returns false if events are left for the next batch. */
static bool put_store(const struct streams *all, const struct stream *stream, struct batch *batch)
{
    struct store *const store = stream->store;
    uint32_t done;

    qsort(store->events, store->count, sizeof(store->events[0]), by_id);
    for (done = 0; done < store->count; done++) {
        const struct stored *const from = &store->events[done];
        struct wire_event event = {.id = from->id, .flags = from->flags};
        char *const path = store->text + from->text;
        size_t length = from->length;
        enum sight sight;

        if (!batch_fits(batch, length)) {
            break;
        }
        sight = all->ops->look(all->ops->context, &stream->client, path);
        if (sight == SIGHT_NO) {
            continue;
        }
        if (sight == SIGHT_GONE && from->owner != stream->client.uid) {
            length = nearest(all, stream, path, length);
            event.flags = EVENT_MUST_SCAN;
        }
        batch_add(batch, &event, path, length);
    }
    if (done == store->count) {
        return true;
    }
    /* What is left moves to the front; its paths stay where they are. */
    store->count -= done;
    memmove(store->events, store->events + done, store->count * sizeof(store->events[0]));
    memset(store->slots, 0, sizeof(store->slots));
    for (uint32_t i = 0; i < store->count; i++) {
        size_t slot = store->events[i].hash % SLOTS;

        while (store->slots[slot] != 0) {
            slot = (slot + 1) % SLOTS;
        }
        store->slots[slot] = (uint16_t)(i + 1);
    }
    return false;
}

static void put_scan(struct stream *stream, struct batch *batch)
{
    const struct wire_event event = {.id = stream->scan_id, .flags = stream->scan};

    while (stream->scan_next < stream->count) {
        const struct watch *const watch = &stream->watches[stream->scan_next];

        if (!batch_fits(batch, watch->length)) {
            return;
        }
        batch_add(batch, &event, watch->path, watch->length);
        stream->scan_next++;
    }
    stream->scan = 0;
    stream->scan_next = 0;
}

/* Returns false if there is more to send. */
static bool send_batch(struct streams *all, struct stream *stream, uint64_t now)
{
    struct batch batch = {.bytes = all->out};
    bool all_of_it = true, history_done = false;

    batch_begin(&batch);
    if (stream->scan != 0) {
        put_scan(stream, &batch);
        all_of_it = stream->scan == 0;
    }
    if (all_of_it && stream->history_done) {
        const struct wire_event event = {.id = all->ids->next - 1, .flags = EVENT_HISTORY_DONE};
        const struct watch *const watch = &stream->watches[0];

        all_of_it = batch_fits(&batch, watch->length);
        if (all_of_it) {
            batch_add(&batch, &event, watch->path, watch->length);
            stream->history_done = false;
            history_done = true;
        }
    }
    if (all_of_it && stream->store != NULL) {
        all_of_it = put_store(all, stream, &batch);
        if (all_of_it) {
            drop_store(all, stream);
        }
    }
    if (batch.count == 0) {
        return all_of_it;
    }
    batch_finish(&batch, stream->session, stream->sequence + 1);
    if (!all->ops->send(all->ops->context, stream->port, batch.bytes, batch.used)) {
        need_scan(all, stream, EVENT_USER_DROPPED, now);
        stream->due = now + RETRY_TIME;
        stream->history_done |= history_done;
        return false;
    }
    stream->sequence++;
    stream->in_flight = true;
    stream->sent_at = now;
    return all_of_it;
}

uint64_t streams_run(struct streams *all, uint64_t now)
{
    uint64_t next = UINT64_MAX;
    struct stream *after;

    for (struct stream *s = all->active; s != NULL; s = after) {
        after = s->next_active;
        if (s->in_flight) {
            continue; /* the answer comes first */
        }
        if (s->due > now && !s->flush) {
            next = s->due < next ? s->due : next;
            continue;
        }
        if (!send_batch(all, s, now)) {
            if (!s->in_flight) {
                next = s->due < next ? s->due : next;
            }
            continue;
        }
        deactivate(s);
        if (s->flush) {
            s->flush = false;
            all->ops->flushed(all->ops->context, s->port, s->sequence);
        }
    }
    return next;
}
