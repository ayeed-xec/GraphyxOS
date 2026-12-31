/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The sockets of jobs, from the property list to the process that asks for them. Every
 * descriptor of the Sockets key is a slot: launchd_sockets makes what a slot asks for and
 * launchd keeps it until the job is unloaded (Docs/spec/launchd.md, "Sockets").
 *
 * The slots of a service outlive it when paths have to be removed. Then they wait in the queue
 * of their uid like a service whose sockets are to be made.
 */

#include "sockets.h"

#include "demand.h"
#include "platform.h"
#include "process.h"
#include "sockets_wire.h"
#include "usage.h"

#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

/* ---- the property list ---- */

struct parser {
    const struct alloc *mem;
    struct log *log;
    const char *label;
    const char *name; /* of the socket */
    bool root;
    struct socket_def *defs;
    size_t count;
};

static char *copy_text(const struct alloc *mem, const char *text)
{
    size_t size = strlen(text) + 1;
    char *copy = mem->alloc(mem->ctx, size);

    if (copy != NULL) {
        memcpy(copy, text, size);
    }
    return copy;
}

static void def_clear(const struct alloc *mem, struct socket_def *def)
{
    mem->free(mem->ctx, def->name);
    mem->free(mem->ctx, def->node);
    mem->free(mem->ctx, def->service);
    mem->free(mem->ctx, def->path);
}

void sockets_defs_free(const struct alloc *mem, struct socket_def *defs, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        def_clear(mem, &defs[i]);
    }
    mem->free(mem->ctx, defs);
}

/* Says what is wrong with a key. What it means for the socket is up to the caller. */
static int refuse(const struct parser *p, const char *key, const char *what)
{
    log_message(p->log, LOG_ERROR, "%s: Sockets %s: %s: %s", p->label, p->name, key, what);
    return EINVAL;
}

/* The bytes of a string that is one: not empty, shorter than max, and without a NUL. */
static const char *text_of(const struct plist *value, size_t max)
{
    if (value->type != PLIST_STRING || value->u.string.len == 0 || value->u.string.len >= max ||
        memchr(value->u.string.bytes, '\0', value->u.string.len) != NULL) {
        return NULL;
    }
    return value->u.string.bytes;
}

static int parse_text(const struct parser *p, const char *key, const struct plist *value,
                      size_t max, char **out)
{
    const char *text = text_of(value, max);

    if (text == NULL) {
        return refuse(p, key, "not a string of an allowed length");
    }
    *out = copy_text(p->mem, text);
    return *out == NULL ? ENOMEM : 0;
}

struct word {
    const char *text;
    int value;
};

static int parse_word(const struct parser *p, const char *key, const struct plist *value,
                      const struct word *words, size_t count, int *out)
{
    const char *text = text_of(value, 32);

    for (size_t i = 0; text != NULL && i < count; i++) {
        if (strcmp(text, words[i].text) == 0) {
            *out = words[i].value;
            return 0;
        }
    }
    return refuse(p, key, "not one of its values");
}

static int parse_number(const struct parser *p, const char *key, const struct plist *value,
                        int64_t max, int64_t *out)
{
    if (value->type != PLIST_INTEGER || value->u.integer < 0 || value->u.integer > max) {
        return refuse(p, key, "not a number in its range");
    }
    *out = value->u.integer;
    return 0;
}

static int parse_service(const struct parser *p, const char *key, const struct plist *value,
                         char **out)
{
    char port[8];
    int64_t number;
    int error;

    if (value->type != PLIST_INTEGER) {
        return parse_text(p, key, value, SOCKET_SERVICE_MAX, out);
    }
    error = parse_number(p, key, value, 65535, &number);
    if (error != 0) {
        return error;
    }
    (void)snprintf(port, sizeof(port), "%d", (int)number);
    *out = copy_text(p->mem, port);
    return *out == NULL ? ENOMEM : 0;
}

static int parse_path(const struct parser *p, const char *key, const struct plist *value,
                      char **out)
{
    const char *path = text_of(value, SOCKET_PATH_MAX);
    const char *last;

    if (path == NULL || path[0] != '/') {
        return refuse(p, key, "not an absolute path of at most 103 bytes");
    }
    last = strrchr(path, '/') + 1;
    if (last[0] == '\0' || strcmp(last, ".") == 0 || strcmp(last, "..") == 0) {
        return refuse(p, key, "names a directory");
    }
    *out = copy_text(p->mem, path);
    return *out == NULL ? ENOMEM : 0;
}

/* The uid or gid -1 means none. */
#define ID_MAX (UINT32_MAX - 1)
/* Property lists write the mode as stat(2) gives it: the type of the file is in it. */
#define MODE_AND_TYPE_MAX 0177777

/* What the keys of a dictionary said, for what follows from several of them. */
struct seen {
    bool type;
    bool family;
    bool elsewhere; /* SecureSocketWithKey: the path would be launchd's choice */
};

static int parse_key(const struct parser *p, const char *key, const struct plist *value,
                     struct socket_def *def, struct seen *seen)
{
    static const struct word types[] = {
        {"stream", SOCKET_STREAM},
        {"dgram", SOCKET_DATAGRAM},
        {"seqpacket", SOCKET_SEQPACKET},
    };
    static const struct word families[] = {
        {"IPv4", SOCKET_IPV4},
        {"IPv6", SOCKET_IPV6},
        {"IPv4v6", SOCKET_IPV4V6},
        {"Unix", SOCKET_UNIX},
    };
    static const struct word protocols[] = {{"TCP", IPPROTO_TCP}, {"UDP", IPPROTO_UDP}};
    int word = 0;
    int64_t number = 0;
    int error;

    if (strcmp(key, "SockType") == 0) {
        error = parse_word(p, key, value, types, 3, &word);
        def->type = (enum socket_type)word;
        seen->type = true;
        return error;
    }
    if (strcmp(key, "SockFamily") == 0) {
        error = parse_word(p, key, value, families, 4, &word);
        def->family = (enum socket_family)word;
        seen->family = true;
        return error;
    }
    if (strcmp(key, "SockProtocol") == 0) {
        return parse_word(p, key, value, protocols, 2, &def->protocol);
    }
    if (strcmp(key, "SockPassive") == 0) {
        if (value->type != PLIST_BOOL) {
            return refuse(p, key, "not a boolean");
        }
        def->connects = !value->u.boolean;
        return 0;
    }
    if (strcmp(key, "SockNodeName") == 0) {
        return parse_text(p, key, value, SOCKET_NODE_MAX, &def->node);
    }
    if (strcmp(key, "SockServiceName") == 0) {
        return parse_service(p, key, value, &def->service);
    }
    if (strcmp(key, "SockPathName") == 0) {
        return parse_path(p, key, value, &def->path);
    }
    if (strcmp(key, "SockPathMode") == 0) {
        error = parse_number(p, key, value, MODE_AND_TYPE_MAX, &number);
        def->mode_set = error == 0;
        def->mode = (uint32_t)number & 0777;
        return error;
    }
    if (strcmp(key, "SockPathOwner") == 0 || strcmp(key, "SockPathGroup") == 0) {
        error = parse_number(p, key, value, ID_MAX, &number);
        if (error == 0 && !p->root) {
            (void)refuse(p, key, "only for a job of the system; ignored");
        }
        else if (error == 0 && key[8] == 'O') {
            def->owner_set = true;
            def->owner = (uid_t)number;
        }
        else if (error == 0) {
            def->group_set = true;
            def->group = (gid_t)number;
        }
        return error;
    }
    if (strcmp(key, "SecureSocketWithKey") == 0) {
        seen->elsewhere = true;
    }
    (void)refuse(p, key, "not supported; ignored");
    return 0;
}

/* What the keys mean together. */
static int settle(const struct parser *p, struct socket_def *def, const struct seen *seen)
{
    if (def->path != NULL && !seen->family) {
        def->family = SOCKET_UNIX;
    }
    if ((def->path != NULL) != (def->family == SOCKET_UNIX)) {
        return refuse(p, "SockPathName", "does not go with SockFamily");
    }
    if (def->path != NULL) {
        if (def->node != NULL || def->service != NULL || def->protocol != 0) {
            return refuse(p, "SockPathName", "does not go with a host, a service or a protocol");
        }
        return 0;
    }
    if (seen->elsewhere) {
        /* Without it this would be a port that is open to the network. */
        return refuse(p, "SecureSocketWithKey", "there is no path");
    }
    if (def->protocol == IPPROTO_UDP && !seen->type) {
        def->type = SOCKET_DATAGRAM;
    }
    if (def->protocol != 0 &&
        def->type != (def->protocol == IPPROTO_UDP ? SOCKET_DATAGRAM : SOCKET_STREAM)) {
        return refuse(p, "SockProtocol", "does not go with SockType");
    }
    if (def->connects && (def->node == NULL || def->service == NULL)) {
        return refuse(p, "SockPassive", "nothing to connect to");
    }
    return 0;
}

/* Only ENOMEM is an error of the whole. */
static int parse_socket(struct parser *p, const struct plist *value)
{
    struct socket_def def;
    struct seen seen = {false, false, false};
    struct socket_def *grown;
    int error = 0;

    if (value->type != PLIST_DICT) {
        (void)refuse(p, "value", "not a dictionary; ignored");
        return 0;
    }
    if (p->count == JOB_SOCKETS_MAX) {
        (void)refuse(p, "value", "the job has too many sockets; ignored");
        return 0;
    }
    memset(&def, 0, sizeof(def));
    def.type = SOCKET_STREAM;
    for (size_t i = 0; error == 0 && i < value->u.dict.count; i++) {
        const char *key = value->u.dict.keys[i];

        /* The parser lets no key through twice, so no text is lost. */
        error = parse_key(p, key, value->u.dict.values[i], &def, &seen);
    }
    if (error == 0) {
        error = settle(p, &def, &seen);
    }
    if (error == 0) {
        def.name = copy_text(p->mem, p->name);
        grown = def.name == NULL
                    ? NULL
                    : p->mem->realloc(p->mem->ctx, p->defs, (p->count + 1) * sizeof(*p->defs));
        if (grown != NULL) {
            grown[p->count++] = def;
            p->defs = grown;
            return 0;
        }
        error = ENOMEM;
    }
    def_clear(p->mem, &def);
    if (error == ENOMEM) {
        return ENOMEM;
    }
    (void)refuse(p, "value", "this socket is not made");
    return 0;
}

int sockets_parse(const struct alloc *mem, struct log *log, const char *label, bool root,
                  const struct plist *value, struct socket_def **defs, size_t *count)
{
    struct parser p = {mem, log, label, "", root, NULL, 0};
    int error = 0;

    *defs = NULL;
    *count = 0;
    if (value->type != PLIST_DICT) {
        log_message(log, LOG_ERROR, "%s: Sockets: key is not a dictionary; ignored", label);
        return 0;
    }
    for (size_t i = 0; error == 0 && i < value->u.dict.count; i++) {
        const struct plist *item = value->u.dict.values[i];
        size_t length;

        p.name = value->u.dict.keys[i];
        length = strlen(p.name);
        if (length == 0 || length >= SOCKET_NAME_MAX) {
            log_message(log, LOG_ERROR, "%s: Sockets: a name of %zu bytes; ignored", label, length);
        }
        else if (item->type != PLIST_ARRAY) {
            error = parse_socket(&p, item);
        }
        else {
            for (size_t j = 0; error == 0 && j < item->u.array.count; j++) {
                error = parse_socket(&p, item->u.array.items[j]);
            }
        }
    }
    if (error != 0) {
        sockets_defs_free(mem, p.defs, p.count);
        return error;
    }
    *defs = p.defs;
    *count = p.count;
    return 0;
}

/* ---- the engine ---- */

#define PROGRAMS_MAX 8u
#define PROGRAM_MS 30000u
/* What one turn of the loop starts or gives up. */
#define PUMP_TURNS 16u
/* A program that was killed and is still there after so long waits for a dead disk. */
#define STUCK_MS 5000u
#define PAUSE_MAX_S 60u
#define SHORTAGE_PAUSE_MS 1000u
/* An answer is read by itself, so this is all that a program that keeps to the rules says. */
#define INPUT_TURNS (JOB_SOCKETS_MAX + 2)

enum timer_kind {
    TIMER_PUMP,    /* the engine's: programs may be started */
    TIMER_RETRY,   /* of a service_sockets: what failed is tried again */
    TIMER_PROGRAM, /* of a socket_user: the program took too long */
};

struct socket_timer {
    struct timer timer;
    enum timer_kind kind;
};

enum slot_state {
    SLOT_WANTED, /* never tried */
    SLOT_FAILED,
    SLOT_MADE,
    SLOT_ABSENT, /* the machine has no such family, and the other one was made */
};

struct slot {
    const struct socket_def *def; /* until the service is gone */
    char *path;                   /* one that has to be removed, or NULL; in the same block */
    enum socket_family family;
    enum slot_state state;
    bool asked;   /* the program that runs now has not answered for it */
    bool counted; /* in the limits */
    bool watched; /* until it was reported or taken back */
    int descriptor;
    int error;
    int logged;        /* the error that the log has already */
    uint64_t given_to; /* service.starts of the process that asked last; 0: none */
    uint64_t device;
    uint64_t inode;
};

struct service_sockets {
    struct service *svc; /* NULL: unloaded */
    struct socket_user *user;
    struct service_sockets *next; /* these three: in the queue of the user */
    struct service_sockets *previous;
    bool queued;
    struct service_sockets *failed_next; /* these two: of those with a slot that failed */
    struct service_sockets **failed_link;
    struct socket_timer retry;
    unsigned pause_s; /* before the last retry */
    size_t after;     /* the slot that a slow one of the last attempt was; others go first */
    size_t taken;     /* slots that count */
    bool begun;       /* an attempt was asked for, and not put off because it is disabled */
    bool ready;       /* and is over */
    bool removing;    /* only its paths are left to be done */
    size_t nslots;
    struct slot slots[];
};

/* One uid, with its queue and the program that works for it. */
struct socket_user {
    struct map_node by_uid;
    uid_t uid;
    size_t users; /* service_sockets that point here */
    struct service_sockets *first;
    struct service_sockets *last;
    struct socket_user *next; /* these three: of those that wait for a program */
    struct socket_user *previous;
    bool waiting;

    pid_t pid; /* 0: none; until it is reaped */
    struct map_node by_pid;
    struct map_node by_channel;
    int channel;                /* -1 once it is closed */
    struct service_sockets *of; /* what it still has to answer for, or NULL */
    struct socket_timer timer;
    bool killed;
    bool stuck;
    unsigned char *request;
    size_t length;
    size_t sent;
    size_t pending;                            /* answers that are missing */
    unsigned char input[SOCKETS_ANSWER_BYTES]; /* the part of an answer that is there */
    size_t ninput;
    int descriptor; /* that came with it, or -1 */
};

struct socket_engine {
    struct map users;
    struct map by_pid;
    struct map by_channel;
    struct socket_user *first; /* that wait for a program, in turns */
    struct socket_user *last;
    size_t programs; /* that run and are not stuck */
    size_t for_root; /* 0 or 1 of them */
    size_t taken;    /* slots that count, of all services */
    struct service_sockets *failed;
    bool mounts; /* while there are any of these */
    struct socket_timer pump;
    bool paused; /* pump is armed for the end of a shortage */
    bool stopped;
};

static uint64_t clock_now(const struct runtime *rt)
{
    return rt->platform->clock_monotonic_ms(rt->platform->ctx);
}

static void arm(struct runtime *rt, struct socket_timer *timer, enum timer_kind kind,
                uint64_t deadline_ms)
{
    timer->kind = kind;
    timer->timer.event = TIMER_SOCKETS;
    timer_arm(&rt->timers, &timer->timer, deadline_ms);
}

/*
 * Programs are started from the timer alone: a load has nothing to undo when there is no
 * process for one, and never tells the runtime that sockets are ready within itself.
 */
static void pump_soon(struct runtime *rt)
{
    struct socket_engine *e = rt->sockets;

    if (!e->stopped && !e->paused && e->first != NULL) {
        arm(rt, &e->pump, TIMER_PUMP, clock_now(rt));
    }
}

static void close_descriptor(const struct runtime *rt, int descriptor)
{
    rt->platform->descriptor_close(rt->platform->ctx, descriptor);
}

/* ---- queues ---- */

static void user_wait(struct runtime *rt, struct socket_user *user)
{
    struct socket_engine *e = rt->sockets;

    if (user->waiting || user->first == NULL || (user->pid != 0 && !user->stuck)) {
        return;
    }
    user->waiting = true;
    if (user->uid == 0) {
        /* The system does not wait for the names that users look up. */
        user->previous = NULL;
        user->next = e->first;
        *(e->first != NULL ? &e->first->previous : &e->last) = user;
        e->first = user;
    }
    else {
        user->next = NULL;
        user->previous = e->last;
        *(e->last != NULL ? &e->last->next : &e->first) = user;
        e->last = user;
    }
}

static void user_leave(struct runtime *rt, struct socket_user *user)
{
    struct socket_engine *e = rt->sockets;

    if (user->waiting) {
        user->waiting = false;
        *(user->previous != NULL ? &user->previous->next : &e->first) = user->next;
        *(user->next != NULL ? &user->next->previous : &e->last) = user->previous;
    }
}

static void enqueue(struct runtime *rt, struct service_sockets *ss, bool front)
{
    struct socket_user *user = ss->user;

    if (ss->queued) {
        return;
    }
    ss->queued = true;
    ss->next = front ? user->first : NULL;
    ss->previous = front ? NULL : user->last;
    *(ss->next != NULL ? &ss->next->previous : &user->last) = ss;
    *(ss->previous != NULL ? &ss->previous->next : &user->first) = ss;
    user_wait(rt, user);
    pump_soon(rt);
}

static void dequeue(struct runtime *rt, struct service_sockets *ss)
{
    struct socket_user *user = ss->user;

    if (!ss->queued) {
        return;
    }
    ss->queued = false;
    *(ss->previous != NULL ? &ss->previous->next : &user->first) = ss->next;
    *(ss->next != NULL ? &ss->next->previous : &user->last) = ss->previous;
    if (user->first == NULL) {
        user_leave(rt, user);
    }
}

static void user_release(struct runtime *rt, struct socket_user *user)
{
    if (user->users == 0 && user->pid == 0) {
        map_remove(&rt->sockets->users, &user->by_uid);
        rt->mem.free(rt->mem.ctx, user);
    }
}

/* A mount can bring the path that a socket needs. */
static void follow_mounts(struct runtime *rt)
{
    bool wanted = rt->sockets->failed != NULL;

    if (rt->sockets->mounts != wanted) {
        rt->sockets->mounts = wanted;
        runtime_watch_mounts(rt, wanted);
    }
}

static void unlink_failed(struct service_sockets *ss)
{
    if (ss->failed_link != NULL) {
        *ss->failed_link = ss->failed_next;
        if (ss->failed_next != NULL) {
            ss->failed_next->failed_link = ss->failed_link;
        }
        ss->failed_link = NULL;
    }
}

/* It is in no queue and no program works on it. */
static void free_sockets(struct runtime *rt, struct service_sockets *ss)
{
    struct socket_user *user = ss->user;

    unlink_failed(ss);
    follow_mounts(rt);
    timer_disarm(&rt->timers, &ss->retry.timer);
    rt->mem.free(rt->mem.ctx, ss);
    user->users--;
    user_release(rt, user);
}

/* ---- slots ---- */

static void give_up_place(struct runtime *rt, struct service_sockets *ss, struct slot *slot)
{
    if (slot->counted) {
        slot->counted = false;
        ss->taken--;
        rt->sockets->taken--;
        if (ss->svc != NULL && ss->svc->usage != NULL) {
            ss->svc->usage->descriptors--;
        }
    }
}

/* False when the job, its user or all jobs have as many as they may. */
static bool take_place(struct runtime *rt, struct service_sockets *ss, struct slot *slot)
{
    struct usage *usage = ss->svc->usage;

    if (ss->taken >= JOB_SOCKETS_MAX || rt->sockets->taken >= SOCKETS_MAX ||
        (usage != NULL && usage->uid != 0 && usage->descriptors >= USER_SOCKETS_MAX)) {
        return false;
    }
    slot->counted = true;
    ss->taken++;
    rt->sockets->taken++;
    if (usage != NULL) {
        usage->descriptors++;
    }
    return true;
}

static void slot_fail(struct runtime *rt, struct service_sockets *ss, struct slot *slot, int error)
{
    slot->asked = false;
    slot->state = SLOT_FAILED;
    slot->error = error;
    give_up_place(rt, ss, slot);
}

/*
 * The state loaded is the only one in which a connection has to start the job. In every
 * other one the job has a process, or its start is decided, or it may not start; a report
 * would come again and again and change nothing.
 */
static bool may_watch(const struct runtime *rt, const struct service *svc)
{
    return svc != NULL && svc->state == STATE_LOADED && svc->pid <= 0 && !svc->halted &&
           !svc->spent && !service_disabled(svc) && !rt->shutting_down && !rt->sockets->stopped;
}

static void update_watches(struct runtime *rt, struct service_sockets *ss)
{
    const struct platform *p = rt->platform;
    bool on = may_watch(rt, ss->svc);

    for (size_t i = 0; i < ss->nslots; i++) {
        struct slot *slot = &ss->slots[i];
        /* The end of a connection stays to be read for ever; the job knows of it by now. */
        bool want = on && !(slot->def->connects && slot->given_to != 0);
        int error;

        if (slot->state != SLOT_MADE || slot->watched == want) {
            continue;
        }
        slot->watched = want;
        if (!want) {
            p->socket_unwatch(p->ctx, slot->descriptor);
            continue;
        }
        error = p->socket_watch(p->ctx, slot->descriptor, ss->svc->id);
        if (error != 0) {
            slot->watched = false;
            log_message_for(&rt->log, usage_owner(ss->svc), LOG_ERROR,
                            "%s: Sockets %s: cannot wait for a connection: %d", ss->svc->def.label,
                            slot->def->name, error);
            if (!ss->retry.timer.armed) {
                arm(rt, &ss->retry, TIMER_RETRY, clock_now(rt) + SHORTAGE_PAUSE_MS);
            }
        }
    }
}

/* ---- attempts ---- */

static bool has_failed(const struct service_sockets *ss)
{
    for (size_t i = 0; i < ss->nslots; i++) {
        if (ss->slots[i].state == SLOT_FAILED || ss->slots[i].state == SLOT_WANTED) {
            return true;
        }
    }
    return false;
}

/* The service is gone and no program works for it: only its paths are left. */
static void finish_unloaded(struct runtime *rt, struct service_sockets *ss)
{
    bool paths = false;

    for (size_t i = 0; i < ss->nslots; i++) {
        paths = paths || (ss->slots[i].state == SLOT_MADE && ss->slots[i].path != NULL);
    }
    if (!paths || rt->sockets->stopped) {
        free_sockets(rt, ss);
        return;
    }
    ss->removing = true;
    /* Before the same job is loaded again and wants the same path. */
    enqueue(rt, ss, true);
}

/* Without a family there are two slots in a row, and one of them is enough. */
static void find_absent(struct service_sockets *ss)
{
    for (size_t i = 0; i + 1 < ss->nslots; i++) {
        struct slot *pair = &ss->slots[i];

        if (pair[0].def != pair[1].def) {
            continue;
        }
        for (size_t k = 0; k < 2; k++) {
            if (pair[k].state == SLOT_FAILED && pair[k].error == EAFNOSUPPORT &&
                pair[1 - k].state == SLOT_MADE) {
                pair[k].state = SLOT_ABSENT;
                pair[k].error = 0;
            }
        }
    }
}

/* Every slot has an answer or an error. The runtime may start the job within this. */
static void attempt_over(struct runtime *rt, struct service_sockets *ss)
{
    struct service *svc = ss->svc;

    if (svc == NULL) {
        finish_unloaded(rt, ss);
        return;
    }
    find_absent(ss);
    unlink_failed(ss);
    if (has_failed(ss)) {
        ss->failed_next = rt->sockets->failed;
        ss->failed_link = &rt->sockets->failed;
        if (ss->failed_next != NULL) {
            ss->failed_next->failed_link = &ss->failed_next;
        }
        rt->sockets->failed = ss;
        ss->pause_s = ss->pause_s == 0                 ? 1
                      : ss->pause_s >= PAUSE_MAX_S / 2 ? PAUSE_MAX_S
                                                       : ss->pause_s * 2;
        arm(rt, &ss->retry, TIMER_RETRY, clock_now(rt) + ss->pause_s * 1000ull);
    }
    else {
        ss->pause_s = 0;
        timer_disarm(&rt->timers, &ss->retry.timer);
    }
    follow_mounts(rt);
    for (size_t i = 0; i < ss->nslots; i++) {
        struct slot *slot = &ss->slots[i];

        if (slot->error != 0 && slot->error != slot->logged) {
            log_message_for(&rt->log, usage_owner(svc), LOG_ERROR,
                            "%s: Sockets %s: cannot make it: %d", svc->def.label, slot->def->name,
                            slot->error);
        }
        slot->logged = slot->error;
    }
    update_watches(rt, ss);
    if (!ss->ready) {
        ss->ready = true;
        runtime_sockets_ready(rt, svc);
    }
}

/* What can wait for a disk or a network. Those that cannot are made before them. */
static bool slow(const struct slot *slot)
{
    return slot->def->node != NULL || slot->def->path != NULL;
}

/* The slots in the order in which they are asked for, for at from 0 to 2 * nslots - 1. */
static struct slot *in_order(struct service_sockets *ss, size_t at)
{
    size_t index = at < ss->nslots ? at : (ss->after + at) % ss->nslots;
    struct slot *slot = &ss->slots[index];

    return slow(slot) == (at >= ss->nslots) ? slot : NULL;
}

static size_t collect_removals(const struct service_sockets *ss, struct socket_entry *entries)
{
    size_t count = 0;

    for (size_t i = 0; i < ss->nslots && count < JOB_SOCKETS_MAX; i++) {
        const struct slot *slot = &ss->slots[i];

        if (slot->state == SLOT_MADE && slot->path != NULL) {
            struct socket_entry *entry = &entries[count++];

            memset(entry, 0, sizeof(*entry));
            entry->id = (uint32_t)i;
            entry->type = SOCKET_STREAM;
            entry->family = SOCKET_UNIX;
            entry->path = slot->path;
            entry->device = slot->device;
            entry->inode = slot->inode;
        }
    }
    return count;
}

/* Counts what it asks for; a slot without room fails here. */
static size_t collect_wanted(struct runtime *rt, struct service_sockets *ss,
                             struct socket_entry *entries)
{
    size_t asked = 0;

    for (size_t at = 0; at < 2 * ss->nslots; at++) {
        struct slot *slot = in_order(ss, at);
        const struct socket_def *def = slot != NULL ? slot->def : NULL;
        struct socket_entry *entry = &entries[asked];

        if (slot == NULL || (slot->state != SLOT_FAILED && slot->state != SLOT_WANTED)) {
            continue;
        }
        if (!take_place(rt, ss, slot)) {
            slot_fail(rt, ss, slot, EMFILE);
            continue;
        }
        memset(entry, 0, sizeof(*entry));
        entry->id = (uint32_t)(slot - ss->slots);
        entry->type = def->type;
        entry->family = slot->family;
        entry->protocol = def->protocol;
        entry->connects = def->connects;
        entry->node = def->node;
        entry->service = def->service;
        entry->path = def->path;
        entry->mode_set = def->mode_set;
        entry->mode = def->mode;
        entry->owner_set = def->owner_set;
        entry->owner = def->owner;
        entry->group_set = def->group_set;
        entry->group = def->group;
        slot->asked = true;
        asked++;
    }
    return asked;
}

static void fail_asked(struct runtime *rt, struct service_sockets *ss, int error)
{
    for (size_t i = 0; i < ss->nslots; i++) {
        if (ss->slots[i].asked) {
            slot_fail(rt, ss, &ss->slots[i], error);
        }
    }
}

/* ---- the program ---- */

static void close_channel(struct runtime *rt, struct socket_user *user)
{
    if (user->descriptor >= 0) {
        close_descriptor(rt, user->descriptor);
        user->descriptor = -1;
    }
    user->ninput = 0;
    rt->mem.free(rt->mem.ctx, user->request);
    user->request = NULL;
    if (user->channel >= 0) {
        map_remove(&rt->sockets->by_channel, &user->by_channel);
        rt->platform->helper_close(rt->platform->ctx, user->channel);
        user->channel = -1;
    }
}

/* There is nothing more to say. The program ends by itself, or its timer ends it. */
static void end_talk(struct runtime *rt, struct socket_user *user, int error)
{
    struct service_sockets *ss = user->of;

    user->of = NULL;
    close_channel(rt, user);
    if (ss != NULL && ss->removing) {
        free_sockets(rt, ss);
    }
    else if (ss != NULL) {
        if (error == ETIMEDOUT) {
            for (size_t at = 0; ss->svc != NULL && at < 2 * ss->nslots; at++) {
                const struct slot *slot = in_order(ss, at);

                if (slot != NULL && slot->asked) {
                    /* It waits for this one, so the others have their turn first. */
                    ss->after = (size_t)(slot - ss->slots) + 1;
                    break;
                }
            }
        }
        fail_asked(rt, ss, error);
        attempt_over(rt, ss);
    }
}

static void kill_program(struct runtime *rt, struct socket_user *user)
{
    if (!user->killed) {
        user->killed = true;
        (void)rt->platform->kill_pid(rt->platform->ctx, user->pid, SIGKILL);
        arm(rt, &user->timer, TIMER_PROGRAM, clock_now(rt) + STUCK_MS);
    }
}

static void send_request(struct runtime *rt, struct socket_user *user)
{
    const struct platform *p = rt->platform;

    while (user->request != NULL && user->sent < user->length) {
        size_t sent = 0;

        /* An error is seen again when the channel is read. */
        if (p->helper_send(p->ctx, user->channel, user->request + user->sent,
                           user->length - user->sent, &sent) != 0 ||
            sent == 0) {
            return;
        }
        user->sent += sent;
    }
    rt->mem.free(rt->mem.ctx, user->request);
    user->request = NULL;
}

/* Takes the answer that is complete. False: the program does not keep to the protocol. */
static bool take_answer(struct runtime *rt, struct socket_user *user)
{
    struct service_sockets *ss = user->of;
    struct socket_answer answer;
    struct slot *slot;

    if (ss == NULL || ss->removing || !socket_answer_decode(user->input, &answer) ||
        answer.id >= ss->nslots || !ss->slots[answer.id].asked ||
        (answer.error != 0 && user->descriptor >= 0)) {
        return false;
    }
    slot = &ss->slots[answer.id];
    user->ninput = 0;
    user->pending--;
    if (answer.error == 0 && user->descriptor < 0) {
        /* It came without: a kernel may drop one that finds no room in launchd. */
        answer.error = EMFILE;
    }
    if (answer.error != 0) {
        slot_fail(rt, ss, slot, answer.error);
        return true;
    }
    slot->asked = false;
    slot->state = SLOT_MADE;
    slot->error = 0;
    slot->device = answer.device;
    slot->inode = answer.inode;
    if (ss->svc != NULL) {
        slot->descriptor = user->descriptor;
    }
    else {
        close_descriptor(rt, user->descriptor);
    }
    user->descriptor = -1;
    return true;
}

/* Keeps the one that belongs to the answer and closes the others. False: there are others. */
static bool take_descriptors(struct runtime *rt, struct socket_user *user, const int *descriptors,
                             size_t count)
{
    bool good = true;

    for (size_t i = 0; i < count; i++) {
        if (user->descriptor < 0) {
            user->descriptor = descriptors[i];
        }
        else {
            close_descriptor(rt, descriptors[i]);
            good = false;
        }
    }
    return good;
}

/*
 * Takes what the program has said. ended: its process is gone, so what is not there now never
 * comes.
 *
 * No more than the rest of one answer is read at a time. So a descriptor is always that of
 * the answer it came with, even when the kernel lost the one before it.
 */
static void hear(struct runtime *rt, struct socket_user *user, bool ended)
{
    const struct platform *p = rt->platform;

    for (unsigned turn = 0; turn < INPUT_TURNS && user->channel >= 0; turn++) {
        int descriptors[JOB_SOCKETS_MAX];
        size_t ndescriptors = JOB_SOCKETS_MAX;
        size_t length = 0;
        bool good;
        int error = p->helper_receive(p->ctx, user->channel, user->input + user->ninput,
                                      sizeof(user->input) - user->ninput, &length, descriptors,
                                      &ndescriptors);

        if (error == EAGAIN && !ended) {
            return;
        }
        if (error != 0) {
            for (size_t i = 0; error != EAGAIN && i < ndescriptors; i++) {
                close_descriptor(rt, descriptors[i]);
            }
            if (error == EPROTO) {
                kill_program(rt, user);
            }
            end_talk(rt, user, error == EAGAIN ? EPIPE : error);
            return;
        }
        good = take_descriptors(rt, user, descriptors, ndescriptors);
        user->ninput += length;
        /* Who has nothing to answer has nothing to say. */
        good = good && user->pending != 0 &&
               (user->ninput < sizeof(user->input) || take_answer(rt, user));
        if (!good) {
            log_message_for(&rt->log, user->uid, LOG_ERROR,
                            "sockets: the program for user %u sent nonsense", (unsigned)user->uid);
            kill_program(rt, user);
            end_talk(rt, user, EPROTO);
            return;
        }
        if (user->pending == 0) {
            end_talk(rt, user, 0);
            return;
        }
    }
    if (ended && user->channel >= 0) {
        end_talk(rt, user, EPIPE);
    }
}

static bool is_shortage(int error)
{
    return error == EAGAIN || error == EMFILE || error == ENFILE || error == ENOMEM ||
           error == ENOBUFS;
}

/* 0; or the errno value of a shortage, and then nothing has changed. */
static int start_program(struct runtime *rt, struct socket_user *user)
{
    const struct platform *p = rt->platform;
    struct service_sockets *ss = user->first;
    struct socket_entry entries[JOB_SOCKETS_MAX];
    size_t count = ss->removing ? collect_removals(ss, entries) : collect_wanted(rt, ss, entries);
    size_t length = sockets_request_size(entries, count);
    unsigned char *request = NULL;
    int channel = -1;
    pid_t pid = 0;
    int error = length == 0 ? EINVAL : 0;

    if (error == 0) {
        request = rt->mem.alloc(rt->mem.ctx, length);
        error = request == NULL
                    ? ENOMEM
                    : p->helper_start(p->ctx, SOCKETS_PROGRAM, user->uid, &channel, &pid);
    }
    if (error != 0) {
        rt->mem.free(rt->mem.ctx, request);
        if (is_shortage(error)) {
            for (size_t i = 0; i < ss->nslots; i++) {
                ss->slots[i].asked = false;
                if (ss->slots[i].state != SLOT_MADE) {
                    give_up_place(rt, ss, &ss->slots[i]);
                }
            }
            return error;
        }
        dequeue(rt, ss);
        if (ss->removing) {
            free_sockets(rt, ss);
        }
        else {
            /* Without one asked slot they have failed already. */
            fail_asked(rt, ss, error);
            attempt_over(rt, ss);
        }
        return 0;
    }
    dequeue(rt, ss);
    user_leave(rt, user);
    sockets_request_encode(ss->removing ? SOCKETS_REMOVE : SOCKETS_MAKE, entries, count, request);
    user->pid = pid;
    user->channel = channel;
    map_insert(&rt->sockets->by_pid, &rt->mem, &user->by_pid, (uint64_t)pid);
    map_insert(&rt->sockets->by_channel, &rt->mem, &user->by_channel, (uint64_t)channel);
    rt->sockets->programs++;
    rt->sockets->for_root += user->uid == 0;
    user->of = ss;
    user->killed = false;
    user->stuck = false;
    user->request = request;
    user->length = length;
    user->sent = 0;
    user->pending = ss->removing ? 0 : count;
    arm(rt, &user->timer, TIMER_PROGRAM, clock_now(rt) + PROGRAM_MS);
    send_request(rt, user);
    return 0;
}

/* The program of the user does not end, so nothing can be made: no start waits for that. */
static void give_up_first(struct runtime *rt, struct socket_user *user)
{
    struct service_sockets *ss = user->first;

    dequeue(rt, ss);
    if (ss->removing) {
        free_sockets(rt, ss);
        return;
    }
    for (size_t i = 0; i < ss->nslots; i++) {
        if (ss->slots[i].state == SLOT_WANTED) {
            slot_fail(rt, ss, &ss->slots[i], ETIMEDOUT);
        }
    }
    attempt_over(rt, ss);
}

static void pump(struct runtime *rt)
{
    struct socket_engine *e = rt->sockets;

    for (unsigned turn = 0; turn < PUMP_TURNS && !e->stopped && e->first != NULL; turn++) {
        struct socket_user *user = e->first;
        struct service_sockets *ss = user->first;

        if (ss->svc != NULL && service_disabled(ss->svc)) {
            /* It was disabled while it waited here; begin() comes back to it. */
            dequeue(rt, ss);
            ss->begun = false;
            continue;
        }
        if (user->stuck) {
            give_up_first(rt, user);
            continue;
        }
        /* One place is left to root. */
        if (e->programs >= PROGRAMS_MAX ||
            (user->uid != 0 && e->programs - e->for_root >= PROGRAMS_MAX - 1)) {
            return;
        }
        if (start_program(rt, user) != 0) {
            e->paused = true;
            arm(rt, &e->pump, TIMER_PUMP, clock_now(rt) + SHORTAGE_PAUSE_MS);
            return;
        }
    }
    if (!e->stopped && e->first != NULL) {
        /* Not now, or it would still be the same turn. */
        arm(rt, &e->pump, TIMER_PUMP, clock_now(rt) + 1);
    }
}

/* The program does not count any more. */
static void uncount_program(struct runtime *rt, struct socket_user *user)
{
    if (!user->stuck) {
        rt->sockets->programs--;
        rt->sockets->for_root -= user->uid == 0;
    }
}

/* ---- the interface ---- */

static uid_t owner_of(const struct service *svc)
{
    return svc->domain->kind == DOMAIN_SYSTEM ? 0 : svc->domain->owner.uid;
}

static struct socket_user *user_get(struct runtime *rt, uid_t uid)
{
    struct socket_user *user =
        MAP_ENTRY(map_first(&rt->sockets->users, uid), struct socket_user, by_uid);

    if (user == NULL) {
        user = rt->mem.alloc(rt->mem.ctx, sizeof(*user));
        if (user != NULL) {
            memset(user, 0, sizeof(*user));
            user->uid = uid;
            user->channel = -1;
            user->descriptor = -1;
            map_insert(&rt->sockets->users, &rt->mem, &user->by_uid, uid);
        }
    }
    return user;
}

/* A path that launchd's program makes. One that is connected to belongs to somebody else. */
static bool makes_path(const struct socket_def *def)
{
    return def->path != NULL && !def->connects;
}

static bool has_two(const struct socket_def *def)
{
    return def->family == SOCKET_ANY && !def->connects;
}

/* No new port is opened for a disabled job until it is enabled. */
static void begin(struct runtime *rt, struct service_sockets *ss)
{
    if (rt->sockets->stopped) {
        ss->ready = true;
    }
    else if (!ss->begun && !service_disabled(ss->svc)) {
        ss->begun = true;
        enqueue(rt, ss, false);
    }
}

int sockets_open(struct runtime *rt, struct service *svc)
{
    const struct demand_def *demand = svc->def.demand;
    struct service_sockets *ss;
    size_t nslots = 0;
    size_t text = 0;
    size_t slots_bytes;
    char *at;

    if (demand == NULL || demand->nsockets == 0 || svc->domain->kind == DOMAIN_PID) {
        return 0;
    }
    if (rt->sockets == NULL) {
        rt->sockets = rt->mem.alloc(rt->mem.ctx, sizeof(*rt->sockets));
        if (rt->sockets == NULL) {
            return ENOMEM;
        }
        memset(rt->sockets, 0, sizeof(*rt->sockets));
    }
    for (size_t i = 0; i < demand->nsockets; i++) {
        const struct socket_def *def = &demand->sockets[i];

        nslots += has_two(def) ? 2 : 1;
        text += makes_path(def) ? strlen(def->path) + 1 : 0;
    }
    slots_bytes = sizeof(*ss) + nslots * sizeof(ss->slots[0]);
    ss = rt->mem.alloc(rt->mem.ctx, slots_bytes + text);
    if (ss == NULL) {
        return ENOMEM;
    }
    memset(ss, 0, slots_bytes);
    ss->user = user_get(rt, owner_of(svc));
    if (ss->user == NULL) {
        rt->mem.free(rt->mem.ctx, ss);
        return ENOMEM;
    }
    ss->user->users++;
    ss->svc = svc;
    ss->nslots = nslots;
    at = (char *)ss + slots_bytes;
    nslots = 0;
    for (size_t i = 0; i < demand->nsockets; i++) {
        const struct socket_def *def = &demand->sockets[i];

        for (size_t k = 0; k < (has_two(def) ? 2u : 1u); k++) {
            struct slot *slot = &ss->slots[nslots++];

            slot->def = def;
            slot->descriptor = -1;
            slot->family = !has_two(def) ? def->family : k == 0 ? SOCKET_IPV4 : SOCKET_IPV6;
        }
        if (makes_path(def)) {
            size_t size = strlen(def->path) + 1;

            /* The definition goes before the path is removed. */
            memcpy(at, def->path, size);
            ss->slots[nslots - 1].path = at;
            at += size;
        }
    }
    svc->sockets = ss;
    begin(rt, ss);
    return 0;
}

bool sockets_ready(const struct service *svc)
{
    return svc->sockets == NULL || svc->sockets->ready;
}

void sockets_close(struct runtime *rt, struct service *svc)
{
    struct service_sockets *ss = svc->sockets;
    struct socket_user *user;
    bool makes = false;

    if (ss == NULL) {
        return;
    }
    user = ss->user;
    svc->sockets = NULL;
    dequeue(rt, ss);
    unlink_failed(ss);
    follow_mounts(rt);
    timer_disarm(&rt->timers, &ss->retry.timer);
    for (size_t i = 0; i < ss->nslots; i++) {
        struct slot *slot = &ss->slots[i];

        makes = makes || (slot->asked && slot->path != NULL);
        give_up_place(rt, ss, slot);
        if (slot->descriptor >= 0) {
            close_descriptor(rt, slot->descriptor);
            slot->descriptor = -1;
        }
        slot->def = NULL;
    }
    ss->svc = NULL;
    if (user->of != ss) {
        finish_unloaded(rt, ss);
    }
    else if (!makes) {
        kill_program(rt, user);
        end_talk(rt, user, ECANCELED);
    }
    /* Else its program says which paths it made; then they are removed. */
}

void sockets_service_changed(struct runtime *rt, struct service *svc)
{
    if (svc->sockets != NULL) {
        begin(rt, svc->sockets);
        update_watches(rt, svc->sockets);
    }
}

int sockets_activate(struct runtime *rt, pid_t pid, const char *name, uint32_t *ports,
                     size_t *count)
{
    const struct platform *p = rt->platform;
    struct service *svc = runtime_service_of_pid(rt, pid);
    struct service_sockets *ss = svc != NULL ? svc->sockets : NULL;
    size_t made = 0;
    bool had = false;
    int error = 0;

    *count = 0;
    if (svc == NULL) {
        return ESRCH;
    }
    for (size_t i = 0; error == 0 && ss != NULL && i < ss->nslots; i++) {
        const struct slot *slot = &ss->slots[i];

        if (slot->state != SLOT_MADE || strcmp(slot->def->name, name) != 0) {
            continue;
        }
        if (slot->given_to == svc->starts) {
            had = true;
            continue;
        }
        error = made == JOB_SOCKETS_MAX ? ENOMEM
                                        : p->socket_port(p->ctx, slot->descriptor, &ports[made]);
        made += error == 0;
    }
    if (error != 0) {
        /* No mark was set, so the process may ask again. */
        while (made != 0) {
            p->bootstrap_port_release_send(p->ctx, ports[--made]);
        }
        return ENOMEM;
    }
    if (made == 0) {
        return had ? EALREADY : ENOENT;
    }
    for (size_t i = 0; i < ss->nslots; i++) {
        struct slot *slot = &ss->slots[i];

        if (slot->state == SLOT_MADE && strcmp(slot->def->name, name) == 0) {
            slot->given_to = svc->starts;
        }
    }
    *count = made;
    return 0;
}

bool sockets_describe(const struct service *svc, size_t index, const char **name,
                      size_t *descriptors, int *error)
{
    const struct service_sockets *ss = svc->sockets;
    size_t i = 0;

    *descriptors = 0;
    *error = 0;
    while (ss != NULL && i < ss->nslots) {
        *name = ss->slots[i].def->name;
        for (; i < ss->nslots && strcmp(ss->slots[i].def->name, *name) == 0; i++) {
            const struct slot *slot = &ss->slots[i];

            if (index == 0) {
                *descriptors += slot->state == SLOT_MADE;
                *error = *error != 0 ? *error : slot->error;
            }
        }
        if (index-- == 0) {
            return true;
        }
    }
    return false;
}

bool sockets_helper_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    struct socket_user *user =
        rt->sockets == NULL ? NULL
                            : MAP_ENTRY(map_first(&rt->sockets->by_channel, (uint64_t)channel),
                                        struct socket_user, by_channel);

    (void)now_ms;
    if (user == NULL) {
        return false;
    }
    send_request(rt, user);
    hear(rt, user, false);
    return true;
}

static void program_timeout(struct runtime *rt, struct socket_user *user)
{
    if (user->killed) {
        uncount_program(rt, user);
        user->stuck = true;
        log_message_for(&rt->log, user->uid, LOG_ERROR,
                        "sockets: the program for user %u does not end", (unsigned)user->uid);
        user_wait(rt, user);
        pump_soon(rt);
        return;
    }
    /* What it said meanwhile counts. */
    hear(rt, user, false);
    if (user->channel >= 0) {
        log_message_for(&rt->log, user->uid, LOG_ERROR,
                        "sockets: the program for user %u took too long", (unsigned)user->uid);
    }
    kill_program(rt, user);
    if (user->channel >= 0) {
        end_talk(rt, user, ETIMEDOUT);
    }
}

void sockets_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    struct socket_timer *t = MAP_ENTRY(timer, struct socket_timer, timer);

    (void)now_ms;
    if (t->kind == TIMER_PUMP) {
        rt->sockets->paused = false;
        pump(rt);
    }
    else if (t->kind == TIMER_PROGRAM) {
        program_timeout(rt, MAP_ENTRY(t, struct socket_user, timer));
    }
    else {
        struct service_sockets *ss = MAP_ENTRY(t, struct service_sockets, retry);

        update_watches(rt, ss);
        if (ss->user->of != ss && has_failed(ss)) {
            enqueue(rt, ss, false);
        }
    }
}

bool sockets_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms)
{
    struct socket_user *user =
        rt->sockets == NULL
            ? NULL
            : MAP_ENTRY(map_first(&rt->sockets->by_pid, (uint64_t)pid), struct socket_user, by_pid);

    (void)now_ms;
    if (user == NULL) {
        return false;
    }
    hear(rt, user, true);
    map_remove(&rt->sockets->by_pid, &user->by_pid);
    timer_disarm(&rt->timers, &user->timer.timer);
    uncount_program(rt, user);
    user->pid = 0;
    user->stuck = false;
    user_wait(rt, user);
    user_release(rt, user);
    pump_soon(rt);
    return true;
}

void sockets_mounted(struct runtime *rt)
{
    for (struct service_sockets *ss = rt->sockets != NULL ? rt->sockets->failed : NULL; ss != NULL;
         ss = ss->failed_next) {
        ss->pause_s = 0;
        if (ss->user->of != ss) {
            timer_disarm(&rt->timers, &ss->retry.timer);
            enqueue(rt, ss, false);
        }
    }
}

/* Every user once; the function may free it. */
static void each_user(struct runtime *rt, void (*function)(struct runtime *, struct socket_user *))
{
    const struct map *users = &rt->sockets->users;

    for (size_t i = 0; i < process_map_buckets(users); i++) {
        struct map_node *node = process_map_bucket(users, i);

        while (node != NULL) {
            struct socket_user *user = MAP_ENTRY(node, struct socket_user, by_uid);

            node = node->next;
            function(rt, user);
        }
    }
}

static void stop_user(struct runtime *rt, struct socket_user *user)
{
    struct service_sockets *ss = user->of;

    /* Neither the user nor the engine goes before its last part here is done. */
    user->users++;
    if (user->pid != 0) {
        kill_program(rt, user);
        timer_disarm(&rt->timers, &user->timer.timer);
    }
    user->of = NULL;
    close_channel(rt, user);
    if (ss != NULL && ss->svc != NULL) {
        fail_asked(rt, ss, ECANCELED);
        ss->ready = true;
    }
    else if (ss != NULL) {
        free_sockets(rt, ss);
    }
    while (user->first != NULL) {
        ss = user->first;
        dequeue(rt, ss);
        ss->ready = true;
        if (ss->svc == NULL) {
            free_sockets(rt, ss);
        }
    }
    user->users--;
    user_release(rt, user);
}

void sockets_stop(struct runtime *rt)
{
    struct socket_engine *e = rt->sockets;

    if (e == NULL || e->stopped) {
        return;
    }
    e->stopped = true;
    timer_disarm(&rt->timers, &e->pump.timer);
    while (e->failed != NULL) {
        timer_disarm(&rt->timers, &e->failed->retry.timer);
        unlink_failed(e->failed);
    }
    follow_mounts(rt);
    each_user(rt, stop_user);
}

static void free_user(struct runtime *rt, struct socket_user *user)
{
    /* It was killed; nobody waits for its end any more. */
    user->pid = 0;
    user_release(rt, user);
}

void sockets_free(struct runtime *rt)
{
    if (rt->sockets == NULL) {
        return;
    }
    sockets_stop(rt);
    each_user(rt, free_user);
    map_free(&rt->sockets->users, &rt->mem);
    map_free(&rt->sockets->by_pid, &rt->mem);
    map_free(&rt->sockets->by_channel, &rt->mem);
    rt->mem.free(rt->mem.ctx, rt->sockets);
    rt->sockets = NULL;
}
