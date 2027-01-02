/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * In-memory Mach port model for host tests of Services/launchd/src/mach.c.
 *
 * Rights are counted as the kernel counts them: a task has one Mach name per
 * port (receive, send, send-once and dead-name rights share that name) and a
 * user reference count for each send, send-once and dead-name right. A send
 * right that outlives its port turns into a dead-name right; a dead-name
 * notification carries one additional reference that the receiver has to
 * drop. MACH_NOTIFY_PORT_DESTROYED hands the receive right back under the
 * name the task already holds for the port when it has one. A message sent
 * through a send right does not fit a full queue: the kernel then hands the
 * right back, under a new name when the message had taken the task's last one.
 */

#include "mach_stub.h"

#include <mach/mach.h>
#include <mach/message.h>
#include <mach/notify.h>
#include <mach/port.h>
#include <mach/task.h>
#include <mach/task_special_ports.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/fileport.h>
#include <unistd.h>

NDR_record_t NDR_record = {0};

#define MK_MAX_PORTS 8192 /* a port is not used again: enough for the longest test */
#define MK_MAX_ENTRIES 1024
#define MK_MAX_MSG_BYTES (4096u * 1024u)
#define MK_MAX_DESCRIPTORS 64u
#define MK_QLIMIT 5 /* MACH_PORT_QLIMIT_DEFAULT */

struct mk_msg {
    struct mk_msg *next;
    size_t size;
    unsigned char *bytes;
    int kernel;
    uid_t euid;
    pid_t pid;
};

struct mk_port {
    int used;
    int id;
    int is_client;
    enum mk_kind kind;
    int receive; /* a receive right exists */
    int dead;
    int pd_armed;
    int pd_notify;
    int dn_armed;
    int dn_notify;
    uint32_t dn_name;
    int ns_armed;
    int ns_notify;
    uint64_t guard;
    int service_index;
    int qcount;
    struct mk_msg *qhead;
    struct mk_msg *qtail;
};

struct mk_entry {
    int used;
    uint32_t name;
    int port;
    uint64_t guard;
    int recv;
    int send;
    int send_once;
    int dead;
};

static struct mk_port ports[MK_MAX_PORTS];
static struct mk_entry lents[MK_MAX_ENTRIES];
static struct mk_entry cents[MK_MAX_ENTRIES];
static uint32_t next_lname = 0x100;
static uint32_t next_cname = 0x1000;
static int next_port_id = 1;
static int service_seq;
static uid_t client_euid = 501;
static pid_t client_pid = 4242;
static int failing_watches;
static int guards;
static int kernel_calls;
static bool allowed_any; /* for the send under way */

static struct mk_entry *tab_name(struct mk_entry *tab, uint32_t name);
static struct mk_entry *tab_port(struct mk_entry *tab, int port);
static struct mk_entry *tab_get(struct mk_entry *tab, uint32_t *next, int port, uint64_t guard);
static void prune(struct mk_entry *tab, struct mk_entry *e);
static void port_receive_destroyed(int port);
static void port_die(int port);
static void deliver_dead_name(int notify_port, uint32_t name);
static void deliver_no_senders(int notify_port);
static void deliver_port_destroyed(int notify_port, int port, uint32_t recv_name);
static void destroy_right(struct mk_entry *tab, uint32_t name, unsigned disposition);
static void msg_destroy_rights(struct mk_msg *m);

static struct mk_entry *tab_name(struct mk_entry *tab, uint32_t name)
{
    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        if (tab[i].used && tab[i].name == name) {
            return &tab[i];
        }
    }
    return NULL;
}

static struct mk_entry *tab_port(struct mk_entry *tab, int port)
{
    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        if (tab[i].used && tab[i].port == port) {
            return &tab[i];
        }
    }
    return NULL;
}

static int total_refs(const struct mk_entry *e)
{
    return e->recv + e->send + e->send_once + e->dead;
}

static uint32_t fresh_name(struct mk_entry *tab, uint32_t *next)
{
    for (;;) {
        uint32_t n = (*next)++;
        if (n == MACH_PORT_NULL || n == MACH_PORT_DEAD) {
            continue;
        }
        if (tab_name(tab, n) == NULL) {
            return n;
        }
    }
}

static struct mk_entry *tab_get(struct mk_entry *tab, uint32_t *next, int port, uint64_t guard)
{
    struct mk_entry *e = tab_port(tab, port);

    if (e != NULL) {
        return e;
    }
    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        if (!tab[i].used) {
            memset(&tab[i], 0, sizeof(tab[i]));
            tab[i].used = 1;
            tab[i].name = fresh_name(tab, next);
            tab[i].port = port;
            tab[i].guard = guard;
            return &tab[i];
        }
    }
    fprintf(stderr, "mach_stub: out of entries\n");
    abort();
}

static void prune(struct mk_entry *tab, struct mk_entry *e)
{
    (void)tab;
    if (e->used && total_refs(e) == 0) {
        memset(e, 0, sizeof(*e));
    }
}

/* Destroy the right a failed or rejected message would have delivered. */
static void destroy_right(struct mk_entry *tab, uint32_t name, unsigned disposition)
{
    struct mk_entry *e;

    if (name == MACH_PORT_NULL || name == MACH_PORT_DEAD) {
        return;
    }
    e = tab_name(tab, name);
    if (e == NULL) {
        return;
    }
    switch (disposition) {
    case MACH_MSG_TYPE_MOVE_SEND:
        if (e->send > 0) {
            e->send--;
        }
        break;
    case MACH_MSG_TYPE_MOVE_SEND_ONCE:
        if (e->send_once > 0) {
            e->send_once--;
        }
        break;
    case MACH_MSG_TYPE_MOVE_RECEIVE:
        if (e->recv > 0) {
            int port = e->port;

            e->recv = 0;
            prune(tab, e);
            port_receive_destroyed(port);
            return;
        }
        break;
    default:
        break;
    }
    prune(tab, e);
}

static void msg_destroy_rights(struct mk_msg *m)
{
    mach_msg_header_t *head = (mach_msg_header_t *)(void *)m->bytes;

    if (m->size < sizeof(mach_msg_header_t)) {
        return;
    }
    if ((head->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 &&
        m->size >= sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t)) {
        mach_msg_body_t *body = (mach_msg_body_t *)(void *)(head + 1);
        unsigned n = body->msgh_descriptor_count;

        if (n > MK_MAX_DESCRIPTORS || m->size < sizeof(mach_msg_header_t) +
                                                    sizeof(mach_msg_body_t) +
                                                    n * sizeof(mach_msg_port_descriptor_t)) {
            n = 0;
        }
        for (unsigned i = 0; i < n; i++) {
            mach_msg_port_descriptor_t *d = (mach_msg_port_descriptor_t *)(void *)(body + 1) + i;

            if (d->type == MACH_MSG_PORT_DESCRIPTOR) {
                destroy_right(lents, d->name, d->disposition);
            }
            else if (d->type == MACH_MSG_OOL_DESCRIPTOR) {
                free(((mach_msg_ool_descriptor_t *)(void *)d)->address);
            }
        }
    }
    destroy_right(lents, head->msgh_remote_port, MACH_MSGH_BITS_REMOTE(head->msgh_bits));
}

static int ool_leaks;

static void enqueue(int port, unsigned char *bytes, size_t size, int kernel, uid_t euid, pid_t pid)
{
    struct mk_port *p = &ports[port];
    struct mk_msg *m = calloc(1, sizeof(*m));

    if (m == NULL) {
        abort();
    }
    m->bytes = bytes;
    m->size = size;
    m->kernel = kernel;
    m->euid = euid;
    m->pid = pid;
    if (p->qtail != NULL) {
        p->qtail->next = m;
    }
    else {
        p->qhead = m;
    }
    p->qtail = m;
    p->qcount++;
}

static int notify_ready(int notify_port)
{
    return notify_port >= 0 && ports[notify_port].used && !ports[notify_port].dead &&
           ports[notify_port].receive;
}

static void deliver_dead_name(int notify_port, uint32_t name)
{
    mach_dead_name_notification_t *msg;

    if (!notify_ready(notify_port)) {
        return;
    }
    msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        abort();
    }
    msg->not_header.msgh_bits = 0;
    msg->not_header.msgh_size = (mach_msg_size_t)sizeof(*msg);
    msg->not_header.msgh_remote_port = MACH_PORT_NULL;
    msg->not_header.msgh_local_port = (mach_port_name_t)ports[notify_port].id;
    msg->not_header.msgh_id = MACH_NOTIFY_DEAD_NAME;
    msg->NDR = NDR_record;
    msg->not_port = name;
    enqueue(notify_port, (unsigned char *)msg, sizeof(*msg), 1, 0, 0);
}

static void deliver_no_senders(int notify_port)
{
    mach_no_senders_notification_t *msg;

    if (!notify_ready(notify_port)) {
        return;
    }
    msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        abort();
    }
    msg->not_header.msgh_bits = 0;
    msg->not_header.msgh_size = (mach_msg_size_t)sizeof(*msg);
    msg->not_header.msgh_remote_port = MACH_PORT_NULL;
    msg->not_header.msgh_local_port = (mach_port_name_t)ports[notify_port].id;
    msg->not_header.msgh_id = MACH_NOTIFY_NO_SENDERS;
    msg->NDR = NDR_record;
    msg->not_count = 0;
    enqueue(notify_port, (unsigned char *)msg, sizeof(*msg), 1, 0, 0);
}

static void deliver_port_destroyed(int notify_port, int port, uint32_t recv_name)
{
    mach_port_destroyed_notification_t *msg;

    if (!notify_ready(notify_port)) {
        return;
    }
    (void)port;
    msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        abort();
    }
    msg->not_header.msgh_bits = MACH_MSGH_BITS_COMPLEX;
    msg->not_header.msgh_size = (mach_msg_size_t)sizeof(*msg);
    msg->not_header.msgh_remote_port = MACH_PORT_NULL;
    msg->not_header.msgh_local_port = (mach_port_name_t)ports[notify_port].id;
    msg->not_header.msgh_id = MACH_NOTIFY_PORT_DESTROYED;
    msg->msgh_body.msgh_descriptor_count = 1;
    msg->port.name = recv_name;
    msg->port.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
    msg->port.type = MACH_MSG_PORT_DESCRIPTOR;
    enqueue(notify_port, (unsigned char *)msg, sizeof(*msg), 1, 0, 0);
}

static int total_sends(int port)
{
    int n = 0;

    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        if (lents[i].used && lents[i].port == port) {
            n += lents[i].send + lents[i].send_once;
        }
        if (cents[i].used && cents[i].port == port) {
            n += cents[i].send + cents[i].send_once;
        }
    }
    return n;
}

static void port_die(int port)
{
    struct mk_port *p = &ports[port];
    struct mk_msg *m;

    if (p->dead) {
        return;
    }
    p->dead = 1;
    p->receive = 0;
    p->pd_armed = 0;
    p->ns_armed = 0;
    m = p->qhead;
    p->qhead = NULL;
    p->qtail = NULL;
    p->qcount = 0;
    while (m != NULL) {
        struct mk_msg *next = m->next;

        msg_destroy_rights(m);
        free(m->bytes);
        free(m);
        m = next;
    }
    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        struct mk_entry *e;

        e = &lents[i];
        if (e->used && e->port == port) {
            if (e->send_once > 0) {
                e->dead += e->send_once;
                e->send_once = 0;
            }
            if (e->send > 0) {
                e->dead += e->send;
                e->send = 0;
            }
        }
        e = &cents[i];
        if (e->used && e->port == port) {
            if (e->send_once > 0) {
                e->dead += e->send_once;
                e->send_once = 0;
            }
            if (e->send > 0) {
                e->dead += e->send;
                e->send = 0;
            }
        }
    }
    if (p->dn_armed) {
        struct mk_entry *le;

        p->dn_armed = 0;
        le = tab_name(lents, p->dn_name);
        if (le != NULL && le->port == port && le->dead > 0 && notify_ready(p->dn_notify)) {
            le->dead++;
            deliver_dead_name(p->dn_notify, p->dn_name);
        }
    }
}

static void port_receive_destroyed(int port)
{
    struct mk_port *p = &ports[port];
    struct mk_entry *e;

    p->receive = 0;
    if (p->pd_armed) {
        p->pd_armed = 0;
        if (notify_ready(p->pd_notify)) {
            p->receive = 1;
            e = tab_get(lents, &next_lname, port, p->guard);
            e->recv = 1;
            deliver_port_destroyed(p->pd_notify, port, e->name);
            return;
        }
    }
    port_die(port);
}

static void maybe_no_senders(struct mk_port *p, int port)
{
    if (!p->dead && p->receive && p->ns_armed && total_sends(port) == 0) {
        p->ns_armed = 0;
        deliver_no_senders(p->ns_notify);
    }
}

/* --- Mach calls -------------------------------------------------------- */

mach_port_t mach_task_self(void)
{
    return 1;
}

kern_return_t mach_port_construct(mach_port_t task, mach_port_options_t *options,
                                  mach_port_context_t context, mach_port_name_t *name)
{
    int idx = -1;
    struct mk_entry *e;

    (void)task;
    if (options == NULL || name == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    for (int i = 0; i < MK_MAX_PORTS; i++) {
        if (!ports[i].used) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        return KERN_RESOURCE_SHORTAGE;
    }
    memset(&ports[idx], 0, sizeof(ports[idx]));
    ports[idx].used = 1;
    ports[idx].id = next_port_id++;
    ports[idx].receive = 1;
    ports[idx].guard = (uint64_t)context;
    ports[idx].pd_notify = -1;
    ports[idx].dn_notify = -1;
    ports[idx].ns_notify = -1;
    ports[idx].service_index = -1;
    if ((options->flags & MPO_SERVICE_PORT) != 0) {
        ports[idx].service_index = service_seq++;
    }
    e = tab_get(lents, &next_lname, idx, (uint64_t)context);
    e->recv = 1;
    if ((options->flags & MPO_INSERT_SEND_RIGHT) != 0) {
        e->send++;
    }
    *name = e->name;
    return KERN_SUCCESS;
}

kern_return_t mach_port_destruct(mach_port_t task, mach_port_name_t name, int srdelta,
                                 mach_port_context_t guard)
{
    struct mk_entry *e;
    int port;

    (void)task;
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    if (e->guard != (uint64_t)guard) {
        return KERN_INVALID_ARGUMENT;
    }
    if (e->recv == 0) {
        return KERN_INVALID_RIGHT;
    }
    port = e->port;
    e->recv = 0;
    if (srdelta > 0) {
        e->send -= srdelta;
        if (e->send < 0) {
            e->send = 0;
        }
    }
    prune(lents, e);
    port_receive_destroyed(port);
    return KERN_SUCCESS;
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_name_t name)
{
    struct mk_entry *e;
    struct mk_port *p;

    (void)task;
    if (name == MACH_PORT_NULL || name == MACH_PORT_DEAD) {
        return KERN_SUCCESS;
    }
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    p = &ports[e->port];
    if (e->send > 0) {
        e->send--;
        prune(lents, e);
        maybe_no_senders(p, p - ports);
        return KERN_SUCCESS;
    }
    if (e->send_once > 0) {
        e->send_once--;
        prune(lents, e);
        maybe_no_senders(p, p - ports);
        return KERN_SUCCESS;
    }
    if (e->dead > 0) {
        e->dead--;
        prune(lents, e);
        return KERN_SUCCESS;
    }
    if (e->recv > 0) {
        int port = e->port;

        e->recv = 0;
        prune(lents, e);
        port_receive_destroyed(port);
        return KERN_SUCCESS;
    }
    return KERN_SUCCESS;
}

kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 int delta)
{
    struct mk_entry *e;

    (void)task;
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    switch (right) {
    case MACH_PORT_RIGHT_SEND:
        e->send += delta;
        break;
    case MACH_PORT_RIGHT_SEND_ONCE:
        e->send_once += delta;
        break;
    case MACH_PORT_RIGHT_DEAD_NAME:
        e->dead += delta;
        break;
    case MACH_PORT_RIGHT_RECEIVE:
        if (delta < 0 && e->recv > 0) {
            int port = e->port;

            e->recv = 0;
            prune(lents, e);
            port_receive_destroyed(port);
            return KERN_SUCCESS;
        }
        return KERN_INVALID_ARGUMENT;
    default:
        return KERN_INVALID_ARGUMENT;
    }
    if (e->send < 0 || e->send_once < 0 || e->dead < 0) {
        return KERN_INVALID_ARGUMENT;
    }
    prune(lents, e);
    return KERN_SUCCESS;
}

kern_return_t mach_port_insert_right(mach_port_t task, mach_port_name_t name, mach_port_t poly,
                                     mach_msg_type_name_t polyPoly)
{
    struct mk_entry *e;

    (void)task;
    (void)name;
    e = tab_name(lents, poly);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    if (polyPoly == MACH_MSG_TYPE_MAKE_SEND || polyPoly == MACH_MSG_TYPE_COPY_SEND) {
        if (e->recv == 0 && e->send == 0) {
            return KERN_INVALID_RIGHT;
        }
        e->send++;
        return KERN_SUCCESS;
    }
    if (polyPoly == MACH_MSG_TYPE_MAKE_SEND_ONCE) {
        if (e->recv == 0 && e->send == 0) {
            return KERN_INVALID_RIGHT;
        }
        e->send_once++;
        return KERN_SUCCESS;
    }
    return KERN_INVALID_ARGUMENT;
}

kern_return_t mach_port_extract_right(mach_port_t task, mach_port_name_t name,
                                      mach_msg_type_name_t msgt_name, mach_port_t *poly,
                                      mach_msg_type_name_t *polyPoly)
{
    struct mk_entry *e;

    (void)task;
    if (poly == NULL || polyPoly == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    switch (msgt_name) {
    case MACH_MSG_TYPE_MAKE_SEND:
        if (e->recv == 0 && e->send == 0) {
            return KERN_INVALID_RIGHT;
        }
        e->send++;
        *poly = e->name;
        *polyPoly = MACH_MSG_TYPE_MOVE_SEND;
        return KERN_SUCCESS;
    case MACH_MSG_TYPE_COPY_SEND:
        if (e->send == 0) {
            return KERN_INVALID_RIGHT;
        }
        e->send++;
        *poly = e->name;
        *polyPoly = MACH_MSG_TYPE_MOVE_SEND;
        return KERN_SUCCESS;
    case MACH_MSG_TYPE_MAKE_SEND_ONCE:
        if (e->recv == 0 && e->send == 0) {
            return KERN_INVALID_RIGHT;
        }
        e->send_once++;
        *poly = e->name;
        *polyPoly = MACH_MSG_TYPE_MOVE_SEND_ONCE;
        return KERN_SUCCESS;
    default:
        return KERN_INVALID_ARGUMENT;
    }
}

static kern_return_t prev_send_once(int notify_port, mach_port_t *previous)
{
    struct mk_entry *e;

    if (previous == NULL) {
        return KERN_SUCCESS;
    }
    e = tab_get(lents, &next_lname, notify_port, 0);
    e->send_once++;
    *previous = e->name;
    return KERN_SUCCESS;
}

kern_return_t mach_port_request_notification(mach_port_t task, mach_port_name_t name,
                                             mach_msg_id_t msgid, boolean_t sync,
                                             mach_port_name_t notify,
                                             mach_msg_type_name_t notifyPoly, mach_port_t *previous)
{
    struct mk_entry *e;
    struct mk_entry *ne = NULL;
    struct mk_port *p;
    int nport = -1;

    (void)task;
    (void)notifyPoly;
    if (previous != NULL) {
        *previous = MACH_PORT_NULL;
    }
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    p = &ports[e->port];
    if (notify != MACH_PORT_NULL) {
        ne = tab_name(lents, notify);
        if (ne == NULL) {
            return KERN_INVALID_NAME;
        }
        if (ne->send == 0 && ne->recv == 0 && ne->send_once == 0) {
            return KERN_INVALID_RIGHT;
        }
        nport = ne->port;
    }
    switch (msgid) {
    case MACH_NOTIFY_PORT_DESTROYED:
        if (e->recv == 0) {
            return KERN_INVALID_RIGHT;
        }
        if (p->pd_armed && previous != NULL) {
            prev_send_once(p->pd_notify, previous);
        }
        if (notify != MACH_PORT_NULL) {
            p->pd_armed = 1;
            p->pd_notify = nport;
        }
        else {
            p->pd_armed = 0;
        }
        return KERN_SUCCESS;
    case MACH_NOTIFY_NO_SENDERS:
        if (e->recv == 0) {
            return KERN_INVALID_RIGHT;
        }
        if (p->ns_armed && previous != NULL) {
            prev_send_once(p->ns_notify, previous);
        }
        if (notify != MACH_PORT_NULL) {
            p->ns_armed = 1;
            p->ns_notify = nport;
        }
        else {
            p->ns_armed = 0;
        }
        return KERN_SUCCESS;
    case MACH_NOTIFY_DEAD_NAME:
        if (e->send == 0 && e->send_once == 0 && e->dead == 0) {
            return KERN_INVALID_RIGHT;
        }
        if (p->dn_armed && previous != NULL) {
            prev_send_once(p->dn_notify, previous);
        }
        if (notify == MACH_PORT_NULL) {
            p->dn_armed = 0;
            return KERN_SUCCESS;
        }
        if (e->dead > 0) {
            if (!sync) {
                return KERN_INVALID_ARGUMENT; /* as xnu: only said at once when asked so */
            }
            e->dead++;
            deliver_dead_name(nport, e->name);
            p->dn_armed = 0;
            return KERN_SUCCESS;
        }
        p->dn_armed = 1;
        p->dn_notify = nport;
        p->dn_name = e->name;
        return KERN_SUCCESS;
    default:
        return KERN_INVALID_ARGUMENT;
    }
}

kern_return_t mach_port_get_attributes(mach_port_t task, mach_port_name_t name, int flavor,
                                       mach_port_info_t info, mach_port_type_number_t *count)
{
    struct mk_entry *e;
    mach_port_status_t *status;

    (void)task;
    if (flavor != MACH_PORT_RECEIVE_STATUS || info == NULL || count == NULL ||
        *count < MACH_PORT_RECEIVE_STATUS_COUNT) {
        return KERN_INVALID_ARGUMENT;
    }
    e = tab_name(lents, name);
    if (e == NULL) {
        return KERN_INVALID_NAME;
    }
    status = (mach_port_status_t *)(void *)info;
    memset(status, 0, sizeof(*status));
    status->mps_msgcount = (mach_port_msgcount_t)ports[e->port].qcount;
    *count = MACH_PORT_RECEIVE_STATUS_COUNT;
    return KERN_SUCCESS;
}

kern_return_t task_set_special_port(mach_port_t task, int which, mach_port_name_t port)
{
    const struct mk_entry *e = tab_name(lents, port);

    (void)task;
    if (port != MACH_PORT_NULL && e == NULL) {
        return MACH_SEND_INVALID_RIGHT;
    }
    if (e != NULL && !ports[e->port].dead && ports[e->port].kind == MK_IMMOVABLE) {
        return KERN_INVALID_RIGHT;
    }
    return which == TASK_BOOTSTRAP_PORT ? KERN_SUCCESS : KERN_INVALID_ARGUMENT;
}

kern_return_t task_get_special_port(mach_port_t task, int which, mach_port_t *port)
{
    (void)task;
    (void)which;
    if (port != NULL) {
        *port = MACH_PORT_NULL;
    }
    return KERN_SUCCESS;
}

/* Send a message from launchd's space (replies and descriptors). */
static mach_msg_return_t launchd_send(mach_msg_header_t *msg, mach_msg_size_t size)
{
    unsigned remote_disp;
    uint32_t remote_name;
    struct mk_entry *e;
    int n = 0;
    mach_msg_port_descriptor_t *descs = NULL;

    if (size < sizeof(mach_msg_header_t)) {
        return MACH_SEND_INVALID_HEADER;
    }
    remote_name = msg->msgh_remote_port;
    remote_disp = MACH_MSGH_BITS_REMOTE(msg->msgh_bits);
    if (remote_name != MACH_PORT_NULL && remote_name != MACH_PORT_DEAD) {
        e = tab_name(lents, remote_name);
        if (e == NULL) {
            return MACH_SEND_INVALID_DEST;
        }
        if (ports[e->port].dead) {
            return MACH_SEND_INVALID_DEST;
        }
        switch (remote_disp) {
        case MACH_MSG_TYPE_MOVE_SEND_ONCE:
            if (e->send_once == 0) {
                return MACH_SEND_INVALID_DEST;
            }
            break;
        case MACH_MSG_TYPE_MOVE_SEND:
            if (e->send == 0) {
                return MACH_SEND_INVALID_DEST;
            }
            break;
        case MACH_MSG_TYPE_COPY_SEND:
        case MACH_MSG_TYPE_MAKE_SEND:
        case MACH_MSG_TYPE_MAKE_SEND_ONCE:
            break;
        default:
            return MACH_SEND_INVALID_DEST;
        }
    }
    if ((msg->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        mach_msg_body_t *body;

        if (size < sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t)) {
            return MACH_SEND_INVALID_DATA;
        }
        body = (mach_msg_body_t *)(void *)(msg + 1);
        n = (int)body->msgh_descriptor_count;
        if (n < 0 || n > (int)MK_MAX_DESCRIPTORS ||
            size < sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t) +
                       (mach_msg_size_t)n * sizeof(mach_msg_port_descriptor_t)) {
            return MACH_SEND_INVALID_DATA;
        }
        descs = (mach_msg_port_descriptor_t *)(void *)(body + 1);
        for (int i = 0; i < n; i++) {
            struct mk_entry *de;

            if (descs[i].type == MACH_MSG_OOL_DESCRIPTOR || descs[i].name == MACH_PORT_NULL) {
                continue;
            }
            de = tab_name(lents, descs[i].name);
            if (de == NULL) {
                return MACH_SEND_INVALID_DEST;
            }
            if (ports[de->port].dead) {
                return MACH_SEND_INVALID_DEST;
            }
            if (ports[de->port].kind == MK_IMMOVABLE) {
                guards++;
                return MACH_SEND_INVALID_RIGHT;
            }
            switch (descs[i].disposition) {
            case MACH_MSG_TYPE_MOVE_SEND:
                if (de->send == 0) {
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MOVE_SEND_ONCE:
                if (de->send_once == 0) {
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MOVE_RECEIVE:
                if (de->recv == 0) {
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_COPY_SEND:
            case MACH_MSG_TYPE_MAKE_SEND:
                if (de->send == 0 && de->recv == 0) {
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MAKE_SEND_ONCE:
                if (de->send == 0 && de->recv == 0) {
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            default:
                return MACH_SEND_INVALID_TYPE;
            }
        }
    }
    if (remote_name != MACH_PORT_NULL && remote_name != MACH_PORT_DEAD) {
        int port;

        e = tab_name(lents, remote_name);
        port = e->port;
        if (remote_disp == MACH_MSG_TYPE_MOVE_SEND && ports[port].qcount >= MK_QLIMIT) {
            uint64_t guard = e->guard;

            e->send--;
            prune(lents, e);
            e = tab_get(lents, &next_lname, port, guard);
            e->send++;
            msg->msgh_remote_port = e->name;
            return MACH_SEND_TIMED_OUT;
        }
        switch (remote_disp) {
        case MACH_MSG_TYPE_MOVE_SEND_ONCE:
            e->send_once--;
            prune(lents, e);
            break;
        case MACH_MSG_TYPE_MOVE_SEND:
            e->send--;
            prune(lents, e);
            break;
        case MACH_MSG_TYPE_COPY_SEND:
        case MACH_MSG_TYPE_MAKE_SEND:
        case MACH_MSG_TYPE_MAKE_SEND_ONCE:
            break;
        default:
            break;
        }
    }
    for (int i = 0; i < n; i++) {
        struct mk_entry *de;
        struct mk_entry *ce;

        if (descs[i].type == MACH_MSG_OOL_DESCRIPTOR) {
            /* The receiver has a copy of its own, and frees it. */
            mach_msg_ool_descriptor_t *ool = (mach_msg_ool_descriptor_t *)(void *)&descs[i];
            void *copy = malloc(ool->size);
            size_t page = (size_t)getpagesize();
            size_t rest = (page - ool->size % page) % page;

            /* The real one gets the whole pages, so nothing else may be in them. */
            if ((uintptr_t)ool->address % page != 0) {
                ool_leaks++;
            }
            else {
                for (size_t at = 0; at < rest; at++) {
                    ool_leaks += ((const unsigned char *)ool->address)[ool->size + at] != 0;
                }
            }

            if (copy == NULL) {
                abort();
            }
            memcpy(copy, ool->address, ool->size);
            ool->address = copy;
            continue;
        }
        if (descs[i].name == MACH_PORT_NULL) {
            continue;
        }
        de = tab_name(lents, descs[i].name);
        ce = tab_get(cents, &next_cname, de->port, 0);

        switch (descs[i].disposition) {
        case MACH_MSG_TYPE_MOVE_SEND:
            de->send--;
            ce->send++;
            descs[i].disposition = MACH_MSG_TYPE_MOVE_SEND;
            break;
        case MACH_MSG_TYPE_MOVE_SEND_ONCE:
            de->send_once--;
            ce->send_once++;
            descs[i].disposition = MACH_MSG_TYPE_MOVE_SEND_ONCE;
            break;
        case MACH_MSG_TYPE_MOVE_RECEIVE:
            de->recv = 0;
            ce->recv = 1;
            descs[i].disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
            break;
        case MACH_MSG_TYPE_COPY_SEND:
        case MACH_MSG_TYPE_MAKE_SEND:
            ce->send++;
            descs[i].disposition = MACH_MSG_TYPE_MOVE_SEND;
            break;
        case MACH_MSG_TYPE_MAKE_SEND_ONCE:
            ce->send_once++;
            descs[i].disposition = MACH_MSG_TYPE_MOVE_SEND_ONCE;
            break;
        default:
            break;
        }
        descs[i].name = ce->name;
        prune(lents, de);
    }
    return MACH_MSG_SUCCESS;
}

mach_msg_return_t mach_msg2(void *data, mach_msg_option64_t option, mach_msg_header_t header,
                            mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                            mach_port_t receive_name, uint64_t timeout, uint32_t priority)
{
    mach_msg_header_t *msg = data;
    const mach_msg_option64_t any = option & MACH64_SEND_ANY;
    struct mk_entry *e;

    (void)header;
    (void)priority;
    if ((option & MACH64_SEND_MSG) != 0 && any == 0) {
        /* ipc_validate_kmsg_dest_from_user, for a sender that is a platform program */
        e = tab_name(lents, msg->msgh_remote_port);
        if (e != NULL &&
            (ports[e->port].kind == MK_KERNEL_OBJECT || ports[e->port].kind == MK_TIMER)) {
            guards++;
            return MACH_SEND_INVALID_OPTIONS;
        }
    }
    allowed_any = any != 0;
    return mach_msg(msg, (mach_msg_option_t)(option & 0xffffffffu), send_size, receive_limit,
                    receive_name, (mach_msg_timeout_t)timeout, MACH_PORT_NULL);
}

int mk_guards(void)
{
    return guards;
}

int mk_kernel_calls(void)
{
    return kernel_calls;
}

mach_msg_return_t mach_msg(mach_msg_header_t *msg, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                           mach_port_t receive_name, mach_msg_timeout_t timeout, mach_port_t notify)
{
    (void)notify;
    (void)timeout;
    if ((option & MACH_RCV_MSG) != 0) {
        struct mk_entry *e = tab_name(lents, receive_name);
        struct mk_port *p;
        struct mk_msg *m;
        size_t trailer_size = 0;

        if (e == NULL || e->recv == 0) {
            return MACH_RCV_INVALID_NAME;
        }
        p = &ports[e->port];
        if (p->dead) {
            return MACH_RCV_PORT_DIED;
        }
        m = p->qhead;
        if (m == NULL) {
            return MACH_RCV_TIMED_OUT;
        }
        if ((option & 0x0f000000) != 0) {
            trailer_size = sizeof(mach_msg_audit_trailer_t);
        }
        if (m->size + trailer_size > receive_limit) {
            p->qhead = m->next;
            if (p->qhead == NULL) {
                p->qtail = NULL;
            }
            p->qcount--;
            msg_destroy_rights(m);
            free(m->bytes);
            free(m);
            return MACH_RCV_TOO_LARGE;
        }
        p->qhead = m->next;
        if (p->qhead == NULL) {
            p->qtail = NULL;
        }
        p->qcount--;
        memcpy(msg, m->bytes, m->size);
        if (trailer_size != 0) {
            mach_msg_audit_trailer_t *tr =
                (mach_msg_audit_trailer_t *)(void *)((unsigned char *)msg + round_msg(m->size));

            memset(tr, 0, sizeof(*tr));
            tr->msgh_trailer_type = MACH_MSG_TRAILER_FORMAT_0;
            tr->msgh_trailer_size = (mach_msg_trailer_size_t)trailer_size;
            if (!m->kernel) {
                /* The fields of set_security_token: a different value for each. */
                tr->msgh_audit.val[0] = 10;
                tr->msgh_audit.val[1] = (unsigned)m->euid;
                tr->msgh_audit.val[2] = 12;
                tr->msgh_audit.val[3] = 13;
                tr->msgh_audit.val[4] = 14;
                tr->msgh_audit.val[5] = (unsigned)m->pid;
                tr->msgh_audit.val[6] = 16;
                tr->msgh_audit.val[7] = 17;
            }
        }
        free(m->bytes);
        free(m);
        return MACH_MSG_SUCCESS;
    }
    if ((option & MACH_SEND_MSG) != 0) {
        mach_msg_header_t *head = msg;
        struct mk_entry *e = tab_name(lents, head->msgh_remote_port);
        mach_msg_return_t mr;
        unsigned char *copy;
        int dest_port;

        if (head->msgh_remote_port == MACH_PORT_NULL || head->msgh_remote_port == MACH_PORT_DEAD ||
            e == NULL) {
            return MACH_SEND_INVALID_DEST;
        }
        dest_port = e->port;
        if (ports[dest_port].dead) {
            return MACH_SEND_INVALID_DEST;
        }
        if (ports[dest_port].kind != MK_QUEUE && !allowed_any) {
            guards++; /* the flag that libsyscall takes with a whole libdispatch */
            return MACH_SEND_INVALID_OPTIONS;
        }
        if (ports[dest_port].kind == MK_KERNEL_OBJECT) {
            kernel_calls++;
        }
        mr = launchd_send(msg, send_size);
        if (mr != MACH_MSG_SUCCESS) {
            return mr;
        }
        copy = malloc(send_size);
        if (copy == NULL) {
            abort();
        }
        memcpy(copy, msg, send_size);
        enqueue(dest_port, copy, send_size, 0, 0, 0);
        return MACH_MSG_SUCCESS;
    }
    return MACH_SEND_INVALID_DATA;
}

void mach_msg_destroy(mach_msg_header_t *msg)
{
    struct mk_msg fake;

    memset(&fake, 0, sizeof(fake));
    fake.size = msg->msgh_size;
    fake.bytes = (unsigned char *)(void *)msg;
    msg_destroy_rights(&fake);
}

static uint64_t last_watch;
static int host_port = -1;
static int file_port = -1;
static int nclock_asked;

int kevent(int kq, const struct kevent *changelist, int nchanges, struct kevent *eventlist,
           int nevents, const void *timeout)
{
    (void)kq;
    (void)nchanges;
    (void)eventlist;
    (void)nevents;
    (void)timeout;
    if (changelist->flags & EV_ADD && failing_watches > 0) {
        failing_watches--;
        errno = ENOMEM;
        return -1;
    }
    if (changelist->flags & EV_ADD) {
        last_watch = (uint64_t)(uintptr_t)changelist->udata;
    }
    return 0;
}

uint64_t mk_last_watch(void)
{
    return last_watch;
}

/* --- test helpers ------------------------------------------------------ */

void mk_reset(void)
{
    for (int i = 0; i < MK_MAX_PORTS; i++) {
        struct mk_msg *m = ports[i].qhead;

        while (m != NULL) {
            struct mk_msg *next = m->next;

            free(m->bytes);
            free(m);
            m = next;
        }
    }
    memset(ports, 0, sizeof(ports));
    memset(lents, 0, sizeof(lents));
    memset(cents, 0, sizeof(cents));
    next_lname = 0x100;
    next_cname = 0x1000;
    next_port_id = 1;
    service_seq = 0;
    failing_watches = 0;
    host_port = -1;
    file_port = -1;
    nclock_asked = 0;
    guards = 0;
    kernel_calls = 0;
    allowed_any = false;
    client_euid = 501;
    client_pid = 4242;
}

static int tab_rights(struct mk_entry *tab)
{
    int n = 0;

    for (int i = 0; i < MK_MAX_ENTRIES; i++) {
        if (tab[i].used) {
            n += total_refs(&tab[i]);
        }
    }
    return n;
}

int mk_ool_leaks(void)
{
    return ool_leaks;
}

int mk_launchd_right_count(void)
{
    return tab_rights(lents);
}

int mk_client_right_count(void)
{
    return tab_rights(cents);
}

static int service_port_index(int index)
{
    for (int i = 0; i < MK_MAX_PORTS; i++) {
        if (ports[i].used && ports[i].service_index == index) {
            return i;
        }
    }
    return -1;
}

int mk_service_port_id(int index)
{
    int idx = service_port_index(index);

    return idx >= 0 ? ports[idx].id : -1;
}

static int port_by_id(int id)
{
    for (int i = 0; i < MK_MAX_PORTS; i++) {
        if (ports[i].used && ports[i].id == id) {
            return i;
        }
    }
    return -1;
}

mach_port_name_t mk_service_recv_name(int index)
{
    int idx = service_port_index(index);
    struct mk_entry *e;

    if (idx < 0) {
        return MACH_PORT_NULL;
    }
    e = tab_port(lents, idx);
    return e != NULL ? e->name : MACH_PORT_NULL;
}

mach_port_name_t mk_service_send_name(int index)
{
    return mk_service_recv_name(index);
}

mach_port_name_t mk_client_send_right_for_launchd_name(mach_port_name_t launchd_name)
{
    struct mk_entry *le = tab_name(lents, launchd_name);
    struct mk_entry *ce;

    if (le == NULL) {
        return MACH_PORT_NULL;
    }
    ce = tab_get(cents, &next_cname, le->port, 0);
    ce->send++;
    return ce->name;
}

mach_port_name_t mk_client_reply_port(void)
{
    return mk_client_port(MK_QUEUE);
}

mach_port_name_t mk_client_port(enum mk_kind kind)
{
    int idx = -1;
    struct mk_entry *ce;

    for (int i = 0; i < MK_MAX_PORTS; i++) {
        if (!ports[i].used) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        abort();
    }
    memset(&ports[idx], 0, sizeof(ports[idx]));
    ports[idx].used = 1;
    ports[idx].id = next_port_id++;
    ports[idx].is_client = 1;
    ports[idx].kind = kind;
    ports[idx].receive = 1;
    ports[idx].pd_notify = -1;
    ports[idx].dn_notify = -1;
    ports[idx].ns_notify = -1;
    ports[idx].service_index = -1;
    ce = tab_get(cents, &next_cname, idx, 0);
    ce->recv = 1;
    return ce->name;
}

kern_return_t mk_client_make_send(mach_port_name_t client_recv)
{
    struct mk_entry *ce = tab_name(cents, client_recv);

    if (ce == NULL || (ce->recv == 0 && ce->send == 0)) {
        return KERN_INVALID_NAME;
    }
    ce->send++;
    return KERN_SUCCESS;
}

kern_return_t mk_client_destroy_receive(mach_port_name_t client_recv)
{
    struct mk_entry *ce = tab_name(cents, client_recv);
    int port;

    if (ce == NULL || ce->recv == 0) {
        return KERN_INVALID_RIGHT;
    }
    port = ce->port;
    ce->recv = 0;
    prune(cents, ce);
    port_receive_destroyed(port);
    return KERN_SUCCESS;
}

kern_return_t mk_client_dealloc(mach_port_name_t client_name)
{
    struct mk_entry *ce;
    struct mk_port *p;

    if (client_name == MACH_PORT_NULL || client_name == MACH_PORT_DEAD) {
        return KERN_SUCCESS;
    }
    ce = tab_name(cents, client_name);
    if (ce == NULL) {
        return KERN_INVALID_NAME;
    }
    p = &ports[ce->port];
    if (ce->send > 0) {
        ce->send--;
        prune(cents, ce);
        maybe_no_senders(p, p - ports);
        return KERN_SUCCESS;
    }
    if (ce->send_once > 0) {
        ce->send_once--;
        prune(cents, ce);
        return KERN_SUCCESS;
    }
    if (ce->dead > 0) {
        ce->dead--;
        prune(cents, ce);
        return KERN_SUCCESS;
    }
    if (ce->recv > 0) {
        int port = ce->port;

        ce->recv = 0;
        prune(cents, ce);
        port_receive_destroyed(port);
        return KERN_SUCCESS;
    }
    return KERN_SUCCESS;
}

mach_msg_return_t mk_client_send(mach_port_name_t dest_client_send,
                                 mach_port_name_t reply_client_recv, const void *msg, size_t size)
{
    const mach_msg_header_t *src = msg;
    struct mk_entry *ce;
    struct mk_entry *de;
    struct mk_port *p;
    unsigned char *copy;
    mach_msg_header_t *head;
    unsigned bits_complex;
    uint32_t reply_lname = MACH_PORT_NULL;
    unsigned reply_disp = 0;
    int port;
    unsigned desc_count = 0;
    size_t desc_off = sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t);

    if (size < sizeof(mach_msg_header_t) || size > MK_MAX_MSG_BYTES) {
        return MACH_SEND_INVALID_DATA;
    }
    ce = tab_name(cents, dest_client_send);
    if (ce == NULL || ce->send == 0) {
        return MACH_SEND_INVALID_DEST;
    }
    port = ce->port;
    p = &ports[port];
    if (p->dead || !p->receive) {
        return MACH_SEND_INVALID_DEST;
    }
    bits_complex = src->msgh_bits & MACH_MSGH_BITS_COMPLEX;
    copy = malloc(size);
    if (copy == NULL) {
        abort();
    }
    memcpy(copy, msg, size);
    head = (mach_msg_header_t *)(void *)copy;
    if (bits_complex != 0) {
        mach_msg_body_t *body;

        if (size < desc_off) {
            free(copy);
            return MACH_SEND_INVALID_DATA;
        }
        body = (mach_msg_body_t *)(void *)(head + 1);
        desc_count = body->msgh_descriptor_count;
        if (desc_count > MK_MAX_DESCRIPTORS ||
            size < desc_off + desc_count * sizeof(mach_msg_port_descriptor_t)) {
            free(copy);
            return MACH_SEND_INVALID_DATA;
        }
        for (unsigned i = 0; i < desc_count; i++) {
            mach_msg_port_descriptor_t *d =
                (mach_msg_port_descriptor_t *)(void *)(copy + desc_off) + i;
            struct mk_entry *src_e = tab_name(cents, d->name);

            if (src_e == NULL) {
                free(copy);
                return MACH_SEND_INVALID_DEST;
            }
            switch (d->disposition) {
            case MACH_MSG_TYPE_MOVE_SEND:
                if (src_e->send == 0) {
                    free(copy);
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MOVE_SEND_ONCE:
                if (src_e->send_once == 0) {
                    free(copy);
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MOVE_RECEIVE:
                if (src_e->recv == 0 || ports[src_e->port].dead) {
                    free(copy);
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_COPY_SEND:
            case MACH_MSG_TYPE_MAKE_SEND:
                if (src_e->send == 0 && src_e->recv == 0) {
                    free(copy);
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            case MACH_MSG_TYPE_MAKE_SEND_ONCE:
                if (src_e->send == 0 && src_e->recv == 0) {
                    free(copy);
                    return MACH_SEND_INVALID_DEST;
                }
                break;
            default:
                free(copy);
                return MACH_SEND_INVALID_DATA;
            }
        }
    }
    if (reply_client_recv != MACH_PORT_NULL) {
        struct mk_entry *re = tab_name(cents, reply_client_recv);

        if (re == NULL || (re->recv == 0 && re->send == 0)) {
            free(copy);
            return MACH_SEND_INVALID_REPLY;
        }
        if (ports[re->port].dead) {
            free(copy);
            return MACH_SEND_INVALID_REPLY;
        }
        de = tab_get(lents, &next_lname, re->port, 0);
        if (MACH_MSGH_BITS_LOCAL(src->msgh_bits) == MACH_MSG_TYPE_MAKE_SEND ||
            MACH_MSGH_BITS_LOCAL(src->msgh_bits) == MACH_MSG_TYPE_COPY_SEND) {
            de->send++;
            reply_disp = MACH_MSG_TYPE_MOVE_SEND;
        }
        else {
            de->send_once++;
            reply_disp = MACH_MSG_TYPE_MOVE_SEND_ONCE;
        }
        reply_lname = de->name;
    }
    if (bits_complex != 0) {
        for (unsigned i = 0; i < desc_count; i++) {
            mach_msg_port_descriptor_t *d =
                (mach_msg_port_descriptor_t *)(void *)(copy + desc_off) + i;
            struct mk_entry *src_e = tab_name(cents, d->name);
            struct mk_entry *dst_e = tab_get(lents, &next_lname, src_e->port, src_e->guard);

            switch (d->disposition) {
            case MACH_MSG_TYPE_MOVE_SEND:
                src_e->send--;
                dst_e->send++;
                d->disposition = MACH_MSG_TYPE_MOVE_SEND;
                break;
            case MACH_MSG_TYPE_MOVE_SEND_ONCE:
                src_e->send_once--;
                dst_e->send_once++;
                d->disposition = MACH_MSG_TYPE_MOVE_SEND_ONCE;
                break;
            case MACH_MSG_TYPE_MOVE_RECEIVE:
                src_e->recv = 0;
                dst_e->recv = 1;
                d->disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
                break;
            case MACH_MSG_TYPE_COPY_SEND:
            case MACH_MSG_TYPE_MAKE_SEND:
                dst_e->send++;
                d->disposition = MACH_MSG_TYPE_MOVE_SEND;
                break;
            case MACH_MSG_TYPE_MAKE_SEND_ONCE:
                dst_e->send_once++;
                d->disposition = MACH_MSG_TYPE_MOVE_SEND_ONCE;
                break;
            default:
                break;
            }
            d->name = dst_e->name;
            d->type = MACH_MSG_PORT_DESCRIPTOR;
            prune(cents, src_e);
        }
    }
    de = tab_get(lents, &next_lname, port, p->guard);
    head->msgh_bits = bits_complex | MACH_MSGH_BITS(reply_disp, MACH_MSG_TYPE_MOVE_SEND);
    head->msgh_size = (mach_msg_size_t)size;
    head->msgh_remote_port = reply_lname;
    head->msgh_local_port = de->name;
    head->msgh_id = src->msgh_id;
    enqueue(port, copy, size, 0, client_euid, client_pid);
    return MACH_MSG_SUCCESS;
}

mach_msg_return_t mk_client_recv(mach_port_name_t recv_client, void *buf, size_t cap,
                                 size_t *out_size)
{
    struct mk_entry *ce = tab_name(cents, recv_client);
    struct mk_port *p;
    struct mk_msg *m;

    if (ce == NULL || ce->recv == 0) {
        return MACH_RCV_INVALID_NAME;
    }
    p = &ports[ce->port];
    m = p->qhead;
    if (m == NULL) {
        return MACH_RCV_TIMED_OUT;
    }
    p->qhead = m->next;
    if (p->qhead == NULL) {
        p->qtail = NULL;
    }
    p->qcount--;
    if (m->size > cap) {
        msg_destroy_rights(m);
        free(m->bytes);
        free(m);
        return MACH_RCV_TOO_LARGE;
    }
    memcpy(buf, m->bytes, m->size);
    if (out_size != NULL) {
        *out_size = m->size;
    }
    free(m->bytes);
    free(m);
    return MACH_MSG_SUCCESS;
}

void mk_fail_watches(int count)
{
    failing_watches = count;
}

void mk_set_client_identity(uid_t euid, pid_t pid)
{
    client_euid = euid;
    client_pid = pid;
}

int mk_client_right_is_dead(mach_port_name_t client_name)
{
    struct mk_entry *ce = tab_name(cents, client_name);

    return ce != NULL && ce->dead > 0 && ce->send == 0 && ce->send_once == 0;
}

int mk_launchd_name_is_dead(mach_port_name_t launchd_name)
{
    struct mk_entry *le = tab_name(lents, launchd_name);

    return le != NULL && le->dead > 0;
}

int mk_port_name_is_held(int port_id)
{
    int idx = port_by_id(port_id);

    if (idx < 0) {
        return 0;
    }
    return tab_port(lents, idx) != NULL || tab_port(cents, idx) != NULL;
}

/* Drop the receive right held for the port with this id, in either space. */
void mk_drop_receive(int port_id)
{
    int idx = port_by_id(port_id);
    struct mk_entry *e;

    if (idx < 0) {
        return;
    }
    e = tab_port(cents, idx);
    if (e != NULL && e->recv > 0) {
        (void)mk_client_destroy_receive(e->name);
        return;
    }
    e = tab_port(lents, idx);
    if (e != NULL && e->recv > 0) {
        int port = e->port;

        e->recv = 0;
        prune(lents, e);
        port_receive_destroyed(port);
    }
}

/* --- the host: clock messages and file ports ----------------------------- */

static int clock_asked[8];
static bool clock_refused;

/* A new right to a port whose receive right is the kernel's, so that one left over shows. */
static mach_port_name_t kernel_right(int *port)
{
    mach_port_options_t opts;
    mach_port_name_t name = MACH_PORT_NULL;
    struct mk_entry *e;

    if (*port >= 0) {
        e = tab_get(lents, &next_lname, *port, 0);
        e->send++;
        return e->name;
    }
    memset(&opts, 0, sizeof(opts));
    opts.flags = MPO_INSERT_SEND_RIGHT;
    if (mach_port_construct(mach_task_self(), &opts, 0, &name) != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }
    e = tab_name(lents, name);
    e->recv = 0;
    *port = e->port;
    return name;
}

mach_port_t mach_host_self(void)
{
    return kernel_right(&host_port);
}

kern_return_t host_request_notification(mach_port_t host, int type, mach_port_t port)
{
    const struct mk_entry *e = tab_name(lents, port);

    if (host == MACH_PORT_NULL || type != HOST_NOTIFY_CALENDAR_CHANGE || e == NULL ||
        e->recv == 0 || nclock_asked == 8) {
        return KERN_INVALID_ARGUMENT;
    }
    if (clock_refused) {
        clock_refused = false;
        return KERN_NO_SPACE;
    }
    clock_asked[nclock_asked++] = e->port;
    return KERN_SUCCESS;
}

int mk_set_clock(void)
{
    int asked = nclock_asked;

    nclock_asked = 0;
    for (int i = 0; i < asked; i++) {
        mach_msg_header_t *msg = calloc(1, sizeof(*msg));

        msg->msgh_size = sizeof(*msg);
        msg->msgh_id = HOST_CALENDAR_CHANGED_REPLYID;
        enqueue(clock_asked[i], (unsigned char *)msg, sizeof(*msg), 1, 0, 0);
    }
    return asked;
}

void mk_fail_clock_request(void)
{
    clock_refused = true;
}

int fileport_makeport(int fd, fileport_t *port)
{
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    /* Every descriptor of the test stands for the same open file. */
    *port = kernel_right(&file_port);
    return 0;
}
