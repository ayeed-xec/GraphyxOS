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
    uint64_t ino;
    uint32_t owner;
    uint32_t hash;
    uint32_t flags;
    uint32_t text; /* where its path begins; ends with 0 */
    uint32_t length;
    uint32_t parent; /* length of the directory that must be seen; the same for a directory */
    bool named;      /* the client named the path itself when it asked to watch it */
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
    bool root_changed; /* is to be said */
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
    bool root_changed; /* of one or more watches */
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
    if (stream->scan == 0 && stream->store == NULL && !stream->root_changed) {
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
    uint32_t roots = head->path_count;
    char *text;
    int error = 0;

    if ((head->create_flags & CREATE_FULL_HISTORY) != 0) {
        return ENOTSUP;
    }
    for (const struct stream *s = all->all; s != NULL; s = s->next) {
        if (s->user == client->uid) {
            of_user++;
            roots += (s->create_flags & CREATE_WATCH_ROOT) != 0 ? s->count : 0;
        }
    }
    if (all->count >= STREAMS_MAX || of_user >= STREAMS_USER_MAX ||
        ((head->create_flags & CREATE_WATCH_ROOT) != 0 && roots > ROOTS_USER_MAX)) {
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
        watch->route.root = (head->create_flags & CREATE_WATCH_ROOT) != 0;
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

#define TYPES (EVENT_IS_FILE | EVENT_IS_DIR | EVENT_IS_SYMLINK)

/*
 * Joins it with what waits for the same path, unless that was of another type: a file, and then a
 * directory of its name. Takes all of `new` but hash and text. False when there is no room or no
 * memory.
 */
static bool store_event(struct streams *all, struct stream *stream, const char *path,
                        const struct stored *new)
{
    const size_t length = new->length;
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
            ((event->flags ^ new->flags) & TYPES) == 0 &&
            memcmp(store->text + event->text, path, length) == 0) {
            /* Its own only if all of it is, as a program may leave those out. */
            const uint32_t own = event->flags & new->flags & EVENT_OWN;

            event->id = new->id;
            event->ino = new->ino;
            event->flags = ((event->flags | new->flags) & ~EVENT_OWN) | own;
            event->owner = event->owner == new->owner ? new->owner : NO_OWNER;
            event->named |= new->named;
            return true;
        }
    }
    if (store->count == STORE_EVENTS || STORE_TEXT - store->used < length + 1) {
        return false;
    }
    event = &store->events[store->count++];
    *event = *new;
    event->hash = hash;
    event->text = store->used;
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
    uint32_t flags; /* EVENT_MUST_SCAN: that is all that is known, of its directory */
    uint32_t item;  /* the flags of a stream with CREATE_FILE_EVENTS */
    uint64_t ino;
    uint64_t id;
    uint64_t now;
};

static void found(void *context, struct route *route)
{
    const struct finding *const f = context;
    const struct watch *const watch = (const struct watch *)(const void *)route;
    struct stream *const stream = route->stream;
    const bool own = stream->client.pid == f->pid;
    struct stored new = {.id = f->id, .owner = f->file->known ? f->file->uid : NO_OWNER};
    const bool idle = stream->store == NULL && stream->scan == 0 && !stream->history_done &&
                      !stream->root_changed;

    if (stream->last_seen == f->id || ((stream->create_flags & CREATE_IGNORE_SELF) != 0 && own)) {
        return;
    }
    if ((stream->create_flags & CREATE_FILE_EVENTS) != 0 && f->flags == 0) {
        new.length = (uint32_t)f->file->length;
        new.parent = (uint32_t)f->parent;
        new.named = f->file->length == watch->length;
        new.flags = f->item;
        new.ino = f->ino;
    }
    else {
        /* A change of the watched directory itself is told as one in it. */
        new.length = new.parent = (uint32_t)(f->parent < watch->length ? watch->length : f->parent);
        new.flags = f->flags | (f->item & EVENT_CLONED);
    }
    if ((stream->create_flags & CREATE_MARK_SELF) != 0 && own) {
        new.flags |= EVENT_OWN;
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
    if (!store_event(f->all, stream, f->file->path, &new)) {
        need_scan(f->all, stream, EVENT_USER_DROPPED, f->now);
        return;
    }
    activate(f->all, stream);
}

/* The kinds that macOS gives (probe R481). */
static uint32_t item_of(const struct device_event *event, const struct device_file *file)
{
    static const uint32_t kinds[] = {
        [DEVICE_CREATE_FILE] = EVENT_CREATED,
        [DEVICE_DELETE] = EVENT_REMOVED,
        [DEVICE_STAT_CHANGED] = EVENT_INODE_META,
        [DEVICE_RENAME] = EVENT_RENAMED,
        [DEVICE_CONTENT_MODIFIED] = EVENT_MODIFIED,
        [DEVICE_EXCHANGE] = EVENT_RENAMED, /* the names changed hands */
        [DEVICE_FINDER_INFO_CHANGED] = EVENT_FINDER_INFO,
        [DEVICE_CREATE_DIR] = EVENT_CREATED,
        [DEVICE_CHOWN] = EVENT_CHANGE_OWNER,
        [DEVICE_XATTR_MODIFIED] = EVENT_XATTR,
        [DEVICE_XATTR_REMOVED] = EVENT_XATTR,
        [DEVICE_CLONE] = EVENT_CLONED,
    };
    uint32_t item = event->type < sizeof(kinds) / sizeof(kinds[0]) ? kinds[event->type] : 0;

    if (!file->known) {
        return item;
    }
    switch (file->mode & 0170000) {
    case 0100000:
        item |= EVENT_IS_FILE;
        break;
    case 0040000:
        item |= EVENT_IS_DIR;
        break;
    case 0120000:
        item |= EVENT_IS_SYMLINK;
        break;
    default:
        break;
    }
    if ((file->mode & DEVICE_HARD_LINK) != 0) {
        item |= EVENT_HARD_LINK;
    }
    if ((file->mode & DEVICE_LAST_LINK) != 0) {
        item |= EVENT_LAST_HARD_LINK;
    }
    return item;
}

struct root_change {
    struct streams *all;
    const char *directory; /* of the path that changed */
    uint64_t now;
    bool asked;
    struct client client; /* the last one that was asked about */
    enum sight sight;
};

/* The path of a watch is another thing now, or nothing. Told at once, whatever the latency. */
static void root_changed(void *context, struct route *route)
{
    struct root_change *const change = context;
    struct watch *const watch = (struct watch *)(void *)route;
    struct stream *const stream = route->stream;

    if (!change->asked || change->client.uid != stream->client.uid ||
        change->client.gid != stream->client.gid) {
        change->asked = true;
        change->client = stream->client;
        change->sight = change->all->ops->look(change->all->ops->context, &stream->client,
                                               change->directory, false);
    }
    if (change->sight != SIGHT_YES) {
        return;
    }
    watch->root_changed = true;
    stream->root_changed = true;
    stream->due = change->now;
    activate(change->all, stream);
}

static void find_roots(struct streams *all, const char *path, size_t length, size_t parent,
                       uint64_t now)
{
    char directory[WIRE_PATH_BYTES];
    struct root_change change = {.all = all, .directory = directory, .now = now};

    if (parent < sizeof(directory)) {
        memcpy(directory, path, parent);
        directory[parent] = 0;
        route_below(&all->routes, path, length, root_changed, &change);
    }
}

void streams_event(struct streams *all, const struct device_event *event, uint64_t now)
{
    for (unsigned i = 0; i < event->files; i++) {
        const struct device_file *const file = &event->file[i];
        /* What a rename moves, and a clone copies, is the same at its new place. */
        const bool moved = event->type == DEVICE_RENAME || event->type == DEVICE_CLONE;
        const struct device_file *const about = moved ? &event->file[0] : file;
        struct finding f = {.all = all,
                            .file = file,
                            .parent = file->length,
                            .pid = event->pid,
                            .item = item_of(event, about),
                            .ino = event->type == DEVICE_CLONE && i == 1 ? 0
                                   : about->known                        ? about->ino
                                                                         : 0,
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
        switch (event->type) {
        case DEVICE_CREATE_FILE:
        case DEVICE_CREATE_DIR:
        case DEVICE_DELETE:
        case DEVICE_RENAME:
        case DEVICE_EXCHANGE:
            find_roots(all, file->path, file->length, f.parent, now);
            break;
        default:
            break;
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
            all->ops->look(all->ops->context, &stream->client, path, false) == SIGHT_YES) {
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

/* The last answers, as many files of one directory come one after the other. */
struct looked {
    const char *path;
    size_t length;
    bool asked[2];
    enum sight sight[2];
};

static enum sight look_at(const struct streams *all, const struct stream *stream,
                          struct looked *last, char *path, size_t length, bool list)
{
    const char end = path[length];

    if (last->path == NULL || last->length != length || memcmp(last->path, path, length) != 0) {
        *last = (struct looked){.path = path, .length = length};
    }
    if (!last->asked[list]) {
        path[length] = 0;
        last->sight[list] = all->ops->look(all->ops->context, &stream->client, path, list);
        last->asked[list] = true;
        path[length] = end;
    }
    return last->sight[list];
}

/* Returns false if events are left for the next batch. */
static bool put_store(const struct streams *all, const struct stream *stream, struct batch *batch)
{
    struct store *const store = stream->store;
    struct looked last = {.path = NULL};
    uint32_t done;

    qsort(store->events, store->count, sizeof(store->events[0]), by_id);
    for (done = 0; done < store->count; done++) {
        const struct stored *const from = &store->events[done];
        struct wire_event event = {.id = from->id, .ino = from->ino, .flags = from->flags};
        /* The name of a file is for those who may list its directory, or knew it. */
        const bool list = from->parent < from->length && !from->named;
        char *const path = store->text + from->text;
        size_t length = from->length;
        enum sight sight;

        if (!batch_fits(batch, length)) {
            break;
        }
        sight = look_at(all, stream, &last, path, from->parent, list);
        if (sight == SIGHT_NO) {
            if (!list || look_at(all, stream, &last, path, from->parent, false) != SIGHT_YES) {
                continue;
            }
            length = from->parent;
        }
        else if (sight == SIGHT_GONE && from->owner != stream->client.uid) {
            last.path = NULL; /* it is made shorter */
            if (from->parent == from->length || !from->named) {
                path[from->parent] = 0;
                length = nearest(all, stream, path, from->parent);
            }
        }
        else {
            batch_add(batch, &event, path, length);
            continue;
        }
        event.flags = EVENT_MUST_SCAN;
        event.ino = 0;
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

/* Their number is 0, by the documentation. */
static bool put_roots(const struct stream *stream, struct batch *batch)
{
    const struct wire_event event = {.flags = EVENT_ROOT_CHANGED};

    for (uint32_t i = 0; i < stream->count; i++) {
        const struct watch *const watch = &stream->watches[i];

        if (watch->root_changed) {
            if (!batch_fits(batch, watch->length)) {
                return false;
            }
            batch_add(batch, &event, watch->path, watch->length);
        }
    }
    return true;
}

/* The first `count` of them were told. */
static void roots_told(struct stream *stream, uint32_t count)
{
    stream->root_changed = false;
    for (uint32_t i = 0; i < stream->count; i++) {
        struct watch *const watch = &stream->watches[i];

        if (watch->root_changed && count > 0) {
            watch->root_changed = false;
            count--;
        }
        stream->root_changed |= watch->root_changed;
    }
}

/* Returns false if there is more to send. */
static bool send_batch(struct streams *all, struct stream *stream, uint64_t now)
{
    struct batch batch = {.bytes = all->out};
    bool all_of_it = true, history_done = false;
    uint32_t roots;

    batch_begin(&batch);
    if (stream->root_changed) {
        all_of_it = put_roots(stream, &batch);
    }
    roots = batch.count;
    if (all_of_it && stream->scan != 0) {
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
    roots_told(stream, roots);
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
