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
 * opaque 64-bit handles (index into a growable slot table plus a generation)
 * that stay valid across a receive right leaving launchd and coming back.
 */

#include "mach.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <mach/host_notify.h>
#include <mach/mach.h>
#include <mach/message.h>
#include <mach/notify.h>
#include <mach/port.h>
#include <mach/task.h>
#include <mach/task_special_ports.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fileport.h>
#include <unistd.h>

#include "alloc.h"
#include "bootstrap_protocol.h"
#include "bootstrap_protocolServer.h"
#include "control.h"
#include "control_wire.h"
#include "endpoint.h"
#include "map.h"

#define NO_SPECIAL_PORT (-1)
#define MACH_TURN_MESSAGES 32
#define MACH_TURN_CONTROL 16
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
    TK_CLOCK,
};

enum kq_watch {
    KW_NONE = 0,
    KW_FIRST_MESSAGE, /* service receive right before check-in: peek only */
    KW_DRAIN,         /* bootstrap, notify or clock port: messages received here */
};

struct slot {
    enum token_kind kind;
    uint32_t gen;
    bool live;
    bool holds_receive;
    bool notified; /* first-message event already queued */
    bool armed_destroyed;
    bool armed_no_senders;
    bool armed_dead_name;
    bool shared;             /* REGISTERED: in M.same, under its Mach name */
    bool arm_due;            /* REGISTERED: the kernel's request has to be made again for it */
    uint32_t ev_due;         /* event kinds an allocation failure could not enqueue */
    bootstrap_port_t root;   /* owning root token for NOTIFY and SEND */
    bootstrap_port_t notify; /* notification token of a service port */
    uint32_t ext_sends;
    uint64_t scope; /* BOOTSTRAP: whose port it is; 0 is the system domain */
    uint64_t guard;
    mach_port_name_t name; /* receive right, or send right for REGISTERED */
    /*
     * launchd's send right for a service port, held for as long as the slot
     * lives. It keeps the port's name in launchd's space while a job has the
     * receive right, and xnu panics when a guarded service port comes back
     * under another name (ipc_right_copyout_recv_and_unlock_space).
     */
    mach_port_name_t send_name;
    enum kq_watch watch;
    enum kq_watch watch_due; /* what to watch for, while kqueue refuses it */
    int32_t next_free;
    struct map_node
        same; /* the registered ports with one Mach name: one port under several names */
    char sname[ENDPOINT_NAME_MAX];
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
    void (*control)(void *handler, const struct control_request *request);
    void *control_handler;
    struct slot *slots;
    size_t nslots;
    size_t capslots;
    int32_t free_head;
    struct event_ring events;
    bool events_due; /* a slot has an event in ev_due */
    bool arm_due;    /* a slot has arm_due */
    /*
     * The kernel keeps one dead-name request for a name, and a port that was registered under
     * several names has one Mach name here. So the registrations with one Mach name are
     * found here, and what the kernel says once is said to each of them.
     */
    struct map same;
    bool watch_due;         /* a slot has a watch kqueue refused */
    bootstrap_port_t clock; /* the port on which the kernel says that the wall clock changed */
    bool clock_told;        /* it will send one message there at the next change */
} M;

/* The request being served right now (single loop, one message at a time). */
static struct {
    bool active;
    bool kernel;
    pid_t pid;
    uid_t euid;
    uint32_t token[8];
    uint64_t scope; /* of the domain port it came on */
    bootstrap_port_t pending_check_in;
    bootstrap_port_t pending_send;
} cur;

/* The pages a big control request touched stay; no message is ever larger. */
static union {
    mach_msg_header_t head;
    char bytes[CONTROL_REQUEST_MAX + 4096];
} inbox;

static union {
    mach_msg_header_t head;
    char bytes[1024];
} outbox;

/*
 * The place in the table and how often the place was given out. The count has 32 bits: a
 * handle that somebody kept names no later port before its place was used 4 thousand
 * million times.
 */
static bootstrap_port_t token_make(size_t idx, uint32_t gen)
{
    return ((bootstrap_port_t)gen << 32) | (bootstrap_port_t)(idx + 1);
}

static size_t token_index(bootstrap_port_t token)
{
    return (size_t)(token & 0xffffffffu);
}

static struct slot *slot_get(bootstrap_port_t token)
{
    size_t idx;
    uint32_t gen;

    if (token == 0) {
        return NULL;
    }
    idx = token_index(token);
    gen = (uint32_t)(token >> 32);
    if (idx == 0 || idx > M.nslots) {
        return NULL;
    }
    idx--;
    if (!M.slots[idx].live || M.slots[idx].gen != gen || M.slots[idx].kind == TK_FREE) {
        return NULL;
    }
    return &M.slots[idx];
}

static void *libc_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *libc_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void libc_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static const struct alloc libc_mem = {NULL, libc_alloc, libc_realloc, libc_free};

static void same_add(struct slot *s)
{
    if (!s->shared) {
        map_insert(&M.same, &libc_mem, &s->same, s->name);
        s->shared = true;
    }
}

static void same_remove(struct slot *s)
{
    if (s->shared) {
        map_remove(&M.same, &s->same);
        s->shared = false;
    }
}

/* Any registration with this Mach name, or NULL. */
static struct slot *same_any(mach_port_name_t name)
{
    return MAP_ENTRY(map_first(&M.same, name), struct slot, same);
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
    /* The slots may have moved, and the map's nodes are in them. */
    map_free(&M.same, &libc_mem);
    for (size_t i = 0; i < M.nslots; i++) {
        if (slots[i].live && slots[i].shared) {
            map_insert(&M.same, &libc_mem, &slots[i].same, slots[i].name);
        }
    }
    return 0;
}

static bootstrap_port_t slot_alloc(enum token_kind kind)
{
    size_t idx;
    struct slot *s;
    uint32_t gen;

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
    gen = s->gen == UINT32_MAX ? 1 : s->gen + 1;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
    s->kind = kind;
    s->live = true;
    s->next_free = -1;
    return token_make(idx, gen);
}

static void slot_free(bootstrap_port_t token)
{
    struct slot *s = slot_get(token);
    size_t idx;

    if (s == NULL) {
        return;
    }
    idx = token_index(token) - 1;
    same_remove(s);
    s->live = false;
    s->kind = TK_FREE;
    s->next_free = M.free_head;
    M.free_head = (int32_t)idx;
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
                M.events_due = true;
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
    if (!M.events_due) {
        return false;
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
    M.events_due = false;
    return false;
}

/* --- kqueue ------------------------------------------------------------ */

static int kq_watch(struct slot *s, bootstrap_port_t token, enum kq_watch watch)
{
    struct kevent ev;

    EV_SET(&ev, s->name, EVFILT_MACHPORT,
           EV_ADD | EV_ENABLE | (watch == KW_FIRST_MESSAGE ? EV_CLEAR : 0), 0, 0,
           (void *)(uintptr_t)token);
    if (kevent(M.kq, &ev, 1, NULL, 0, NULL) != 0) {
        return errno != 0 ? errno : EIO;
    }
    s->watch = watch;
    s->watch_due = KW_NONE;
    return 0;
}

/*
 * Watches a service port that came back to launchd. Its name is already in
 * use, so there is no caller to refuse: a watch the kernel has no memory for
 * is logged and tried again on every turn of the loop.
 */
static void kq_rewatch(struct slot *s, bootstrap_port_t token)
{
    int error = kq_watch(s, token, KW_FIRST_MESSAGE);

    if (error == 0) {
        return;
    }
    s->watch_due = KW_FIRST_MESSAGE;
    M.watch_due = true;
    if (M.log != NULL) {
        log_message(M.log, LOG_ERROR, "%s: cannot watch the service port: %d", s->sname, error);
    }
}

static void kq_retry_watches(void)
{
    if (!M.watch_due) {
        return;
    }
    M.watch_due = false;
    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];

        if (s->live && s->watch_due != KW_NONE &&
            kq_watch(s, token_make(i, s->gen), s->watch_due) != 0) {
            M.watch_due = true;
        }
    }
}

static void kq_unwatch(struct slot *s)
{
    struct kevent ev;

    s->watch_due = KW_NONE;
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
    memcpy(req->token, cur.token, sizeof(req->token));
    req->domain = cur.scope;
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

/* Asks for a send right, and hands it to the reply that is sent next. */
static kern_return_t request_send_right(const struct endpoint_request *req, mach_port_t *service)
{
    struct endpoint_reply rep;
    struct slot *s;
    int error;

    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    error = endpoint_request(M.domain, req, &rep);
    if (error != 0) {
        return (kern_return_t)error;
    }
    if (rep.kind != ENDPOINT_REPLY_SEND) {
        return KERN_FAILURE;
    }
    s = slot_get(rep.port);
    if (s == NULL || s->name == MACH_PORT_NULL) {
        mach_port_release_send(NULL, rep.port);
        return KERN_FAILURE;
    }
    cur.pending_send = rep.port;
    *service = (mach_port_t)s->name;
    return KERN_SUCCESS;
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
    s->name = MACH_PORT_NULL;
    s->holds_receive = false;
    s->notified = false;
    cur.pending_check_in = rep.port;
    *service = (mach_port_t)moved;
    return KERN_SUCCESS;
}

/*
 * Whether launchd may send the right on. The kernel ends whoever sends an immovable one in a
 * message, and has no call that says which are. But it refuses one as a special port before
 * it looks which port is meant, so for a port that does not exist its answer changes nothing.
 */
static bool can_send_on(mach_port_name_t right)
{
    return task_set_special_port(mach_task_self(), NO_SPECIAL_PORT, (mach_port_t)right) ==
           KERN_INVALID_ARGUMENT;
}

kern_return_t bootstrap_handle_register(mach_port_t bootstrap, mach_port_t service,
                                        service_name_t name, uint64_t flags)
{
    struct endpoint_request req;
    struct endpoint_reply rep;
    struct slot *s;
    mach_port_name_t service_name = (mach_port_name_t)service;
    bootstrap_port_t token;
    int error;

    (void)bootstrap;
    if (M.domain == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!can_send_on(service_name)) {
        (void)mach_port_deallocate(mach_task_self(), service_name);
        return KERN_INVALID_RIGHT;
    }
    token = slot_alloc(TK_REGISTERED);
    if (token == 0) {
        (void)mach_port_deallocate(mach_task_self(), service_name);
        return BOOTSTRAP_NO_MEMORY;
    }
    s = slot_get(token);
    s->name = service_name;
    name_copy(s->sname, name, sizeof(s->sname));
    fill_request(&req, ENDPOINT_ROUTINE_REGISTER, name, flags, true, token, 0, 0, 0, 0);
    memset(&rep, 0, sizeof(rep));
    error = endpoint_request(M.domain, &req, &rep);
    if (error != 0) {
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

    (void)bootstrap;
    fill_request(&req, ENDPOINT_ROUTINE_LOOK_UP, name, flags, false, 0, target, 0, 0, 0);
    return request_send_right(&req, service);
}

kern_return_t bootstrap_handle_look_up_bundle(mach_port_t bootstrap, mach_port_t *service,
                                              service_name_t name, bundle_path_t path)
{
    struct endpoint_request req;

    (void)bootstrap;
    fill_request(&req, ENDPOINT_ROUTINE_LOOK_UP_BUNDLE, name, 0, false, 0, 0, 0, 0, 0);
    req.path = path;
    return request_send_right(&req, service);
}

static void retire_send_slot(bootstrap_port_t token)
{
    struct slot *t = slot_get(token);
    struct slot *root;

    if (t == NULL || t->kind != TK_SEND) {
        return;
    }
    if (t->name != MACH_PORT_NULL) {
        t->name = MACH_PORT_NULL;
    }
    root = slot_get(t->root);
    if (root != NULL && root->ext_sends > 0) {
        root->ext_sends--;
    }
    slot_free(token);
}

/* The rights go into the reply and leave with it; release_reply_descriptors has them else. */
kern_return_t bootstrap_handle_activate_socket(mach_port_t bootstrap, service_name_t name,
                                               socket_ports_t sockets,
                                               mach_msg_type_number_t *socketsCnt)
{
    struct endpoint_request req;
    bootstrap_port_t tokens[ENDPOINT_SOCKETS_MAX];
    size_t count = 0;
    int error;

    _Static_assert(SOCKET_PORTS_MAX == ENDPOINT_SOCKETS_MAX, "the size of the array");
    (void)bootstrap;
    *socketsCnt = 0;
    for (size_t i = 0; i < SOCKET_PORTS_MAX; i++) {
        sockets[i] = MACH_PORT_NULL;
    }
    fill_request(&req, ENDPOINT_ROUTINE_ACTIVATE_SOCKET, name, 0, false, 0, 0, 0, 0, 0);
    error = endpoint_activate_socket(M.domain, &req, tokens, &count);
    if (error != 0) {
        return (kern_return_t)error;
    }
    for (size_t i = 0; i < count; i++) {
        const struct slot *slot = slot_get(tokens[i]);

        sockets[i] = slot != NULL ? slot->name : MACH_PORT_NULL;
        retire_send_slot(tokens[i]);
    }
    *socketsCnt = (mach_msg_type_number_t)count;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_handle_parent(mach_port_t bootstrap, mach_port_t *parent_port)
{
    struct endpoint_request req;

    (void)bootstrap;
    fill_request(&req, ENDPOINT_ROUTINE_PARENT, NULL, 0, false, 0, 0, 0, 0, 0);
    return request_send_right(&req, parent_port);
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

    (void)bootstrap;
    fill_request(&req, ENDPOINT_ROUTINE_SWITCH_SESSION, name, 0, false, 0, 0, 0, 0, 0);
    return request_send_right(&req, session);
}

/* --- message send/receive ---------------------------------------------- */

/*
 * Sends an answer to a port that a client named (ADR-418). The kernel ends a sender that
 * takes a timer port, or an object of the kernel, for a message queue, and what the client
 * named is not for launchd to know. MACH64_SEND_ANY says so. mach_msg chooses its flag by
 * how libdispatch was built, so launchd does not leave the choice to it.
 */
static bool send_reply(mach_msg_header_t *reply)
{
    mach_msg_return_t mr;
    int tries = 0;
    mach_port_name_t remote;
    unsigned remote_disp;

    for (;;) {
        mr = mach_msg2(reply, MACH64_SEND_MSG | MACH64_SEND_TIMEOUT | MACH64_SEND_ANY, *reply,
                       reply->msgh_size, 0, MACH_PORT_NULL, 0, 0);
        if (mr == MACH_MSG_SUCCESS) {
            return true;
        }
        if (mr == MACH_SEND_INTERRUPTED && tries++ < 1) {
            continue;
        }
        break;
    }
    /*
     * A reply that could not be sent leaves its right with launchd. When the
     * queue was full the kernel took the right and handed it back, so it can
     * have a new name: only the header as the call left it names the right.
     */
    remote = reply->msgh_remote_port;
    remote_disp = MACH_MSGH_BITS_REMOTE(reply->msgh_bits);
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
    if (in->msgh_remote_port == MACH_PORT_NULL || in->msgh_remote_port == MACH_PORT_DEAD) {
        return;
    }
    memset(&outbox, 0, sizeof(outbox));
    outbox.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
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

static bool token_path_valid(const bundle_path_t path)
{
    return memchr(path, '\0', sizeof(bundle_path_t)) != NULL;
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
    case 407:
        return (int)sizeof(__Request__look_up_bundle_t);
    case 409:
        return (int)sizeof(__Request__activate_socket_t);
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

static void reclaim_check_in_reply(bootstrap_port_t token, mach_msg_header_t *reply)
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
    kq_rewatch(s, token);
    desc->name = MACH_PORT_NULL;
}

/*
 * A control request (ADR-412). Its payload is always inside the message: launchd
 * would read memory that came out of line through the pager of whoever sent it,
 * and that one may be slow, or fail. False when nobody took the request; then the
 * message still has all it came with.
 */
static bool take_control(mach_msg_header_t *in)
{
    static const size_t body_length_offset = 8; /* Docs/spec/libxpc.md, "Wire format" */
    static const size_t frame = 24;
    const unsigned char *payload = (const unsigned char *)(in + 1);
    struct control_request req;
    uint32_t body_length;

    if (cur.kernel || (in->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 ||
        MACH_MSGH_BITS_REMOTE(in->msgh_bits) != MACH_MSG_TYPE_MOVE_SEND_ONCE ||
        in->msgh_remote_port == MACH_PORT_NULL || in->msgh_remote_port == MACH_PORT_DEAD ||
        M.control == NULL) {
        return false;
    }
    memset(&req, 0, sizeof(req));
    req.bytes = payload;
    req.length = in->msgh_size - sizeof(*in);
    if (req.length >= frame) {
        /* What fills the message up to a multiple of 8 is no part of the payload. */
        memcpy(&body_length, payload + body_length_offset, sizeof(body_length));
        if (body_length <= req.length - frame && req.length - frame - body_length < 8) {
            req.length = frame + body_length;
        }
    }
    memcpy(req.token, cur.token, sizeof(req.token));
    req.euid = cur.euid;
    req.pid = cur.pid;
    req.scope = cur.scope;
    req.reply = in->msgh_remote_port;
    in->msgh_bits &= ~MACH_MSGH_BITS_REMOTE_MASK;
    in->msgh_remote_port = MACH_PORT_NULL;
    M.control(M.control_handler, &req);
    return true;
}

static void drain_bootstrap(bootstrap_port_t token)
{
    unsigned controls = 0;

    for (unsigned turn = 0; turn < MACH_TURN_MESSAGES && controls < MACH_TURN_CONTROL; turn++) {
        struct slot *bs = slot_get(token);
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
        cur.scope = bs->scope;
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
                log_message_for(M.log, LOG_NOBODY, LOG_ERROR,
                                "bootstrap: oversized message dropped");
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
        memcpy(cur.token, audit.val, sizeof(cur.token));
        cur.pending_check_in = 0;
        cur.pending_send = 0;

        /*
         * Only a send-once right gets an answer (ADR-418). It comes from whoever receives at
         * the port; a send right may name anything, an object of the kernel too, and the
         * answer would be a call of it in launchd's name.
         */
        if (in->msgh_remote_port != MACH_PORT_NULL && in->msgh_remote_port != MACH_PORT_DEAD &&
            MACH_MSGH_BITS_REMOTE(in->msgh_bits) != MACH_MSG_TYPE_MOVE_SEND_ONCE) {
            mach_msg_destroy(in);
            cur.active = false;
            continue;
        }
        if (in->msgh_id == CONTROL_MESSAGE_ID) {
            controls++;
            if (!take_control(in)) {
                mach_msg_destroy(in);
            }
            cur.active = false;
            continue;
        }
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
        case 407: {
            __Request__look_up_bundle_t *r = (__Request__look_up_bundle_t *)(void *)in;
            if (!token_name_valid(r->name) || !token_path_valid(r->path)) {
                code = MIG_BAD_ARGUMENTS;
            }
            break;
        }
        case 409: {
            __Request__activate_socket_t *r = (__Request__activate_socket_t *)(void *)in;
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

            /*
             * The handler consumed the send right: the endpoint keeps it when
             * the name was registered, and a refusal released it.
             */
            r->service.name = MACH_PORT_NULL;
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

/* The port of a registration is dead: its reference goes, and its owner hears of it. */
static void registered_died(struct slot *s, bootstrap_port_t notify_token)
{
    same_remove(s);
    if (s->name != MACH_PORT_NULL) {
        if (s->name != MACH_PORT_DEAD) {
            (void)mach_port_deallocate(mach_task_self(), s->name);
        }
        s->name = MACH_PORT_NULL;
    }
    s->armed_dead_name = false;
    s->arm_due = false;
    (void)event_push(BOOTSTRAP_EVENT_DEAD_NAME, notify_token, true);
}

/*
 * The registration whose notify port had the kernel's request is gone, and another one has
 * the same Mach name: the request is made for that one. The kernel swaps a request without
 * allocating, and says at once when the name is dead already. What fails all the same is
 * tried again in the next turn.
 */
static void same_arm_again(mach_port_name_t name)
{
    struct slot *s = same_any(name);
    struct slot *n = s != NULL ? slot_get(s->notify) : NULL;

    if (s == NULL) {
        return;
    }
    if (n == NULL || n->kind != TK_NOTIFY || n->name == MACH_PORT_NULL ||
        arm_notification(name, MACH_NOTIFY_DEAD_NAME, true, n->name) != 0) {
        s->arm_due = true;
        M.arm_due = true;
        return;
    }
    n->armed_dead_name = true;
    s->arm_due = false;
}

static void arm_retry(void)
{
    if (!M.arm_due) {
        return;
    }
    M.arm_due = false;
    for (size_t i = 0; i < M.nslots; i++) {
        struct slot *s = &M.slots[i];

        if (s->live && s->arm_due) {
            s->arm_due = false;
            if (s->shared) {
                same_arm_again(s->name);
            }
        }
    }
}

static void drain_notify(struct slot *ns, bootstrap_port_t notify_token)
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
            kq_rewatch(root, ns->root);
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
            mach_port_name_t dead;
            struct slot *other;

            if ((in->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 ||
                in->msgh_size < (mach_msg_size_t)sizeof(*dn)) {
                destroy_received(in);
                continue;
            }
            /*
             * The name is what the kernel says, not what the slot has: the registration that
             * the request was made for may be gone, and others have the same name.
             */
            dead = dn->not_port;
            if (dead == MACH_PORT_NULL || dead == MACH_PORT_DEAD) {
                continue;
            }
            if (root != NULL && root->kind == TK_REGISTERED && root->name == dead) {
                registered_died(root, notify_token);
            }
            /* The kernel said it once: the other names of the same port hear it from here. */
            while ((other = same_any(dead)) != NULL) {
                registered_died(other, other->notify);
            }
            /*
             * The kernel adds one reference to the dead name carried in the notification.
             * It goes last: until then the name is no other port's.
             */
            (void)mach_port_deallocate(mach_task_self(), dead);
        }
        else {
            destroy_received(in);
        }
    }
}

/* --- the wall clock ----------------------------------------------------- */

/*
 * The kernel sends one message for a request. It is asked again before the change is
 * reported, so a change that comes while the first is handled is not lost.
 */
static bool clock_ask(void)
{
    struct slot *s = slot_get(M.clock);
    mach_port_t host;

    if (s == NULL) {
        bootstrap_port_t token;
        mach_port_options_t opts;
        mach_port_name_t name = MACH_PORT_NULL;

        if (slots_reserve(1) != 0) {
            return false;
        }
        memset(&opts, 0, sizeof(opts));
        if (mach_port_construct(mach_task_self(), &opts, 0, &name) != KERN_SUCCESS) {
            return false;
        }
        token = slot_alloc(TK_CLOCK);
        s = slot_get(token);
        if (s == NULL) {
            destroy_receive(name, 0);
            return false;
        }
        s->name = name;
        s->holds_receive = true;
        if (kq_watch(s, token, KW_DRAIN) != 0) {
            mach_port_release(NULL, token);
            return false;
        }
        M.clock = token;
    }
    host = mach_host_self();
    M.clock_told =
        host_request_notification(host, HOST_NOTIFY_CALENDAR_CHANGE, s->name) == KERN_SUCCESS;
    (void)mach_port_deallocate(mach_task_self(), host);
    return M.clock_told;
}

static void drain_clock(const struct slot *s)
{
    for (unsigned turn = 0; turn < MACH_TURN_MESSAGES; turn++) {
        mach_msg_header_t *in = &inbox.head;
        mach_msg_return_t mr;

        memset(in, 0, sizeof(*in));
        mr = mach_msg(in, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, (mach_msg_size_t)sizeof(inbox),
                      s->name, 0, MACH_PORT_NULL);
        if (mr == MACH_RCV_INTERRUPTED || mr == MACH_RCV_TOO_LARGE) {
            continue;
        }
        if (mr != MACH_MSG_SUCCESS) {
            return;
        }
        /* Only the kernel has a right to this port. */
        if (in->msgh_id == HOST_CALENDAR_CHANGED_REPLYID) {
            M.clock_told = false;
        }
        destroy_received(in);
    }
}

bool mach_clock_changed(void *ctx)
{
    (void)ctx;
    /* Without an answer from the kernel it is asked on every turn, and the change is not lost. */
    return M.ready && !M.clock_told && clock_ask();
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
    map_free(&M.same, &libc_mem);
    free(M.slots);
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
    bootstrap_port_t token;
    struct slot *s;

    if (ev->filter != EVFILT_MACHPORT) {
        return false;
    }
    token = (bootstrap_port_t)(uintptr_t)ev->udata;
    s = slot_get(token);
    if (s == NULL) {
        return false;
    }
    if (ev->flags & EV_EOF) {
        kq_unwatch(s);
    }
    switch (s->kind) {
    case TK_BOOTSTRAP:
        drain_bootstrap(token);
        break;
    case TK_NOTIFY:
        drain_notify(s, token);
        break;
    case TK_CLOCK:
        drain_clock(s);
        if (woken != NULL) {
            *woken |= WAKE_DEMAND;
        }
        return true;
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
    mach_port_name_t recv = MACH_PORT_NULL;
    mach_port_name_t send = MACH_PORT_NULL;
    mach_port_name_t notify = MACH_PORT_NULL;
    kern_return_t kr;
    bootstrap_port_t stok;
    bootstrap_port_t ntok;
    struct slot *s;
    struct slot *n;
    bool bootstrap;
    int error;

    if (!M.ready || name == NULL || service_port == NULL || notify_port == NULL) {
        return EINVAL;
    }
    bootstrap = strcmp(name, SYSTEM_DOMAIN_NAME) == 0;
    if (slots_reserve(2) != 0) {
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
    error = kq_watch(s, stok, bootstrap ? KW_DRAIN : KW_FIRST_MESSAGE);
    if (error == 0) {
        error = kq_watch(n, ntok, KW_DRAIN);
    }
    if (error != 0) {
        mach_port_release(ctx, stok);
        return error;
    }
    *service_port = stok;
    *notify_port = ntok;
    return 0;
}

int mach_domain_port_create(void *ctx, const char *name, uint64_t scope, bootstrap_port_t *port)
{
    /* No pointer: the kernel gives it back only to launchd, which finds the port by its token. */
    uint64_t guard = scope;
    mach_port_name_t recv;
    mach_port_name_t send = MACH_PORT_NULL;
    kern_return_t kr;
    bootstrap_port_t token;
    struct slot *s;
    int error;

    (void)ctx;
    if (!M.ready || name == NULL || port == NULL || scope == 0) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0) {
        return ENOMEM;
    }
    recv = construct_service_port(name, guard, MACH_SERVICE_DOMAIN_PORT);
    if (recv == MACH_PORT_NULL) {
        return KERN_FAILURE;
    }
    kr = port_make_send(recv, MACH_MSG_TYPE_MAKE_SEND, &send);
    if (kr != KERN_SUCCESS) {
        destroy_receive(recv, guard);
        return (int)kr;
    }
    token = slot_alloc(TK_BOOTSTRAP);
    if (token == 0) {
        (void)mach_port_deallocate(mach_task_self(), send);
        destroy_receive(recv, guard);
        return ENOMEM;
    }
    s = slot_get(token);
    s->guard = guard;
    s->scope = scope;
    s->name = recv;
    s->send_name = send;
    s->holds_receive = true;
    name_copy(s->sname, name, sizeof(s->sname));
    error = kq_watch(s, token, KW_DRAIN);
    if (error != 0) {
        mach_port_release(NULL, token);
        return error;
    }
    *port = token;
    return 0;
}

uint32_t mach_domain_port_name(bootstrap_port_t port)
{
    const struct slot *s = slot_get(port);

    return s != NULL && s->kind == TK_BOOTSTRAP ? s->send_name : MACH_PORT_NULL;
}

void mach_control_attach(void *ctx,
                         void (*handle)(void *handler, const struct control_request *request),
                         void *handler)
{
    (void)ctx;
    M.control = handle;
    M.control_handler = handler;
}

/*
 * The kernel gives a receiver the whole pages that out-of-line data lies in, so nothing
 * else may be in them. MACH_MSG_PHYSICAL_COPY would clear the rest, but it waits for room
 * in a map that all processes share.
 */
static void *whole_pages(const unsigned char *bytes, size_t length)
{
    size_t page = (size_t)getpagesize();
    size_t size = (length + page - 1) / page * page;
    void *pages = NULL;

    if (size < length || posix_memalign(&pages, page, size != 0 ? size : page) != 0) {
        return NULL;
    }
    memcpy(pages, bytes, length);
    memset((unsigned char *)pages + length, 0, size - length);
    return pages;
}

int mach_control_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length)
{
    struct {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t payload;
    } out;
    mach_port_name_t remote = (mach_port_name_t)reply;
    void *pages;
    bool sent;

    (void)ctx;
    if (remote == MACH_PORT_NULL || remote == MACH_PORT_DEAD) {
        /* Nobody waits for it any more. */
        return bytes == NULL ? 0 : EPIPE;
    }
    if (bytes == NULL) {
        /* The kernel tells the client that its reply will not come. */
        (void)mach_port_deallocate(mach_task_self(), remote);
        return 0;
    }
    pages = whole_pages(bytes, length);
    if (pages == NULL) {
        (void)mach_port_deallocate(mach_task_self(), remote);
        return ENOMEM;
    }
    memset(&out, 0, sizeof(out));
    out.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | MACH_MSGH_BITS_COMPLEX;
    out.head.msgh_size = (mach_msg_size_t)sizeof(out);
    out.head.msgh_remote_port = remote;
    out.head.msgh_id = CONTROL_MESSAGE_ID;
    out.body.msgh_descriptor_count = 1;
    out.payload.address = pages;
    out.payload.size = (mach_msg_size_t)length;
    out.payload.copy = MACH_MSG_VIRTUAL_COPY;
    out.payload.type = MACH_MSG_OOL_DESCRIPTOR;
    sent = send_reply(&out.head);
    free(pages);
    return sent ? 0 : EIO;
}

int mach_port_notify_create(void *ctx, uint64_t guard, bootstrap_port_t *notify_port)
{
    (void)ctx;
    mach_port_name_t notify;
    bootstrap_port_t ntok;
    struct slot *n;
    int error;

    if (!M.ready || notify_port == NULL) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0) {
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
    error = kq_watch(n, ntok, KW_DRAIN);
    if (error != 0) {
        mach_port_notify_release(ctx, ntok);
        return error;
    }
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
    n->armed_dead_name = true; /* what is said to it is read before it goes */
    root->armed_dead_name = true;
    if (root->kind == TK_REGISTERED) {
        /* The kernel's request is now this one's, for all that have the same Mach name. */
        root->notify = notify_port;
        same_add(root);
    }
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
    bootstrap_port_t tok;

    if (!M.ready || out_send == NULL) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0) {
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
    s = slot_get(port);
    if (s != NULL) {
        s->ext_sends++;
    }
    *out_send = tok;
    return 0;
}

int mach_descriptor_port(void *ctx, int descriptor, bootstrap_port_t *port)
{
    fileport_t send = FILEPORT_NULL;
    bootstrap_port_t token;

    (void)ctx;
    if (!M.ready) {
        return EINVAL;
    }
    if (slots_reserve(1) != 0) {
        return ENOMEM;
    }
    if (fileport_makeport(descriptor, &send) != 0) {
        return errno == EAGAIN ? ENOMEM : errno;
    }
    token = slot_alloc(TK_SEND);
    if (token == 0) {
        (void)mach_port_deallocate(mach_task_self(), send);
        return ENOMEM;
    }
    slot_get(token)->name = send;
    *port = token;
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
    if (s->kind == TK_CLOCK) {
        kq_unwatch(s);
        destroy_receive(s->name, 0);
        slot_free(port);
        return;
    }
    if (s->kind == TK_SERVICE || s->kind == TK_BOOTSTRAP) {
        bootstrap_port_t ntok = s->notify;

        s->notify = 0;
        if (ntok != 0) {
            mach_port_notify_release(ctx, ntok);
        }
        kq_unwatch(s);
        if (s->name != MACH_PORT_NULL) {
            destroy_receive(s->name, s->guard);
            s->name = MACH_PORT_NULL;
            s->holds_receive = false;
        }
        if (s->send_name != MACH_PORT_NULL) {
            if (s->kind == TK_BOOTSTRAP && s->scope == 0) {
                (void)task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, MACH_PORT_NULL);
            }
            (void)mach_port_deallocate(mach_task_self(), s->send_name);
            s->send_name = MACH_PORT_NULL;
        }
        slot_free(port);
        return;
    }
    if (s->kind == TK_REGISTERED) {
        mach_port_name_t name = s->name;
        bool shared = s->shared;

        same_remove(s);
        slot_free(port);
        if (shared) {
            /* Before the reference goes: the kernel's request stays with the name. */
            same_arm_again(name);
        }
        if (name != MACH_PORT_NULL) {
            (void)mach_port_deallocate(mach_task_self(), name);
        }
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
    if (n->armed_dead_name) {
        /*
         * What the kernel has said and nobody has read: each carries a reference to a dead
         * name, which would stay for ever, and other names of that port wait for it.
         */
        drain_notify(n, notify_port);
    }
    kq_unwatch(n);
    if (n->name != MACH_PORT_NULL) {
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
    kq_retry_watches();
    arm_retry();
    return event_pop(event) ? 1 : 0;
}
