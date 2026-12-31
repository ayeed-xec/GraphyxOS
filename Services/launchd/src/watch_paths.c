/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "watch_paths.h"

#include "map.h"
#include "timer.h"
#include "watch_wire.h"

#include <errno.h>
#include <limits.h>
#include <string.h>

#define LOOKS_PER_TURN 64u

/* How long a path that changes during each look, or all the time, keeps its news waiting. */
#define UNSTEADY_MAX_MS 1000u
#define FRESH_MAX_MS 3000u

/* The longest tick of the times of files: FAT has two seconds, HFS+ one, exFAT 10 ms. */
#define COARSE_TICK_NS 2000000000
#define MIDDLE_TICK_NS 10000000
#define FINE_TICK_NS 1000

/*
 * A directory or file that is open for its event; paths share it. It goes with the event, and the
 * next look opens the file again: a descriptor keeps the rights that it was opened with.
 */
struct node {
    struct map_node by_file; /* unless stale */
    struct map_node by_fd;
    uint64_t device;
    uint64_t inode;
    int fd;
    bool stale; /* the next look opens the file again */
    bool remote;
    struct use *uses;
};

struct use {
    struct request *request;
    struct node *node;
    struct use *next_of_node;
    struct use **link_of_node;
    struct use *next; /* of the request */
    struct use **link;
    bool kept; /* the present look came by */
};

struct request {
    struct map_node by_id;
    uint32_t id;
    enum watch_kind kind;
    struct timer timer; /* the next look */
    struct use *uses;
    size_t nkept;

    /* What the last look found, until it is said in the next turn. */
    struct request *next_found;
    struct request **link_found; /* NULL: nothing */
    unsigned char stamp[WATCH_STAMP_BYTES];
    unsigned char *content;
    size_t length;
    bool has_content;
    bool too_large;    /* and launchd was told */
    bool fired;        /* something happened since the look began */
    bool unsteady;     /* or during it */
    uint32_t fresh_ms; /* one more change now would leave the same times; until then */
    bool poll;         /* no event tells of all changes */

    bool asked; /* launchd waits for what a look finds that begins after its request */
    bool waits; /* news are held back since then */
    uint64_t waits_since_ms;
    bool said;
    unsigned char said_stamp[WATCH_STAMP_BYTES];
    char path[];
};

struct watch_paths {
    const struct watch_ops *ops;
    struct map requests;
    struct map nodes_by_file;
    struct map nodes_by_fd;
    size_t nnodes;
    size_t nodes_max;
    struct timer_heap looks;
    struct request *found;
    int error; /* the program has to end */
    bool note_descriptors;
    unsigned char in[WATCH_WIRE_REQUEST_MAX];
    size_t in_have;
    char rest[WATCH_PATH_MAX]; /* of the path of the present look, after links */
    char joined[WATCH_PATH_MAX];
    char name[WATCH_PATH_MAX];
    unsigned char bytes[WATCH_WIRE_STATE_BYTES + WATCH_WIRE_CONTENT_MAX + 1];
};

/* ---- digests ---- */

struct digest {
    uint64_t a;
    uint64_t b;
};

/* The finaliser of SplitMix64 (public domain). */
static uint64_t mix(uint64_t value)
{
    value = (value ^ value >> 30) * 0xbf58476d1ce4e5b9u;
    value = (value ^ value >> 27) * 0x94d049bb133111ebu;
    return value ^ value >> 31;
}

static void digest_add(struct digest *digest, uint64_t value)
{
    digest->a = mix(digest->a + value + 0x9e3779b97f4a7c15u);
    digest->b = mix((digest->b ^ value) + 0xd1b54a32d192ed03u);
}

static void digest_bytes(struct digest *digest, const unsigned char *bytes, size_t length)
{
    digest_add(digest, length);
    while (length != 0) {
        size_t n = length < 8 ? length : 8;
        uint64_t value = 0;

        memcpy(&value, bytes, n);
        digest_add(digest, value);
        bytes += n;
        length -= n;
    }
}

/* Never atime: launchd or a backup that reads the file would be a change. */
static void digest_file(struct digest *digest, const struct watch_file *file)
{
    digest_add(digest, file->type);
    digest_add(digest, file->device);
    digest_add(digest, file->inode);
    digest_add(digest, file->generation);
    if (file->type == WATCH_FILE_OTHER) {
        /* What goes through a FIFO or a device is no change of the path. */
        return;
    }
    digest_add(digest, file->size);
    digest_add(digest, (uint64_t)file->modified_s);
    digest_add(digest, file->modified_ns);
    digest_add(digest, (uint64_t)file->changed_s);
    digest_add(digest, file->changed_ns);
}

struct names {
    struct digest sum; /* the order of the names does not count */
    uint64_t count;
};

static void names_add(void *arg, const char *name)
{
    struct names *names = arg;
    struct digest one = {0, 0};

    digest_bytes(&one, (const unsigned char *)name, strlen(name));
    names->sum.a += one.a;
    names->sum.b += one.b;
    names->count++;
}

/* Zeros are for "nothing there". */
static void stamp_set(unsigned char *stamp, const struct digest *digest)
{
    for (size_t i = 0; i < 8; i++) {
        stamp[i] = (unsigned char)(digest->a >> (8 * i));
        stamp[8 + i] = (unsigned char)(digest->b >> (8 * i));
    }
    stamp[0] |= 1;
}

/* ---- descriptors ---- */

static void *get(struct watch_paths *all, size_t size)
{
    void *memory = all->ops->mem.alloc(all->ops->mem.ctx, size);

    if (memory == NULL) {
        all->error = ENOMEM;
    }
    return memory;
}

static void put(struct watch_paths *all, void *memory)
{
    all->ops->mem.free(all->ops->mem.ctx, memory);
}

static uint64_t file_key(uint64_t device, uint64_t inode)
{
    return mix(device + 0x9e3779b97f4a7c15u) ^ inode;
}

static struct node *node_find(const struct watch_paths *all, const struct watch_file *file)
{
    struct map_node *at = map_first(&all->nodes_by_file, file_key(file->device, file->inode));

    for (; at != NULL; at = map_next(at)) {
        struct node *node = MAP_ENTRY(at, struct node, by_file);

        if (node->device == file->device && node->inode == file->inode) {
            return node;
        }
    }
    return NULL;
}

static void node_stale(struct watch_paths *all, struct node *node)
{
    if (!node->stale) {
        node->stale = true;
        map_remove(&all->nodes_by_file, &node->by_file);
    }
}

static void node_free(struct watch_paths *all, struct node *node)
{
    node_stale(all, node);
    map_remove(&all->nodes_by_fd, &node->by_fd);
    all->ops->close(all->ops->ctx, node->fd);
    all->nnodes--;
    put(all, node);
}

static void use_drop(struct watch_paths *all, struct use *use)
{
    struct node *node = use->node;

    *use->link = use->next;
    if (use->next != NULL) {
        use->next->link = use->link;
    }
    *use->link_of_node = use->next_of_node;
    if (use->next_of_node != NULL) {
        use->next_of_node->link_of_node = use->link_of_node;
    }
    if (node->uses == NULL) {
        node_free(all, node);
    }
    put(all, use);
}

static int node_open(struct watch_paths *all, int directory, const char *name,
                     const struct watch_file *file, struct node **out)
{
    const struct watch_ops *ops = all->ops;
    struct watch_file opened;
    struct node *node;
    int fd = -1;
    int error;

    if (all->nnodes >= all->nodes_max) {
        return EMFILE;
    }
    error = ops->open(ops->ctx, directory, name, file->type, false, &fd);
    if (error != 0) {
        return error;
    }
    error = ops->stat_open(ops->ctx, fd, &opened);
    if (error == 0 && opened.type != file->type) {
        error = EAGAIN;
    }
    /* Another file came to the name since then, one that is open already. */
    node = error == 0 ? node_find(all, &opened) : NULL;
    if (error != 0 || node != NULL) {
        ops->close(ops->ctx, fd);
        *out = node;
        return error;
    }
    node = get(all, sizeof(*node));
    if (node == NULL) {
        ops->close(ops->ctx, fd);
        return ENOMEM;
    }
    memset(node, 0, sizeof(*node));
    node->fd = fd;
    node->device = opened.device;
    node->inode = opened.inode;
    node->remote = ops->remote(ops->ctx, fd);
    map_insert(&all->nodes_by_file, &ops->mem, &node->by_file,
               file_key(opened.device, opened.inode));
    map_insert(&all->nodes_by_fd, &ops->mem, &node->by_fd, (uint64_t)fd);
    all->nnodes++;
    error = ops->arm(ops->ctx, fd);
    if (error == 0) {
        error = ops->stat_open(ops->ctx, fd, &opened);
    }
    if (error == 0 && (opened.device != file->device || opened.inode != file->inode ||
                       opened.mode != file->mode || opened.changed_s != file->changed_s ||
                       opened.changed_ns != file->changed_ns)) {
        /* Its rights may be others than those it was opened with, and no event says so. */
        node_stale(all, node);
    }
    if (error != 0) {
        node_free(all, node);
        return error;
    }
    *out = node;
    return 0;
}

/* The name in the directory was looked up as file: opens it for its events, for the request. */
static int node_use(struct watch_paths *all, struct request *r, int directory, const char *name,
                    const struct watch_file *file, struct node **out)
{
    struct node *node = node_find(all, file);
    struct use *use;
    int error = 0;

    if (node == NULL) {
        if (r->nkept >= WATCH_PATH_DESCRIPTORS_MAX) {
            return EMFILE;
        }
        error = node_open(all, directory, name, file, &node);
    }
    if (error != 0) {
        return error;
    }
    if (node->stale) {
        r->unsteady = true;
    }
    if (node->remote) {
        r->poll = true;
    }
    *out = node;
    for (use = r->uses; use != NULL && use->node != node; use = use->next) {
    }
    if ((use == NULL || !use->kept) && r->nkept >= WATCH_PATH_DESCRIPTORS_MAX) {
        if (node->uses == NULL) {
            node_free(all, node);
        }
        return EMFILE;
    }
    if (use == NULL) {
        use = get(all, sizeof(*use));
        if (use == NULL) {
            if (node->uses == NULL) {
                node_free(all, node);
            }
            return ENOMEM;
        }
        use->request = r;
        use->node = node;
        use->kept = false;
        use->next = r->uses;
        use->link = &r->uses;
        if (r->uses != NULL) {
            r->uses->link = &use->next;
        }
        r->uses = use;
        use->next_of_node = node->uses;
        use->link_of_node = &node->uses;
        if (node->uses != NULL) {
            node->uses->link_of_node = &use->next_of_node;
        }
        node->uses = use;
    }
    if (!use->kept) {
        use->kept = true;
        r->nkept++;
    }
    return 0;
}

/* ---- one look ---- */

/* Where the way to a path ended. */
struct place {
    int error;
    struct watch_file file;
    int fd;          /* of the file, or -1 */
    bool to_close;   /* fd is of this look alone */
    bool unreadable; /* the file is there, but cannot be opened */
};

static bool error_is_absence(int error)
{
    return error == ENOENT || error == ENOTDIR || error == EACCES || error == EPERM ||
           error == ELOOP || error == ENAMETOOLONG;
}

/* The kernel looks up the rest of the path, as no event comes of a part of it. */
static void look_without_events(struct watch_paths *all, struct request *r, int directory,
                                const char *rest, int error, struct place *place)
{
    const struct watch_ops *ops = all->ops;

    r->poll = true;
    if (error == EMFILE || error == ENFILE) {
        all->note_descriptors = true;
    }
    place->fd = -1;
    place->error = ops->stat_at(ops->ctx, directory, rest, true, &place->file);
    if (place->error != 0 || r->kind == WATCH_EXISTS ||
        (place->file.type != WATCH_FILE_REGULAR && place->file.type != WATCH_FILE_DIRECTORY)) {
        return;
    }
    error = ops->open(ops->ctx, directory, rest, place->file.type, true, &place->fd);
    if (error != 0) {
        place->fd = -1;
        if (error == EACCES || error == EPERM) {
            place->unreadable = true;
        }
        else {
            place->error = error;
        }
        return;
    }
    place->to_close = true;
}

/* A link: puts its target before what is left of the path. */
static int follow_link(struct watch_paths *all, int directory, const char *left)
{
    const struct watch_ops *ops = all->ops;
    size_t length = 0;
    size_t left_length = strlen(left);
    int error =
        ops->read_link(ops->ctx, directory, all->name, all->joined, sizeof(all->joined), &length);

    if (error != 0) {
        return error;
    }
    if (length == 0) {
        return ENOENT;
    }
    if (length + left_length >= sizeof(all->joined)) {
        return ENAMETOOLONG;
    }
    memcpy(all->joined + length, left, left_length + 1);
    memcpy(all->rest, all->joined, length + left_length + 1);
    return 0;
}

/* Goes from the root to the path and watches each directory before it looks into it. */
static void walk(struct watch_paths *all, struct request *r, struct place *place)
{
    const struct watch_ops *ops = all->ops;
    struct watch_file *file = &place->file;
    struct watch_file root;
    struct node *node = NULL;
    unsigned links = 0;
    char *at = all->rest;
    int root_fd;
    int directory;
    int error;

    memcpy(all->rest, r->path, strlen(r->path) + 1);
    memset(place, 0, sizeof(*place));
    place->fd = -1;
    place->error = ops->stat_at(ops->ctx, -1, "/", false, file);
    if (place->error != 0) {
        r->poll = true;
        return;
    }
    error = node_use(all, r, -1, "/", file, &node);
    if (error != 0) {
        look_without_events(all, r, -1, all->rest, error, place);
        return;
    }
    root = *file;
    root_fd = node->fd;
    directory = root_fd;
    for (;;) {
        size_t length;
        bool last;
        bool slash;
        char *start;

        at += strspn(at, "/");
        if (*at == '\0') {
            place->fd = directory;
            return;
        }
        start = at;
        length = strcspn(at, "/");
        memcpy(all->name, at, length);
        all->name[length] = '\0';
        at += length;
        slash = *at != '\0';
        last = at[strspn(at, "/")] == '\0';
        place->error = ops->stat_at(ops->ctx, directory, all->name, false, file);
        if (place->error != 0) {
            return;
        }
        if (file->type == WATCH_FILE_LINK) {
            place->error = ++links > WATCH_LINKS_MAX ? ELOOP : follow_link(all, directory, at);
            if (place->error != 0) {
                return;
            }
            at = all->rest;
            if (*at == '/') {
                directory = root_fd;
                *file = root;
            }
            continue;
        }
        if (file->type != WATCH_FILE_DIRECTORY && (!last || slash)) {
            place->error = ENOTDIR;
            return;
        }
        if (last && (r->kind == WATCH_EXISTS || file->type == WATCH_FILE_OTHER)) {
            return;
        }
        error = node_use(all, r, directory, all->name, file, &node);
        if (error != 0) {
            look_without_events(all, r, directory, start, error, place);
            return;
        }
        if (last) {
            place->fd = node->fd;
            return;
        }
        directory = node->fd;
    }
}

/*
 * How long until the tick of the time is over, in which one more change would leave the same
 * time. The real clock was read before the file was looked at.
 */
static uint32_t fresh_ms(int64_t now_s, uint32_t now_ns, int64_t s, uint32_t ns, int64_t tick_ns)
{
    int64_t age_ns;

    /* A time far from now was set by somebody, or by another machine's clock. */
    if (now_s < s - 2 || now_s > s + 2) {
        return 0;
    }
    age_ns = (now_s - s) * 1000000000 + (int64_t)now_ns - (int64_t)ns;
    return age_ns >= tick_ns ? 0 : (uint32_t)((tick_ns - age_ns) / 1000000 + 1);
}

static void find_fresh(struct request *r, const struct watch_file *file, int64_t now_s,
                       uint32_t now_ns)
{
    int64_t tick_ns = FINE_TICK_NS;
    uint32_t modified;
    uint32_t changed;

    if (file->modified_ns == 0 && file->changed_ns == 0) {
        tick_ns = COARSE_TICK_NS;
    }
    else if (file->modified_ns % MIDDLE_TICK_NS == 0 && file->changed_ns % MIDDLE_TICK_NS == 0) {
        tick_ns = MIDDLE_TICK_NS;
    }
    modified = fresh_ms(now_s, now_ns, file->modified_s, file->modified_ns, tick_ns);
    changed = fresh_ms(now_s, now_ns, file->changed_s, file->changed_ns, tick_ns);
    r->fresh_ms = modified > changed ? modified : changed;
}

static bool same_times(const struct watch_file *a, const struct watch_file *b)
{
    return a->size == b->size && a->modified_s == b->modified_s &&
           a->modified_ns == b->modified_ns && a->changed_s == b->changed_s &&
           a->changed_ns == b->changed_ns;
}

static int note(struct watch_paths *all, const struct request *r, enum watch_note code)
{
    unsigned char message[WATCH_WIRE_HEADER + 4];

    watch_wire_header(message, sizeof(message), WATCH_WIRE_NOTE, r->id);
    watch_wire_put(message + WATCH_WIRE_HEADER, code);
    return all->ops->say(all->ops->ctx, message, sizeof(message));
}

static int read_content(struct watch_paths *all, struct request *r, const struct place *place,
                        struct digest *digest)
{
    const struct watch_ops *ops = all->ops;
    /* One more, to see that no more comes. */
    int error = ops->read(ops->ctx, place->fd, all->bytes, WATCH_WIRE_CONTENT_MAX + 1, &r->length);

    if (error != 0) {
        return error;
    }
    if (r->length > WATCH_WIRE_CONTENT_MAX) {
        r->length = 0;
        error = r->too_large ? 0 : note(all, r, WATCH_NOTE_TOO_LARGE);
        r->too_large = true;
        return error;
    }
    r->too_large = false;
    r->content = get(all, r->length + 1);
    if (r->content == NULL) {
        return ENOMEM;
    }
    memcpy(r->content, all->bytes, r->length);
    r->has_content = true;
    digest_bytes(digest, r->content, r->length);
    return 0;
}

/*
 * The names in the directory. One that was opened with the right to search alone has none; it
 * is opened again a little later, for the case that its rights changed while it was opened.
 */
static int list_names(struct watch_paths *all, struct request *r, const struct place *place,
                      size_t max, struct names *names)
{
    const struct watch_ops *ops = all->ops;
    int error = ops->list(ops->ctx, place->fd, max, names_add, names);
    struct node *node;

    if (error != EACCES && error != EBADF) {
        return error;
    }
    memset(names, 0, sizeof(*names));
    r->poll = true;
    node = MAP_ENTRY(map_first(&all->nodes_by_fd, (uint64_t)place->fd), struct node, by_fd);
    if (node != NULL) {
        node_stale(all, node);
    }
    return 0;
}

/* The stamp of the file or directory. An error means that nobody knows now. */
static int measure(struct watch_paths *all, struct request *r, struct place *place)
{
    const struct watch_ops *ops = all->ops;
    struct digest digest = {0, 0};
    struct names names = {{0, 0}, 0};
    struct watch_file after;
    int64_t now_s = 0;
    uint32_t now_ns = 0;
    bool in_parts = false;
    int error = 0;

    ops->clock_real(ops->ctx, &now_s, &now_ns);
    if (place->fd >= 0) {
        /* Once more, now that its events come. */
        error = ops->stat_open(ops->ctx, place->fd, &place->file);
    }
    if (error == 0 && place->fd >= 0 && place->file.type == WATCH_FILE_DIRECTORY) {
        error = list_names(all, r, place, WATCH_NAMES_MAX, &names);
        in_parts = true;
    }
    if (error != 0) {
        return error;
    }
    digest_file(&digest, &place->file);
    if (place->file.type == WATCH_FILE_DIRECTORY) {
        digest_add(&digest, names.sum.a);
        digest_add(&digest, names.sum.b);
        digest_add(&digest, names.count);
    }
    if (r->kind == WATCH_CONTENT && place->fd >= 0 && place->file.type == WATCH_FILE_REGULAR) {
        error = read_content(all, r, place, &digest);
        in_parts = true;
    }
    if (error == 0 && in_parts) {
        error = ops->stat_open(ops->ctx, place->fd, &after);
        if (error == 0 && !same_times(&place->file, &after)) {
            r->unsteady = true;
        }
    }
    if (error != 0) {
        return error;
    }
    if (!r->has_content && place->file.type != WATCH_FILE_OTHER) {
        /* The bytes of a file say more than its times. */
        find_fresh(r, &place->file, now_s, now_ns);
    }
    stamp_set(r->stamp, &digest);
    return 0;
}

static void found_drop(struct watch_paths *all, struct request *r)
{
    if (r->link_found != NULL) {
        *r->link_found = r->next_found;
        if (r->next_found != NULL) {
            r->next_found->link_found = r->link_found;
        }
        r->link_found = NULL;
    }
    put(all, r->content);
    r->content = NULL;
    r->length = 0;
    r->has_content = false;
}

static void look_by(struct watch_paths *all, struct request *r, uint64_t deadline_ms)
{
    if (!r->timer.armed || r->timer.deadline_ms > deadline_ms) {
        timer_arm(&all->looks, &r->timer, deadline_ms);
    }
}

static void look(struct watch_paths *all, struct request *r)
{
    const struct watch_ops *ops = all->ops;
    struct place place;
    struct use *next;
    struct names names = {{0, 0}, 0};
    int error;

    r->fired = false;
    r->unsteady = false;
    r->fresh_ms = 0;
    r->poll = false;
    r->nkept = 0;
    memset(r->stamp, 0, sizeof(r->stamp));
    walk(all, r, &place);
    error = place.error;
    if (error_is_absence(error)) {
        error = 0;
    }
    else if (error == 0) {
        switch (r->kind) {
        case WATCH_EXISTS:
            r->stamp[0] = 1;
            break;
        case WATCH_NOT_EMPTY:
            if (place.file.type == WATCH_FILE_DIRECTORY && place.fd >= 0) {
                error = list_names(all, r, &place, 1, &names);
                r->stamp[0] = names.count != 0;
            }
            break;
        case WATCH_CHANGE:
        case WATCH_CONTENT:
            error = measure(all, r, &place);
            break;
        }
    }
    if (place.to_close) {
        ops->close(ops->ctx, place.fd);
    }
    /* What the look did not come by. Until now its events were wanted. */
    for (struct use *use = r->uses; use != NULL; use = next) {
        next = use->next;
        if (!use->kept) {
            use_drop(all, use);
        }
        else {
            use->kept = false;
        }
    }
    if (all->error != 0) {
        return;
    }
    if (error == EPIPE) {
        all->error = error; /* launchd is gone */
        return;
    }
    if (error != 0) {
        /* The disk or the server has a fault. That is no change of the path. */
        found_drop(all, r);
        look_by(all, r, ops->clock_ms(ops->ctx) + WATCH_POLL_MS);
        return;
    }
    r->next_found = all->found;
    r->link_found = &all->found;
    if (r->next_found != NULL) {
        r->next_found->link_found = &r->next_found;
    }
    all->found = r;
}

/* ---- what is said ---- */

static int say(struct watch_paths *all, struct request *r, enum watch_wire_type type)
{
    size_t size = WATCH_WIRE_STATE_BYTES + r->length;

    watch_wire_header(all->bytes, (uint32_t)size, type, r->id);
    memcpy(all->bytes + WATCH_WIRE_HEADER, r->stamp, WATCH_STAMP_BYTES);
    if (r->length != 0) {
        memcpy(all->bytes + WATCH_WIRE_STATE_BYTES, r->content, r->length);
    }
    memcpy(r->said_stamp, r->stamp, WATCH_STAMP_BYTES);
    r->said = true;
    return all->ops->say(all->ops->ctx, all->bytes, size);
}

/*
 * What a look found is true only when nothing happened during it: a look at half of a change
 * would make two of one. News wait for a steady look, but not without end.
 */
static int conclude(struct watch_paths *all, struct request *r, uint64_t now_ms)
{
    const bool unsteady = r->fired || r->unsteady;
    int error = 0;

    if (r->asked) {
        /* Whether the path is there has no halves: launchd does not wait for a steady look. */
        r->asked = false;
        error = say(all, r, WATCH_WIRE_LOOKED);
        if (error != 0) {
            found_drop(all, r);
            return error;
        }
    }
    if (r->poll) {
        look_by(all, r, now_ms + WATCH_POLL_MS);
    }
    if (unsteady || r->fresh_ms != 0) {
        if (!r->waits) {
            r->waits = true;
            r->waits_since_ms = now_ms;
        }
        look_by(all, r, now_ms + (unsteady ? WATCH_TOGETHER_MS : r->fresh_ms));
        if (now_ms - r->waits_since_ms < (unsteady ? UNSTEADY_MAX_MS : FRESH_MAX_MS)) {
            found_drop(all, r);
            return 0;
        }
        if (r->fresh_ms != 0 && (r->kind == WATCH_CHANGE || r->kind == WATCH_CONTENT)) {
            /* Another stamp than the same times have later, when no change can hide. */
            for (size_t i = 1; i < sizeof(r->stamp); i++) {
                r->stamp[i] ^= 0x5a;
            }
        }
    }
    r->waits = false;
    if (!r->said || memcmp(r->stamp, r->said_stamp, sizeof(r->stamp)) != 0) {
        error = say(all, r, r->has_content ? WATCH_WIRE_CONTENT : WATCH_WIRE_STATE);
    }
    found_drop(all, r);
    return error;
}

int watch_paths_turn(struct watch_paths *all, int *wait_ms)
{
    const struct watch_ops *ops = all->ops;
    uint64_t now_ms = ops->clock_ms(ops->ctx);

    while (all->error == 0 && all->found != NULL) {
        all->error = conclude(all, all->found, now_ms);
    }
    for (size_t n = 0; all->error == 0 && n < LOOKS_PER_TURN; n++) {
        struct timer *first = all->looks.first;
        bool noted = all->note_descriptors;
        struct request *r;

        if (first == NULL || first->deadline_ms > now_ms) {
            break;
        }
        timer_disarm(&all->looks, first);
        r = MAP_ENTRY(first, struct request, timer);
        look(all, r);
        if (all->error == 0 && all->note_descriptors && !noted) {
            all->error = note(all, r, WATCH_NOTE_DESCRIPTORS);
        }
    }
    *wait_ms = -1;
    if (all->found != NULL) {
        *wait_ms = 0;
    }
    else if (all->looks.first != NULL) {
        uint64_t deadline_ms = all->looks.first->deadline_ms;

        now_ms = ops->clock_ms(ops->ctx);
        *wait_ms = deadline_ms <= now_ms            ? 0
                   : deadline_ms - now_ms > INT_MAX ? INT_MAX
                                                    : (int)(deadline_ms - now_ms);
    }
    return all->error;
}

void watch_paths_event(struct watch_paths *all, int fd)
{
    struct node *node = MAP_ENTRY(map_first(&all->nodes_by_fd, (uint64_t)fd), struct node, by_fd);
    uint64_t now_ms = all->ops->clock_ms(all->ops->ctx);
    struct use *next;

    for (struct use *use = node != NULL ? node->uses : NULL; use != NULL; use = next) {
        next = use->next_of_node;
        use->request->fired = true;
        look_by(all, use->request, now_ms + WATCH_TOGETHER_MS);
        use_drop(all, use); /* the node goes with the last */
    }
}

/* ---- requests ---- */

static struct request *request_find(const struct watch_paths *all, uint32_t id)
{
    return MAP_ENTRY(map_first(&all->requests, id), struct request, by_id);
}

static void request_free(struct watch_paths *all, struct request *r)
{
    found_drop(all, r);
    timer_disarm(&all->looks, &r->timer);
    while (r->uses != NULL) {
        use_drop(all, r->uses);
    }
    map_remove(&all->requests, &r->by_id);
    put(all, r);
}

static int request_add(struct watch_paths *all, uint32_t id, const unsigned char *body,
                       size_t length)
{
    struct request *r;
    uint32_t kind;

    if (length < 5 || id == 0 || request_find(all, id) != NULL) {
        return EPROTO;
    }
    kind = watch_wire_get(body);
    body += 4;
    length -= 4;
    if (kind < WATCH_CHANGE || kind > WATCH_CONTENT || body[0] != '/' ||
        memchr(body, '\0', length) != NULL) {
        return EPROTO;
    }
    r = get(all, sizeof(*r) + length + 1);
    if (r == NULL) {
        return ENOMEM;
    }
    memset(r, 0, sizeof(*r));
    r->id = id;
    r->kind = (enum watch_kind)kind;
    memcpy(r->path, body, length);
    r->path[length] = '\0';
    map_insert(&all->requests, &all->ops->mem, &r->by_id, id);
    look_by(all, r, all->ops->clock_ms(all->ops->ctx));
    return 0;
}

static int message_take(struct watch_paths *all, uint32_t type, uint32_t id,
                        const unsigned char *body, size_t length)
{
    unsigned char answer[WATCH_WIRE_HEADER];
    struct request *r;

    if (type == WATCH_WIRE_WATCH) {
        return request_add(all, id, body, length);
    }
    r = request_find(all, id);
    if (type == WATCH_WIRE_LOOK && length == 0 && r != NULL &&
        (r->kind == WATCH_EXISTS || r->kind == WATCH_NOT_EMPTY)) {
        /* What a look found before now is not what is asked for. */
        found_drop(all, r);
        r->asked = true;
        look_by(all, r, all->ops->clock_ms(all->ops->ctx));
        return 0;
    }
    if (type != WATCH_WIRE_FORGET || length != 0 || r == NULL) {
        return EPROTO;
    }
    request_free(all, r);
    watch_wire_header(answer, sizeof(answer), WATCH_WIRE_FORGOTTEN, id);
    return all->ops->say(all->ops->ctx, answer, sizeof(answer));
}

int watch_paths_take(struct watch_paths *all, const unsigned char *bytes, size_t length)
{
    while (length != 0 && all->error == 0) {
        size_t need = all->in_have < 4 ? 4 : 4 + (size_t)watch_wire_get(all->in);
        size_t n;

        n = need - all->in_have < length ? need - all->in_have : length;
        memcpy(all->in + all->in_have, bytes, n);
        all->in_have += n;
        bytes += n;
        length -= n;
        if (all->in_have == 4) {
            uint32_t size = watch_wire_get(all->in);

            if (size < WATCH_WIRE_HEADER - 4 || size > sizeof(all->in) - 4) {
                all->error = EPROTO;
            }
        }
        else if (all->in_have == need && need > 4) {
            all->in_have = 0;
            all->error = message_take(all, watch_wire_get(all->in + 4), watch_wire_get(all->in + 8),
                                      all->in + WATCH_WIRE_HEADER, need - WATCH_WIRE_HEADER);
        }
    }
    return all->error;
}

struct watch_paths *watch_paths_make(const struct watch_ops *ops, size_t descriptors)
{
    struct watch_paths *all = ops->mem.alloc(ops->mem.ctx, sizeof(*all));

    if (all == NULL) {
        return NULL;
    }
    memset(all, 0, sizeof(*all));
    all->ops = ops;
    all->nodes_max =
        descriptors > WATCH_DESCRIPTORS_SPARE ? descriptors - WATCH_DESCRIPTORS_SPARE : 0;
    return all;
}

void watch_paths_free(struct watch_paths *all)
{
    struct map_node *at;

    while ((at = map_any(&all->requests)) != NULL) {
        request_free(all, MAP_ENTRY(at, struct request, by_id));
    }
    map_free(&all->requests, &all->ops->mem);
    map_free(&all->nodes_by_file, &all->ops->mem);
    map_free(&all->nodes_by_fd, &all->ops->mem);
    put(all, all);
}
