/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Mach side of launchd's bootstrap server: receive rights, send rights,
 * guards, dead-name and port-destroyed notifications, and the MIG server
 * generated from Libraries/libxpc/src/bootstrap_protocol.defs.
 *
 * Everything here runs on the one event loop in posix.c. A kqueue
 * EVFILT_MACHPORT event wakes the loop; messages are received with a zero
 * timeout, replies are sent with a zero timeout and never block. Tokens are
 * opaque 32-bit handles (index into a growable slot table plus a generation)
 * that stay valid across a receive right leaving launchd and coming back.
 */

#include "mach.h"

#include <errno.h>
#include <mach/mach.h>
#include <mach/message.h>
#include <mach/notify.h>
#include <mach/port.h>
#include <mach/task.h>
#include <mach/task_special_ports.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bootstrap_protocol.h"
#include "bootstrap_protocolServer.h"
#include "endpoint.h"

#define MACH_TURN_MESSAGES 32
#define MACH_MAX_SLOTS ((1u << 20) - 1u)
#define MACH_SERVICE_DOMAIN_SYSTEM 0
#define MACH_SERVICE_DOMAIN_PORT 7

static void name_copy(char *dst, const char *src, size_t cap)
{
    size_t len;

    if (cap == 0) {
        return;
    }
    len = strlen(src);
    if (len >= cap) {
        len = cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

enum token_kind {
    TK_FREE = 0,
    TK_BOOTSTRAP,
    TK_SERVICE,
    TK_REGISTERED,
    TK_SEND,
    TK_NOTIFY,
};

enum kq_watch {
    KW_NONE = 0,
    KW_FIRST_MESSAGE, /* service receive right before check-in: peek only */
    KW_DRAIN,         /* bootstrap or notify port: messages received here */
};

struct slot {
    enum token_kind kind;
    unsigned gen;
    bool live;
    bool holds_receive;
    bool notified; /* first-message event already queued */
    bool armed_destroyed;
    bool armed_no_senders;
    bool armed_dead_name;
    uint32_t ev_due; /* event kinds an allocation failure could not enqueue */
    uint32_t root;   /* owning root token for NOTIFY and SEND */
    uint32_t notify; /* notification token of a service port */
    uint32_t ext_sends;
    uint64_t guard;
    mach_port_name_t name;      /* receive right, or send right for REGISTERED */
    mach_port_name_t send_name; /* launchd's send right for a service port */
    enum kq_watch watch;
    int32_t next_free;
    char sname[ENDPOINT_NAME_MAX];
};

struct hash_ent {
    uint32_t key_name;
    uint32_t token;
    uint8_t state; /* 0 empty, 1 live, 2 tombstone */
};

struct event_ring {
    struct bootstrap_event *items;
    size_t head;
    size_t count;
    size_t cap;
};

static struct {
    bool ready;
    int kq;
    struct endpoint_domain *domain;
    struct log *log;
    bootstrap_port_t bootstrap_token;
    struct slot *slots;
    size_t nslots;
    size_t capslots;
    int32_t free_head;
    struct hash_ent *names;
    size_t nnames;
    size_t capnames;
    size_t used_names;
    struct hash_ent *kern;
    size_t nkern;
    size_t capkern;
    size_t used_kern;
    struct event_ring events;
} M;

/* The request being served right now (single loop, one message at a time). */
static struct {
    bool active;
    bool kernel;
    pid_t pid;
    uid_t euid;
    bootstrap_port_t pending_check_in;
    bootstrap_port_t pending_send;
} cur;

static union {
    mach_msg_header_t head;
    char bytes[65536];
} inbox;

static union {
    mach_msg_header_t head;
    char bytes[1024];
} outbox;

static uint64_t fnv1a(const char *s)
{
    uint64_t h = 1469598103934665603ull;

    while (*s != '\0') {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

static uint32_t hash_kern_key(mach_port_name_t name)
{
    uint32_t x = name;

    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

static uint32_t token_make(size_t idx, unsigned gen)
{
    return ((uint32_t)(gen & 0xfffu) << 20) | (uint32_t)(idx + 1);
}

static struct slot *slot_get(uint32_t token)
{
    size_t idx;
    unsigned gen;

    if (token == 0) {
        return NULL;
    }
    idx = (size_t)(token & 0xfffffu);
    gen = token >> 20;
    if (idx == 0 || idx > M.nslots) {
        return NULL;
    }
    idx--;
    if (!M.slots[idx].live || M.slots[idx].gen != gen || M.slots[idx].kind == TK_FREE) {
        return NULL;
    }
    return &M.slots[idx];
}

static int slots_reserve(size_t extra)
{
    size_t need = M.nslots + extra;
    size_t cap = M.capslots != 0 ? M.capslots : 32;

    if (need <= M.capslots) {
        return 0;
    }
    while (cap < need) {
        if (cap > MACH_MAX_SLOTS / 2) {
            return ENOMEM;
        }
        cap *= 2;
    }
    if (cap > MACH_MAX_SLOTS) {
        cap = MACH_MAX_SLOTS;
    }
    struct slot *slots = realloc(M.slots, cap * sizeof(*slots));

    if (slots == NULL) {
        return ENOMEM;
    }
    memset(slots + M.capslots, 0, (cap - M.capslots) * sizeof(*slots));
    for (size_t i = M.capslots; i < cap; i++) {
        slots[i].next_free = -1;
        slots[i].kind = TK_FREE;
    }
    M.slots = slots;
    M.capslots = cap;
    return 0;
}

static uint32_t slot_alloc(enum token_kind kind)
{
    size_t idx;
    struct slot *s;
    unsigned gen;

    if (M.free_head >= 0) {
        idx = (size_t)M.free_head;
    }
    else {
        if (M.nslots == MACH_MAX_SLOTS || slots_reserve(1) != 0) {
            return 0;
        }
        idx = M.nslots++;
        M.slots[idx].next_free = -1;
    }
    s = &M.slots[idx];
    if (M.free_head >= 0) {
        M.free_head = s->next_free;
    }
    gen = (s->gen % 0xfffu) + 1;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
    s->kind = kind;
    s->live = true;
    s->next_free = -1;
    return token_make(idx, gen);
}

static void slot_free(uint32_t token)
{
    struct slot *s = slot_get(token);
    size_t idx;

    if (s == NULL) {
        return;
    }
    idx = (size_t)(token & 0xfffffu) - 1;
    s->live = false;
    s->kind = TK_FREE;
    s->next_free = M.free_head;
    M.free_head = (int32_t)idx;
}

/* --- hash tables ------------------------------------------------------- */

static size_t names_rehash_into(struct hash_ent *nt, size_t cap)
{
    size_t count = 0;

    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];
        size_t pos;

        if (!s->live || (s->kind != TK_BOOTSTRAP && s->kind != TK_SERVICE)) {
            continue;
        }
        pos = (size_t)(fnv1a(s->sname) & (cap - 1));
        while (nt[pos].state == 1) {
            pos = (pos + 1) & (cap - 1);
        }
        nt[pos].state = 1;
        nt[pos].key_name = 0;
        nt[pos].token = token_make(i, s->gen);
        count++;
    }
    return count;
}

static size_t kern_rehash_into(struct hash_ent *nt, size_t cap)
{
    size_t count = 0;

    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];

        if (!s->live) {
            continue;
        }
        mach_port_name_t keys[3] = {s->name, s->send_name, (mach_port_name_t)0};

        for (int which = 0; which < 2; which++) {
            mach_port_name_t k = keys[which];
            size_t pos;

            if (k == MACH_PORT_NULL || k == MACH_PORT_DEAD) {
                continue;
            }
            uint32_t tok = token_make(i, s->gen);

            pos = hash_kern_key(k) & (cap - 1);
            while (nt[pos].state == 1) {
                if (nt[pos].key_name == k && nt[pos].token == tok) {
                    break;
                }
                pos = (pos + 1) & (cap - 1);
            }
            if (nt[pos].state == 1) {
                continue;
            }
            nt[pos].state = 1;
            nt[pos].key_name = k;
            nt[pos].token = tok;
            count++;
        }
    }
    return count;
}

static int names_ensure(void)
{
    if (M.capnames != 0 && (M.used_names + 1) * 4 + 8 <= M.capnames) {
        return 0;
    }
    size_t ncap = M.capnames != 0 ? M.capnames * 2 : 64;
    struct hash_ent *nt = calloc(ncap, sizeof(*nt));

    if (nt == NULL) {
        return ENOMEM;
    }
    M.nnames = names_rehash_into(nt, ncap);
    free(M.names);
    M.names = nt;
    M.capnames = ncap;
    M.used_names = M.nnames;
    return 0;
}

static int kern_ensure(size_t extra)
{
    if (M.capkern != 0 && (M.used_kern + extra) * 4 + 8 <= M.capkern) {
        return 0;
    }
    size_t ncap = M.capkern != 0 ? M.capkern : 64;

    while ((M.used_kern + extra) * 4 + 8 > ncap) {
        ncap *= 2;
    }
    struct hash_ent *nt = calloc(ncap, sizeof(*nt));

    if (nt == NULL) {
        return ENOMEM;
    }
    M.nkern = kern_rehash_into(nt, ncap);
    free(M.kern);
    M.kern = nt;
    M.capkern = ncap;
    M.used_kern = M.nkern;
    return 0;
}

static void names_put(const char *name, uint32_t token)
{
    size_t pos;

    if (names_ensure() != 0) {
        return;
    }
    pos = (size_t)(fnv1a(name) & (M.capnames - 1));
    while (M.names[pos].state == 1) {
        if (M.names[pos].token == token) {
            return;
        }
        pos = (pos + 1) & (M.capnames - 1);
    }
    M.names[pos].state = 1;
    M.names[pos].token = token;
    M.names[pos].key_name = 0;
    M.used_names++;
}

static uint32_t names_get(const char *name)
{
    size_t pos;

    if (M.capnames == 0) {
        return 0;
    }
    pos = (size_t)(fnv1a(name) & (M.capnames - 1));
    for (size_t probes = 0; probes < M.capnames; probes++) {
        struct hash_ent *e = &M.names[pos];
        struct slot *s;

        if (e->state == 0) {
            return 0;
        }
        if (e->state == 1) {
            s = slot_get(e->token);
            if (s != NULL && strcmp(s->sname, name) == 0) {
                return e->token;
            }
        }
        pos = (pos + 1) & (M.capnames - 1);
    }
    return 0;
}

static void names_del(uint32_t token)
{
    size_t pos;

    if (M.capnames == 0) {
        return;
    }
    struct slot *s = slot_get(token);

    if (s == NULL) {
        return;
    }
    pos = (size_t)(fnv1a(s->sname) & (M.capnames - 1));
    for (size_t probes = 0; probes < M.capnames; probes++) {
        struct hash_ent *e = &M.names[pos];

        if (e->state == 0) {
            return;
        }
        if (e->state == 1 && e->token == token) {
            e->state = 2;
            if (M.used_names > 0) {
                M.used_names--;
            }
            return;
        }
        pos = (pos + 1) & (M.capnames - 1);
    }
}

static void kern_put(mach_port_name_t name, uint32_t token)
{
    size_t pos;

    if (name == MACH_PORT_NULL || name == MACH_PORT_DEAD) {
        return;
    }
    if (kern_ensure(1) != 0) {
        return;
    }
    pos = hash_kern_key(name) & (M.capkern - 1);
    for (size_t probes = 0; probes < M.capkern; probes++) {
        if (M.kern[pos].state == 1 && M.kern[pos].key_name == name && M.kern[pos].token == token) {
            return;
        }
        if (M.kern[pos].state != 1) {
            break;
        }
        pos = (pos + 1) & (M.capkern - 1);
    }
    M.kern[pos].state = 1;
    M.kern[pos].key_name = name;
    M.kern[pos].token = token;
    M.used_kern++;
}

static void kern_del(mach_port_name_t name, uint32_t token)
{
    size_t pos;

    if (M.capkern == 0 || name == MACH_PORT_NULL || name == MACH_PORT_DEAD) {
        return;
    }
    pos = hash_kern_key(name) & (M.capkern - 1);
    for (size_t probes = 0; probes < M.capkern; probes++) {
        struct hash_ent *e = &M.kern[pos];

        if (e->state == 0) {
            return;
        }
        if (e->state == 1 && e->key_name == name && e->token == token) {
            e->state = 2;
            if (M.used_kern > 0) {
                M.used_kern--;
            }
            return;
        }
        pos = (pos + 1) & (M.capkern - 1);
    }
}

/* --- event queue ------------------------------------------------------- */

static int event_push(enum bootstrap_event_kind kind, bootstrap_port_t port, bool kernel)
{
    struct event_ring *r = &M.events;

    if (r->count == r->cap) {
        size_t ncap = r->cap != 0 ? r->cap * 2 : 16;
        struct bootstrap_event *items = malloc(ncap * sizeof(*items));

        if (items == NULL) {
            struct slot *s = slot_get(port);
            if (s != NULL) {
                s->ev_due |= 1u << (unsigned)kind;
            }
            return ENOMEM;
        }
        for (size_t i = 0; i < r->count; i++) {
            items[i] = r->items[(r->head + i) % r->cap];
        }
        free(r->items);
        r->items = items;
        r->head = 0;
        r->cap = ncap;
    }
    r->items[(r->head + r->count) % r->cap].kind = kind;
    r->items[(r->head + r->count) % r->cap].port = port;
    r->items[(r->head + r->count) % r->cap].kernel = kernel;
    r->count++;
    return 0;
}

static bool event_pop(struct bootstrap_event *ev)
{
    struct event_ring *r = &M.events;

    if (r->count != 0) {
        *ev = r->items[r->head];
        r->head = (r->head + 1) % r->cap;
        r->count--;
        return true;
    }
    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];

        if (!s->live || s->ev_due == 0) {
            continue;
        }
        for (unsigned k = BOOTSTRAP_EVENT_MESSAGE; k <= BOOTSTRAP_EVENT_DEAD_NAME; k++) {
            if ((s->ev_due & (1u << k)) != 0) {
                s->ev_due &= ~(1u << k);
                ev->kind = (enum bootstrap_event_kind)k;
                ev->port = token_make(i, s->gen);
                ev->kernel = true;
                return true;
            }
        }
    }
    return false;
}

/* --- kqueue ------------------------------------------------------------ */

static void kq_watch(struct slot *s, uint32_t token, enum kq_watch watch)
{
    struct kevent ev;

    if (M.kq < 0 || s->name == MACH_PORT_NULL || s->name == MACH_PORT_DEAD) {
        return;
    }
    EV_SET(&ev, s->name, EVFILT_MACHPORT,
           EV_ADD | EV_ENABLE | (watch == KW_FIRST_MESSAGE ? EV_CLEAR : 0), 0, 0,
           (void *)(uintptr_t)token);
    if (kevent(M.kq, &ev, 1, NULL, 0, NULL) == 0) {
        s->watch = watch;
    }
}

static void kq_unwatch(struct slot *s)
{
    struct kevent ev;

    if (M.kq < 0 || s->watch == KW_NONE || s->name == MACH_PORT_NULL || s->name == MACH_PORT_DEAD) {
        s->watch = KW_NONE;
        return;
    }
    EV_SET(&ev, s->name, EVFILT_MACHPORT, EV_DELETE, 0, 0, NULL);
    (void)kevent(M.kq, &ev, 1, NULL, 0, NULL);
    s->watch = KW_NONE;
}

/* --- port creation helpers --------------------------------------------- */

static kern_return_t port_make_send(mach_port_name_t recv, mach_msg_type_name_t type,
                                    mach_port_name_t *out)
{
    mach_port_t port = MACH_PORT_NULL;
    mach_msg_type_name_t poly = 0;
    kern_return_t kr = mach_port_extract_right(mach_task_self(), recv, type, &port, &poly);

    if (kr != KERN_SUCCESS) {
        return kr;
    }
    *out = (mach_port_name_t)port;
    return KERN_SUCCESS;
}

static mach_port_name_t construct_service_port(const char *name, uint64_t guard, unsigned domain)
{
    struct mach_service_port_info info;
    mach_port_options_t opts;
    mach_port_name_t out = MACH_PORT_NULL;
    kern_return_t kr;

    memset(&info, 0, sizeof(info));
    name_copy(info.mspi_string_name, name, sizeof(info.mspi_string_name));
    info.mspi_domain_type = (uint8_t)domain;
    memset(&opts, 0, sizeof(opts));
    opts.flags =
        MPO_SERVICE_PORT | MPO_CONTEXT_AS_GUARD | MPO_STRICT | MPO_ENFORCE_REPLY_PORT_SEMANTICS;
    opts.mpl.mpl_qlimit = MACH_PORT_QLIMIT_DEFAULT;
    opts.service_port_info = &info;
    kr = mach_port_construct(mach_task_self(), &opts, (mach_port_context_t)guard, &out);
    if (kr != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }
    return out;
}

static mach_port_name_t construct_notify_port(uint64_t guard)
{
    mach_port_options_t opts;
    mach_port_name_t out = MACH_PORT_NULL;
    kern_return_t kr;

    memset(&opts, 0, sizeof(opts));
    opts.flags = MPO_NOTIFICATION_PORT | MPO_IMMOVABLE_RECEIVE | MPO_CONTEXT_AS_GUARD | MPO_STRICT;
    opts.mpl.mpl_qlimit = MACH_PORT_QLIMIT_DEFAULT;
    kr = mach_port_construct(mach_task_self(), &opts, (mach_port_context_t)guard, &out);
    if (kr != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }
    return out;
}

static void destroy_receive(mach_port_name_t name, uint64_t guard)
{
    if (name == MACH_PORT_NULL || name == MACH_PORT_DEAD) {
        return;
    }
    (void)mach_port_destruct(mach_task_self(), name, 0, guard);
}

static int arm_notification(mach_port_name_t target, mach_msg_id_t msgid, bool sync,
                            mach_port_name_t notify_recv)
{
    mach_port_name_t ns = MACH_PORT_NULL;
    kern_return_t kr;
    mach_port_t prev = MACH_PORT_NULL;

    kr = port_make_send(notify_recv, MACH_MSG_TYPE_MAKE_SEND, &ns);
    if (kr != KERN_SUCCESS) {
        return (int)kr;
    }
    kr = mach_port_request_notification(mach_task_self(), target, msgid, sync ? TRUE : FALSE, ns,
                                        MACH_MSG_TYPE_MAKE_SEND_ONCE, &prev);
    (void)mach_port_deallocate(mach_task_self(), ns);
    if (prev != MACH_PORT_NULL && prev != MACH_PORT_DEAD) {
        (void)mach_port_deallocate(mach_task_self(), prev);
    }
    if (kr != KERN_SUCCESS) {
        return (int)kr;
    }
    return 0;
}

/* --- MIG request context and handlers ---------------------------------- */

static int fill_request(struct endpoint_request *req, enum endpoint_routine routine,
                        const char *name, uint64_t flags, bool has_port, bootstrap_port_t port,
                        int32_t target, int in_key, int out_key, int64_t in_value)
{
    memset(req, 0, sizeof(*req));
    req->routine = routine;
    req->pid = cur.pid;
    req->euid = cur.euid;
    req->kernel = cur.kernel;
    req->name = name;
    req->flags = flags;
    req->has_port = has_port;
    req->port = port;
    req->target = target;
    req->in_key = in_key;
    req->out_key = out_key;
    req->in_value = in_value;
    return 0;
}

kern_return_t bootstrap_handle_check_in(mach_port_t bootstrap, mach_port_t *service,
                                        service_name_t name, uint64_t flags)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    mach_port_name_t moved;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    fill_request(&req, ENDPOINT_ROUTINE_CHECK_IN, name, flags, false, 0, 0, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    if (rep.kind != ENDPOINT_REPLY_MOVE_RECEIVE) {
        return KERN_FAILURE;
    }
    s = slot_get(rep.port);
    if (s == NULL || s->kind != TK_SERVICE || !s->holds_receive || s->name == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    moved = s->name;
    kq_unwatch(s);
    kern_del(s->name, rep.port);
    s->name = MACH_PORT_NULL;
    s->holds_receive = false;
    s->notified = false;
    cur.pending_check_in = rep.port;
    *service = (mach_port_t)moved;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_register(mach_port_t bootstrap, mach_port_t service,
                                        service_name_t name, uint64_t flags)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    mach_port_name_t service_name = (mach_port_name_t)service;
    uint32_t token;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    token = slot_alloc(TK_REGISTERED);
    if (token == 0) {
        (void)mach_port_deallocate(mach_task_self(), service_name);
        return BOOTSTRAP_NO_MEMORY;
    }
    s = slot_get(token);
    s->name = service_name;
    name_copy(s->sname, name, sizeof(s->sname));
    kern_put(service_name, token);
    fill_request(&req, ENDPOINT_ROUTINE_REGISTER, name, flags, true, token, 0, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        kern_del(service_name, token);
        (void)mach_port_deallocate(mach_task_self(), service_name);
        slot_free(token);
        return (kern_return_t)error;
    }
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_look_up(mach_port_t bootstrap, mach_port_t *service,
                                       service_name_t name, int target, uint64_t flags)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    fill_request(&req, ENDPOINT_ROUTINE_LOOK_UP, name, flags, false, 0, target, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    if (rep.kind != ENDPOINT_REPLY_SEND) {
        return KERN_FAILURE;
    }
    s = slot_get(rep.port);
    if (s == NULL || s->name == MACH_PORT_NULL) {
        if (s != NULL) {
            mach_port_release_send(NULL, rep.port);
        }
        return KERN_FAILURE;
    }
    cur.pending_send = rep.port;
    *service = (mach_port_t)s->name;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_parent(mach_port_t bootstrap, mach_port_t *parent_port)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    mach_port_name_t root;
    mach_port_name_t copy = MACH_PORT_NULL;
    kern_return_t kr;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    fill_request(&req, ENDPOINT_ROUTINE_PARENT, NULL, 0, false, 0, 0, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    root = M.bootstrap_token;
    s = slot_get(root);
    if (s == NULL || s->kind != TK_BOOTSTRAP || s->send_name == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    kr = port_make_send(s->send_name, MACH_MSG_TYPE_COPY_SEND, &copy);
    if (kr != KERN_SUCCESS) {
        return kr;
    }
    *parent_port = (mach_port_t)copy;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_swap_integer(mach_port_t bootstrap, int in_key, int out_key,
                                            int64_t in_value, int64_t *out_value)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    fill_request(&req, ENDPOINT_ROUTINE_SWAP_INTEGER, NULL, 0, false, 0, 0, in_key, out_key,
                 in_value);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    *out_value = rep.value;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_switch_session(mach_port_t bootstrap, mach_port_t *session,
                                              service_name_t name)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    int error;

    (void)bootstrap;
    (void)name;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    fill_request(&req, ENDPOINT_ROUTINE_SWITCH_SESSION, name, 0, false, 0, 0, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    if (rep.kind != ENDPOINT_REPLY_SEND) {
        return KERN_FAILURE;
    }
    s = slot_get(rep.port);
    if (s == NULL || s->name == MACH_PORT_NULL) {
        if (s != NULL) {
            mach_port_release_send(NULL, rep.port);
        }
        return KERN_FAILURE;
    }
    cur.pending_send = rep.port;
    *session = (mach_port_t)s->name;
    return KERN_SUCCESS;
}

/* --- message send/receive ---------------------------------------------- */

static bool send_reply(mach_msg_header_t *reply)
{
    mach_msg_return_t mr;
    int tries = 0;
    mach_port_name_t remote = reply->msgh_remote_port;
    unsigned remote_disp = MACH_MSGH_BITS_REMOTE(reply->msgh_bits);

    for (;;) {
        mr = mach_msg(reply, MACH_SEND_MSG | MACH_SEND_TIMEOUT, reply->msgh_size, 0, MACH_PORT_NULL,
                      0, MACH_PORT_NULL);
        if (mr == MACH_MSG_SUCCESS) {
            return true;
        }
        if (mr == MACH_SEND_INTERRUPTED && tries++ < 1) {
            continue;
        }
        break;
    }
    /*
     * A reply that could not be sent leaves its right with launchd; release
     * it according to the disposition carried in the message.
     */
    if (remote != MACH_PORT_NULL && remote != MACH_PORT_DEAD &&
        (remote_disp == MACH_MSG_TYPE_MOVE_SEND_ONCE || remote_disp == MACH_MSG_TYPE_MOVE_SEND)) {
        (void)mach_port_deallocate(mach_task_self(), remote);
    }
    return false;
}

static void release_reply_descriptors(mach_msg_header_t *reply)
{
    mach_msg_body_t *body;
    mach_msg_port_descriptor_t *desc;
    unsigned count;

    if ((reply->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return;
    }
    body = (mach_msg_body_t *)(void *)(reply + 1);
    desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);
    count = body->msgh_descriptor_count;
    for (unsigned i = 0; i < count; i++) {
        if (desc[i].type == MACH_MSG_PORT_DESCRIPTOR &&
            (desc[i].disposition == MACH_MSG_TYPE_MOVE_SEND ||
             desc[i].disposition == MACH_MSG_TYPE_MOVE_SEND_ONCE) &&
            desc[i].name != MACH_PORT_NULL && desc[i].name != MACH_PORT_DEAD) {
            (void)mach_port_deallocate(mach_task_self(), desc[i].name);
        }
        desc[i].name = MACH_PORT_NULL;
    }
}

static void clear_reply_send_descriptors(mach_msg_header_t *reply)
{
    mach_msg_body_t *body;
    mach_msg_port_descriptor_t *desc;
    unsigned count;

    if ((reply->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return;
    }
    body = (mach_msg_body_t *)(void *)(reply + 1);
    desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);
    count = body->msgh_descriptor_count;
    for (unsigned i = 0; i < count; i++) {
        if (desc[i].type == MACH_MSG_PORT_DESCRIPTOR &&
            (desc[i].disposition == MACH_MSG_TYPE_MOVE_SEND ||
             desc[i].disposition == MACH_MSG_TYPE_MOVE_SEND_ONCE)) {
            desc[i].name = MACH_PORT_NULL;
        }
    }
}

static void reply_sender_error(mach_msg_header_t *in, int code)
{
    unsigned reply_disp = MACH_MSGH_BITS_REPLY(in->msgh_bits);

    if (in->msgh_remote_port == MACH_PORT_NULL || in->msgh_remote_port == MACH_PORT_DEAD ||
        reply_disp == MACH_MSG_TYPE_MAKE_SEND || reply_disp == MACH_MSG_TYPE_COPY_SEND) {
        return;
    }
    memset(&outbox, 0, sizeof(outbox));
    outbox.head.msgh_bits = MACH_MSGH_BITS(reply_disp, 0);
    outbox.head.msgh_remote_port = in->msgh_remote_port;
    outbox.head.msgh_local_port = MACH_PORT_NULL;
    outbox.head.msgh_id = in->msgh_id + 100;
    outbox.head.msgh_size = (mach_msg_size_t)sizeof(mig_reply_error_t);
    ((mig_reply_error_t *)&outbox.head)->NDR = NDR_record;
    ((mig_reply_error_t *)&outbox.head)->RetCode = (kern_return_t)code;
    send_reply(&outbox.head);
}

static bool token_name_valid(const service_name_t name)
{
    return memchr(name, '\0', sizeof(service_name_t)) != NULL;
}

static int expected_request_size(mach_msg_id_t id)
{
    switch (id) {
    case 401:
        return (int)sizeof(__Request__check_in_t);
    case 402:
        return (int)sizeof(__Request__register_t);
    case 403:
        return (int)sizeof(__Request__look_up_t);
    case 404:
        return (int)sizeof(__Request__parent_t);
    case 405:
        return (int)sizeof(__Request__swap_integer_t);
    case 406:
        return (int)sizeof(__Request__switch_session_t);
    default:
        return -1;
    }
}

static void destroy_received(mach_msg_header_t *head)
{
    /*
     * Clear the reply right in the original message so mach_msg_destroy
     * walks the real descriptors and never touches stack copies.
     */
    head->msgh_bits &= ~MACH_MSGH_BITS_REMOTE_MASK;
    head->msgh_remote_port = MACH_PORT_NULL;
    mach_msg_destroy(head);
}

static void retire_send_slot(uint32_t token)
{
    struct slot *t = slot_get(token);
    struct slot *root;

    if (t == NULL || t->kind != TK_SEND) {
        return;
    }
    if (t->name != MACH_PORT_NULL) {
        kern_del(t->name, token);
        t->name = MACH_PORT_NULL;
    }
    root = slot_get(t->root);
    if (root != NULL && root->ext_sends > 0) {
        root->ext_sends--;
    }
    slot_free(token);
}

static void reclaim_check_in_reply(uint32_t token, mach_msg_header_t *reply)
{
    struct slot *s;
    mach_msg_body_t *body;
    mach_msg_port_descriptor_t *desc;

    if ((reply->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return;
    }
    body = (mach_msg_body_t *)(void *)((char *)reply + sizeof(*reply));
    if (body->msgh_descriptor_count == 0) {
        return;
    }
    desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);
    if (desc->type != MACH_MSG_PORT_DESCRIPTOR || desc->name == MACH_PORT_NULL) {
        return;
    }
    s = slot_get(token);
    if (s == NULL || s->kind != TK_SERVICE) {
        return;
    }
    s->name = desc->name;
    s->holds_receive = true;
    kern_put(s->name, token);
    if (M.kq >= 0 && s->watch == KW_NONE) {
        kq_watch(s, token, KW_FIRST_MESSAGE);
    }
    desc->name = MACH_PORT_NULL;
}

static void drain_bootstrap(void)
{
    for (unsigned turn = 0; turn < MACH_TURN_MESSAGES; turn++) {
        struct slot *bs = slot_get(M.bootstrap_token);
        mach_msg_header_t *in = &inbox.head;
        mach_msg_audit_trailer_t *tr;
        audit_token_t audit;
        bool kernel;
        int expect;
        int code = 0;
        mach_msg_return_t mr;

        if (bs == NULL || bs->name == MACH_PORT_NULL) {
            return;
        }
        memset(in, 0, sizeof(*in));
        mr = mach_msg(in,
                      MACH_RCV_MSG | MACH_RCV_TIMEOUT |
                          MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
                          MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
                      0, (mach_msg_size_t)sizeof(inbox), bs->name, 0, MACH_PORT_NULL);
        if (mr == MACH_RCV_TIMED_OUT) {
            break;
        }
        if (mr == MACH_RCV_INTERRUPTED) {
            continue;
        }
        if (mr == MACH_RCV_TOO_LARGE) {
            if (M.log != NULL) {
                log_message(M.log, LOG_ERROR, "bootstrap: oversized message dropped");
            }
            continue;
        }
        if (mr != MACH_MSG_SUCCESS) {
            if (M.log != NULL) {
                log_message(M.log, LOG_ERROR, "bootstrap receive failed");
            }
            break;
        }
        tr = (mach_msg_audit_trailer_t *)(void *)(inbox.bytes + round_msg(in->msgh_size));
        audit = tr->msgh_audit;
        kernel = true;
        for (size_t i = 0; i < sizeof(audit.val) / sizeof(audit.val[0]); i++) {
            if (audit.val[i] != 0) {
                kernel = false;
            }
        }
        cur.active = true;
        cur.kernel = kernel;
        cur.pid = kernel ? 1 : (pid_t)audit.val[5];
        cur.euid = kernel ? 0 : (uid_t)audit.val[1];
        cur.pending_check_in = 0;
        cur.pending_send = 0;

        expect = expected_request_size(in->msgh_id);
        if (expect < 0) {
            reply_sender_error(in, MIG_BAD_ID);
            destroy_received(in);
            cur.active = false;
            continue;
        }
        if ((int)in->msgh_size != expect) {
            reply_sender_error(in, MIG_BAD_ARGUMENTS);
            destroy_received(in);
            cur.active = false;
            continue;
        }
        if (in->msgh_id == 402) {
            mach_msg_body_t *body = (mach_msg_body_t *)(void *)(inbox.bytes + sizeof(*in));
            mach_msg_port_descriptor_t *desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);

            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 || body->msgh_descriptor_count != 1 ||
                desc->type != MACH_MSG_PORT_DESCRIPTOR ||
                desc->disposition != MACH_MSG_TYPE_MOVE_SEND || desc->name == MACH_PORT_NULL ||
                desc->name == MACH_PORT_DEAD) {
                reply_sender_error(in, MIG_BAD_ARGUMENTS);
                destroy_received(in);
                cur.active = false;
                continue;
            }
        }
        else {
            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
                reply_sender_error(in, MIG_BAD_ARGUMENTS);
                destroy_received(in);
                cur.active = false;
                continue;
            }
        }
        switch (in->msgh_id) {
        case 401: {
            __Request__check_in_t *r = (__Request__check_in_t *)(void *)in;
            if (!token_name_valid(r->name)) {
                code = MIG_BAD_ARGUMENTS;
            }
            break;
        }
        case 402: {
            __Request__register_t *r = (__Request__register_t *)(void *)in;
            if (!token_name_valid(r->name)) {
                code = MIG_BAD_ARGUMENTS;
            }
            break;
        }
        case 403: {
            __Request__look_up_t *r = (__Request__look_up_t *)(void *)in;
            if (!token_name_valid(r->name)) {
                code = MIG_BAD_ARGUMENTS;
            }
            break;
        }
        case 406: {
            __Request__switch_session_t *r = (__Request__switch_session_t *)(void *)in;
            if (!token_name_valid(r->name)) {
                code = MIG_BAD_ARGUMENTS;
            }
            break;
        }
        default:
            break;
        }
        if (code != 0) {
            reply_sender_error(in, code);
            destroy_received(in);
            cur.active = false;
            continue;
        }
        memset(&outbox, 0, sizeof(outbox));
        (void)bootstrap_protocol_server(in, &outbox.head);
        if (in->msgh_id == 402) {
            __Request__register_t *r = (__Request__register_t *)(void *)in;
            if (((mig_reply_error_t *)&outbox.head)->RetCode != KERN_SUCCESS) {
                /* The handler already released the received send right. */
                r->service.name = MACH_PORT_NULL;
            }
        }
        bool delivered = send_reply(&outbox.head);
        if (cur.pending_check_in != 0) {
            if (delivered) {
                endpoint_reply_sent(M.domain, cur.pending_check_in);
            }
            else {
                reclaim_check_in_reply(cur.pending_check_in, &outbox.head);
                endpoint_reply_failed(M.domain, cur.pending_check_in);
            }
        }
        if (cur.pending_send != 0) {
            if (delivered) {
                retire_send_slot(cur.pending_send);
            }
            else {
                mach_port_release_send(NULL, cur.pending_send);
                clear_reply_send_descriptors(&outbox.head);
            }
        }
        if (!delivered) {
            release_reply_descriptors(&outbox.head);
        }
        destroy_received(in);
        cur.active = false;
    }
}

/* --- notifications ----------------------------------------------------- */

static void drain_notify(struct slot *ns, uint32_t notify_token)
{
    for (unsigned turn = 0; turn < MACH_TURN_MESSAGES; turn++) {
        mach_msg_header_t *in = &inbox.head;
        mach_msg_audit_trailer_t *tr;
        audit_token_t audit;
        bool kernel = true;
        mach_msg_return_t mr;

        if (ns->name == MACH_PORT_NULL || ns->name == MACH_PORT_DEAD) {
            return;
        }
        memset(in, 0, sizeof(*in));
        mr = mach_msg(in,
                      MACH_RCV_MSG | MACH_RCV_TIMEOUT |
                          MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
                          MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
                      0, (mach_msg_size_t)sizeof(inbox), ns->name, 0, MACH_PORT_NULL);
        if (mr == MACH_RCV_TIMED_OUT) {
            return;
        }
        if (mr == MACH_RCV_INTERRUPTED) {
            continue;
        }
        if (mr == MACH_RCV_TOO_LARGE) {
            if (M.log != NULL) {
                log_message(M.log, LOG_ERROR, "bootstrap: oversized notification dropped");
            }
            continue;
        }
        if (mr != MACH_MSG_SUCCESS) {
            if (M.log != NULL) {
                log_message(M.log, LOG_ERROR, "notification receive failed");
            }
            return;
        }
        tr = (mach_msg_audit_trailer_t *)(void *)(inbox.bytes + round_msg(in->msgh_size));
        audit = tr->msgh_audit;
        for (size_t i = 0; i < sizeof(audit.val) / sizeof(audit.val[0]); i++) {
            if (audit.val[i] != 0) {
                kernel = false;
            }
        }
        if (!kernel) {
            destroy_received(in);
            continue;
        }
        if (in->msgh_id == MACH_NOTIFY_PORT_DESTROYED) {
            struct slot *root = slot_get(ns->root);

            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 ||
                in->msgh_size < (mach_msg_size_t)(sizeof(*in) + sizeof(mach_msg_body_t) +
                                                  sizeof(mach_msg_port_descriptor_t)) ||
                root == NULL || root->kind != TK_SERVICE || root->holds_receive) {
                destroy_received(in);
                continue;
            }
            mach_msg_body_t *body = (mach_msg_body_t *)(void *)(inbox.bytes + sizeof(*in));
            mach_msg_port_descriptor_t *desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);

            if (body->msgh_descriptor_count != 1 || desc->type != MACH_MSG_PORT_DESCRIPTOR ||
                desc->disposition != MACH_MSG_TYPE_MOVE_RECEIVE || desc->name == MACH_PORT_NULL ||
                desc->name == MACH_PORT_DEAD) {
                destroy_received(in);
                continue;
            }
            root->name = desc->name;
            root->holds_receive = true;
            root->notified = false;
            root->armed_destroyed = false;
            root->armed_no_senders = false;
            kern_put(root->name, ns->root);
            kq_watch(root, ns->root, KW_FIRST_MESSAGE);
            (void)event_push(BOOTSTRAP_EVENT_DESTROYED, notify_token, true);
        }
        else if (in->msgh_id == MACH_NOTIFY_NO_SENDERS) {
            struct slot *root = slot_get(ns->root);

            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 || root == NULL ||
                root->kind != TK_SERVICE ||
                in->msgh_size < (mach_msg_size_t)(sizeof(*in) + sizeof(mach_port_mscount_t))) {
                destroy_received(in);
                continue;
            }
            root->armed_no_senders = false;
            (void)event_push(BOOTSTRAP_EVENT_NO_SENDERS, notify_token, true);
        }
        else if (in->msgh_id == MACH_NOTIFY_DEAD_NAME) {
            struct slot *root = slot_get(ns->root);
            mach_dead_name_notification_t *dn = (mach_dead_name_notification_t *)(void *)in;

            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 || root == NULL ||
                root->kind != TK_REGISTERED || in->msgh_size < (mach_msg_size_t)sizeof(*dn)) {
                destroy_received(in);
                continue;
            }
            if (root->name != MACH_PORT_NULL) {
                kern_del(root->name, ns->root);
                if (root->name != MACH_PORT_DEAD) {
                    (void)mach_port_deallocate(mach_task_self(), root->name);
                }
                root->name = MACH_PORT_NULL;
            }
            /*
             * The kernel adds one reference to the dead name carried in the
             * notification; releasing both leaves nothing behind.
             */
            if (dn->not_port != MACH_PORT_NULL && dn->not_port != MACH_PORT_DEAD) {
                (void)mach_port_deallocate(mach_task_self(), dn->not_port);
            }
            root->armed_dead_name = false;
            (void)event_push(BOOTSTRAP_EVENT_DEAD_NAME, notify_token, true);
        }
        else {
            destroy_received(in);
        }
    }
}

/* --- public loop hooks ------------------------------------------------- */

int mach_init(int kq)
{
    memset(&M, 0, sizeof(M));
    memset(&cur, 0, sizeof(cur));
    M.kq = kq;
    M.free_head = -1;
    M.ready = true;
    return 0;
}

void mach_shutdown(void)
{
    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];

        if (s->live) {
            mach_port_release(NULL, token_make(i, s->gen));
        }
    }
    free(M.slots);
    free(M.names);
    free(M.kern);
    free(M.events.items);
    memset(&M, 0, sizeof(M));
    M.kq = -1;
}

void mach_set_log(void *ctx, struct log *log)
{
    (void)ctx;
    M.log = log;
}

void mach_set_domain(void *ctx, struct endpoint_domain *domain)
{
    (void)ctx;
    M.domain = domain;
}

bool mach_kqueue_event(const struct kevent *ev, uint32_t *woken)
{
    uint32_t token;
    struct slot *s;

    if (ev->filter != EVFILT_MACHPORT) {
        return false;
    }
    token = (uint32_t)(uintptr_t)ev->udata;
    s = slot_get(token);
    if (s == NULL) {
        return false;
    }
    if (ev->flags & EV_EOF) {
        kq_unwatch(s);
    }
    switch (s->kind) {
    case TK_BOOTSTRAP:
        drain_bootstrap();
        break;
    case TK_NOTIFY:
        drain_notify(s, token);
        break;
    case TK_SERVICE:
        if (s->watch == KW_FIRST_MESSAGE && s->holds_receive && !s->notified) {
            s->notified = true;
            (void)event_push(BOOTSTRAP_EVENT_MESSAGE, token, true);
        }
        break;
    default:
        break;
    }
    if (woken != NULL) {
        *woken |= WAKE_MESSAGE;
    }
    return true;
}

/* --- platform hooks ---------------------------------------------------- */

int mach_port_create(void *ctx, const char *name, uint64_t guard, bootstrap_port_t *service_port,
                     bootstrap_port_t *notify_port)
{
    (void)ctx;
    mach_port_name_t recv = MACH_PORT_NULL;
    mach_port_name_t send = MACH_PORT_NULL;
    mach_port_name_t notify = MACH_PORT_NULL;
    kern_return_t kr;
    uint32_t stok;
    uint32_t ntok;
    struct slot *s;
    struct slot *n;
    bool bootstrap;

    if (!M.ready || name == NULL || service_port == NULL || notify_port == NULL) {
        return EINVAL;
    }
    bootstrap = strcmp(name, "com.apple.xpc.launchd.domain.system") == 0;
    if (names_get(name) != 0) {
        return KERN_FAILURE;
    }
    if (slots_reserve(2) != 0 || names_ensure() != 0 || kern_ensure(4) != 0) {
        return ENOMEM;
    }
    recv = construct_service_port(
        name, guard, bootstrap ? MACH_SERVICE_DOMAIN_PORT : MACH_SERVICE_DOMAIN_SYSTEM);
    if (recv == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    kr = port_make_send(recv, MACH_MSG_TYPE_MAKE_SEND, &send);
    if (kr != KERN_SUCCESS) {
        destroy_receive(recv, guard);
        return (int)kr;
    }
    notify = construct_notify_port(guard);
    if (notify == MACH_PORT_NULL) {
        (void)mach_port_deallocate(mach_task_self(), send);
        destroy_receive(recv, guard);
        return KERN_FAILURE;
    }
    if (bootstrap) {
        kr = task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, (mach_port_t)send);
        if (kr != KERN_SUCCESS) {
            destroy_receive(notify, guard);
            (void)mach_port_deallocate(mach_task_self(), send);
            destroy_receive(recv, guard);
            return (int)kr;
        }
    }
    stok = slot_alloc(bootstrap ? TK_BOOTSTRAP : TK_SERVICE);
    ntok = slot_alloc(TK_NOTIFY);
    if (stok == 0 || ntok == 0) {
        if (stok != 0) {
            slot_free(stok);
        }
        destroy_receive(notify, guard);
        (void)mach_port_deallocate(mach_task_self(), send);
        destroy_receive(recv, guard);
        return ENOMEM;
    }
    s = slot_get(stok);
    s->guard = guard;
    s->name = recv;
    s->send_name = send;
    s->notify = ntok;
    s->holds_receive = true;
    name_copy(s->sname, name, sizeof(s->sname));
    n = slot_get(ntok);
    n->guard = guard;
    n->name = notify;
    n->root = stok;
    n->holds_receive = true;
    kern_put(recv, stok);
    kern_put(send, stok);
    kern_put(notify, ntok);
    names_put(name, stok);
    if (bootstrap) {
        M.bootstrap_token = stok;
    }
    kq_watch(s, stok, bootstrap ? KW_DRAIN : KW_FIRST_MESSAGE);
    kq_watch(n, ntok, KW_DRAIN);
    *service_port = stok;
    *notify_port = ntok;
    return 0;
}

int mach_port_notify_create(void *ctx, uint64_t guard, bootstrap_port_t *notify_port)
{
    (void)ctx;
    mach_port_name_t notify;
    uint32_t ntok;
    struct slot *n;

    if (!M.ready || notify_port == NULL) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0 || kern_ensure(1) != 0) {
        return ENOMEM;
    }
    notify = construct_notify_port(guard);
    if (notify == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    ntok = slot_alloc(TK_NOTIFY);
    if (ntok == 0) {
        destroy_receive(notify, guard);
        return ENOMEM;
    }
    n = slot_get(ntok);
    n->guard = guard;
    n->name = notify;
    n->holds_receive = true;
    kern_put(notify, ntok);
    kq_watch(n, ntok, KW_DRAIN);
    *notify_port = ntok;
    return 0;
}

static void cancel_notification(mach_port_name_t target, mach_msg_id_t msgid)
{
    mach_port_t prev = MACH_PORT_NULL;

    if (mach_port_request_notification(mach_task_self(), target, msgid, FALSE, MACH_PORT_NULL,
                                       MACH_MSG_TYPE_MAKE_SEND_ONCE, &prev) == KERN_SUCCESS &&
        prev != MACH_PORT_NULL && prev != MACH_PORT_DEAD) {
        (void)mach_port_deallocate(mach_task_self(), prev);
    }
}

int mach_port_arm_check_in(void *ctx, bootstrap_port_t port, bool no_senders)
{
    (void)ctx;
    struct slot *s = slot_get(port);
    struct slot *n;
    int r;

    if (!M.ready) {
        return EINVAL;
    }
    if (s == NULL || s->kind != TK_SERVICE || !s->holds_receive || s->name == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    n = slot_get(s->notify);
    if (n == NULL || n->kind != TK_NOTIFY || n->name == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    r = arm_notification(s->name, MACH_NOTIFY_PORT_DESTROYED, false, n->name);
    if (r != 0) {
        return r;
    }
    s->armed_destroyed = true;
    if (no_senders) {
        r = arm_notification(s->name, MACH_NOTIFY_NO_SENDERS, true, n->name);
        if (r != 0) {
            cancel_notification(s->name, MACH_NOTIFY_PORT_DESTROYED);
            s->armed_destroyed = false;
            return r;
        }
        s->armed_no_senders = true;
    }
    return 0;
}

int mach_port_arm_dead_name(void *ctx, bootstrap_port_t send, bootstrap_port_t notify_port)
{
    (void)ctx;
    struct slot *root = slot_get(send);
    struct slot *n = slot_get(notify_port);
    int r;

    if (!M.ready) {
        return EINVAL;
    }
    if (root == NULL || (root->kind != TK_REGISTERED && root->kind != TK_SEND) ||
        root->name == MACH_PORT_NULL || root->name == MACH_PORT_DEAD) {
        return KERN_FAILURE;
    }
    if (n == NULL || n->kind != TK_NOTIFY || n->name == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    r = arm_notification(root->name, MACH_NOTIFY_DEAD_NAME, false, n->name);
    if (r != 0) {
        return r;
    }
    n->root = send;
    root->armed_dead_name = true;
    return 0;
}

int mach_port_copy_send(void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send)
{
    (void)ctx;
    struct slot *s;
    struct slot *t;
    mach_port_name_t base;
    mach_port_name_t send;
    kern_return_t kr;
    uint32_t tok;

    if (!M.ready || out_send == NULL) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0 || kern_ensure(1) != 0) {
        return ENOMEM;
    }
    s = slot_get(port);
    if (s == NULL ||
        (s->kind != TK_SERVICE && s->kind != TK_REGISTERED && s->kind != TK_BOOTSTRAP)) {
        return KERN_FAILURE;
    }
    base = s->kind == TK_REGISTERED ? s->name : s->send_name;
    if (base == MACH_PORT_NULL || base == MACH_PORT_DEAD) {
        return KERN_FAILURE;
    }
    kr = port_make_send(base, MACH_MSG_TYPE_COPY_SEND, &send);
    if (kr != KERN_SUCCESS) {
        return (int)kr;
    }
    tok = slot_alloc(TK_SEND);
    if (tok == 0) {
        (void)mach_port_deallocate(mach_task_self(), send);
        return ENOMEM;
    }
    t = slot_get(tok);
    t->name = send;
    t->root = port;
    kern_put(send, tok);
    s = slot_get(port);
    if (s != NULL) {
        s->ext_sends++;
    }
    *out_send = tok;
    return 0;
}

void mach_port_release_send(void *ctx, bootstrap_port_t send)
{
    (void)ctx;
    struct slot *t = slot_get(send);
    struct slot *root;

    if (t == NULL || t->kind != TK_SEND) {
        return;
    }
    if (t->name != MACH_PORT_NULL && t->name != MACH_PORT_DEAD) {
        kern_del(t->name, send);
        (void)mach_port_deallocate(mach_task_self(), t->name);
        t->name = MACH_PORT_NULL;
    }
    root = slot_get(t->root);
    if (root != NULL && root->ext_sends > 0) {
        root->ext_sends--;
    }
    slot_free(send);
}

void mach_port_release(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    struct slot *s = slot_get(port);

    if (s == NULL) {
        return;
    }
    if (s->kind == TK_SEND) {
        mach_port_release_send(ctx, port);
        return;
    }
    if (s->kind == TK_NOTIFY) {
        mach_port_notify_release(ctx, port);
        return;
    }
    if (s->kind == TK_SERVICE || s->kind == TK_BOOTSTRAP) {
        uint32_t ntok = s->notify;

        s->notify = 0;
        if (ntok != 0) {
            mach_port_notify_release(ctx, ntok);
        }
        if (port == M.bootstrap_token) {
            M.bootstrap_token = 0;
        }
        kq_unwatch(s);
        if (s->name != MACH_PORT_NULL) {
            kern_del(s->name, port);
            destroy_receive(s->name, s->guard);
            s->name = MACH_PORT_NULL;
            s->holds_receive = false;
        }
        if (s->send_name != MACH_PORT_NULL) {
            kern_del(s->send_name, port);
            if (s->kind == TK_BOOTSTRAP) {
                (void)task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, MACH_PORT_NULL);
            }
            (void)mach_port_deallocate(mach_task_self(), s->send_name);
            s->send_name = MACH_PORT_NULL;
        }
        names_del(port);
        slot_free(port);
        return;
    }
    if (s->kind == TK_REGISTERED) {
        if (s->name != MACH_PORT_NULL) {
            kern_del(s->name, port);
            (void)mach_port_deallocate(mach_task_self(), s->name);
            s->name = MACH_PORT_NULL;
        }
        slot_free(port);
        return;
    }
}

void mach_port_notify_release(void *ctx, bootstrap_port_t notify_port)
{
    (void)ctx;
    struct slot *n = slot_get(notify_port);

    if (n == NULL || n->kind != TK_NOTIFY) {
        return;
    }
    kq_unwatch(n);
    if (n->name != MACH_PORT_NULL) {
        kern_del(n->name, notify_port);
        destroy_receive(n->name, n->guard);
        n->name = MACH_PORT_NULL;
        n->holds_receive = false;
    }
    slot_free(notify_port);
}

int mach_port_has_messages(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    struct slot *s = slot_get(port);
    mach_port_status_t status;
    mach_msg_type_number_t count = MACH_PORT_RECEIVE_STATUS_COUNT;
    kern_return_t kr;

    if (s == NULL || !s->holds_receive || s->name == MACH_PORT_NULL) {
        return 0;
    }
    memset(&status, 0, sizeof(status));
    kr = mach_port_get_attributes(mach_task_self(), s->name, MACH_PORT_RECEIVE_STATUS,
                                  (mach_port_info_t)&status, &count);
    if (kr != KERN_SUCCESS) {
        return 0;
    }
    return status.mps_msgcount > 0 ? 1 : 0;
}

uint32_t mach_port_send_count(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    struct slot *s = slot_get(port);

    return s != NULL ? s->ext_sends : 0;
}

int mach_port_service_name(void *ctx, bootstrap_port_t port, char *name, size_t cap)
{
    (void)ctx;
    struct slot *s = slot_get(port);

    if (s == NULL || name == NULL || cap == 0) {
        return -1;
    }
    name_copy(name, s->sname, cap);
    return 0;
}

int mach_next_bootstrap_event(void *ctx, struct bootstrap_event *event)
{
    (void)ctx;

    if (event == NULL) {
        return 0;
    }
    return event_pop(event) ? 1 : 0;
}
