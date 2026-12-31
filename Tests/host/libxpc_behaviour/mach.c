/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Mach ports in one process, as far as libxpc relies on them: rights and user
 * references per task, names that become dead names, make-send counts, the
 * no-senders and dead-name notifications, queue limits, and messages that carry
 * send rights, out-of-line memory and an audit token the sender cannot choose.
 * The rules are those of osfmk/ipc in Kernel/xnu; a misuse the kernel reports
 * with an error is reported the same way here.
 */

#include "model.h"

#include <errno.h>
#include <mach/notify.h>
#include <mach/task_special_ports.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_TASKS 64
#define MAX_NAMES 512
#define MAX_PORTS 40
#define DEFAULT_QLIMIT 5u

enum { RECEIVE = 1, SEND = 2, SEND_ONCE = 4, DEAD = 8, SET = 16 };

struct kmsg;

struct port {
    int refs;
    bool alive;
    /* Made by launchd for a service: takes reply ports only (xnu, ipc_policy.c). */
    bool service;
    int senders;
    uint32_t made;
    uint32_t limit;
    uint32_t count;
    struct kmsg *head;
    struct kmsg *tail;
    struct port *no_senders;
    /* The set it is in, in the task that has the receive right. */
    mach_port_t set;
};

struct right {
    struct port *port;
    uint32_t type; /* MACH_MSG_TYPE_PORT_*, 0 for none */
};

struct kmsg {
    struct kmsg *next;
    mach_msg_header_t header;
    struct right reply;
    unsigned char *inline_body;
    size_t inline_length;
    bool complex;
    bool out_of_line;
    void *memory;
    size_t memory_length;
    struct right rights[MAX_PORTS];
    size_t right_count;
    audit_token_t token;
};

struct entry {
    unsigned type;
    unsigned refs;
    struct port *port;
    struct port *dead_name;
    /* A thread's reply port, which lives as long as the thread. */
    bool reply;
};

struct task {
    bool alive;
    audit_token_t token;
    struct entry names[MAX_NAMES];
};

static pthread_mutex_t big = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static struct task tasks[MAX_TASKS];
static int task_count;
static _Thread_local int current;

static void port_unref(struct port *port)
{
    if (port != NULL && --port->refs == 0) {
        free(port);
    }
}

static void post_notification(struct port *to, mach_msg_id_t id, uint32_t value);

static void sender_gone(struct port *port)
{
    if (--port->senders == 0 && port->alive && port->no_senders != NULL) {
        struct port *notify = port->no_senders;

        port->no_senders = NULL;
        post_notification(notify, MACH_NOTIFY_NO_SENDERS, port->made);
        port_unref(notify);
    }
}

static void port_destroy(struct port *port);

static void right_drop(struct right *right)
{
    if (right->port != NULL) {
        if (right->type == MACH_MSG_TYPE_PORT_RECEIVE && right->port->alive) {
            port_destroy(right->port);
        }
        else if (right->type == MACH_MSG_TYPE_PORT_SEND_ONCE) {
            /* A send-once right always yields a message, used or not. */
            post_notification(right->port, MACH_NOTIFY_SEND_ONCE, 0);
        }
        if (right->type == MACH_MSG_TYPE_PORT_SEND) {
            sender_gone(right->port);
        }
        port_unref(right->port);
    }
    memset(right, 0, sizeof(*right));
}

static void kmsg_free(struct kmsg *message)
{
    right_drop(&message->reply);
    for (size_t i = 0; i < message->right_count; i++) {
        right_drop(&message->rights[i]);
    }
    free(message->memory);
    free(message->inline_body);
    free(message);
}

static void port_push(struct port *port, struct kmsg *message)
{
    if (port->tail != NULL) {
        port->tail->next = message;
    }
    else {
        port->head = message;
    }
    port->tail = message;
    port->count++;
    pthread_cond_broadcast(&changed);
}

static void post_notification(struct port *to, mach_msg_id_t id, uint32_t value)
{
    struct kmsg *message;

    if (!to->alive) {
        return;
    }
    message = calloc(1, sizeof(*message));
    message->header.msgh_id = id;
    message->inline_length = 12;
    message->inline_body = calloc(1, message->inline_length);
    memcpy(message->inline_body + 8, &value, sizeof(value));
    port_push(to, message);
}

static struct entry *lookup(int task, mach_port_t name)
{
    if (name == MACH_PORT_NULL || name >= MAX_NAMES || tasks[task].names[name].type == 0) {
        return NULL;
    }
    return &tasks[task].names[name];
}

/* The lowest free name, so that a name given up is soon another right. */
static mach_port_t new_name(int task)
{
    for (mach_port_t name = 1; name < MAX_NAMES; name++) {
        if (tasks[task].names[name].type == 0) {
            return name;
        }
    }
    abort();
}

static void port_destroy(struct port *port)
{
    port->alive = false;
    for (int t = 0; t < task_count; t++) {
        for (mach_port_t name = 1; name < MAX_NAMES; name++) {
            struct entry *entry = &tasks[t].names[name];

            if (entry->port != port || (entry->type & SEND) == 0) {
                continue;
            }
            entry->type = DEAD;
            port->senders--;
            port_unref(port);
            entry->port = NULL;
            if (entry->dead_name != NULL) {
                entry->refs++;
                post_notification(entry->dead_name, MACH_NOTIFY_DEAD_NAME, name);
                port_unref(entry->dead_name);
                entry->dead_name = NULL;
            }
        }
    }
    port_unref(port->no_senders);
    port->no_senders = NULL;
    while (port->head != NULL) {
        struct kmsg *message = port->head;

        port->head = message->next;
        kmsg_free(message);
    }
    port->tail = NULL;
    port->count = 0;
    pthread_cond_broadcast(&changed);
}

static void entry_clear(struct entry *entry)
{
    if (entry->dead_name != NULL) {
        post_notification(entry->dead_name, MACH_NOTIFY_PORT_DELETED, 0);
        port_unref(entry->dead_name);
    }
    memset(entry, 0, sizeof(*entry));
}

static void drop_receive(struct entry *entry)
{
    struct port *port = entry->port;

    port->refs++;
    entry->type &= ~(unsigned)RECEIVE;
    if (entry->type == 0) {
        port_unref(port);
        entry_clear(entry);
    }
    port_destroy(port);
    port_unref(port);
}

static kern_return_t drop_send(struct entry *entry, unsigned count)
{
    struct port *port = entry->port;

    if (entry->refs < count) {
        return KERN_INVALID_VALUE;
    }
    entry->refs -= count;
    if (entry->refs != 0) {
        return KERN_SUCCESS;
    }
    if (entry->type == DEAD) {
        entry_clear(entry);
        return KERN_SUCCESS;
    }
    port->refs++;
    entry->type &= ~(unsigned)SEND;
    if (entry->type == 0) {
        port_unref(port);
        entry_clear(entry);
    }
    sender_gone(port);
    port_unref(port);
    return KERN_SUCCESS;
}

/* Gives the right to the task; returns its name. Empties the right. */
static mach_port_t copyout(int task, struct right *right)
{
    struct port *port = right->port;
    struct entry *entry;
    mach_port_t name;

    if (port == NULL) {
        return MACH_PORT_NULL;
    }
    if (!port->alive) {
        right_drop(right);
        return MACH_PORT_DEAD;
    }
    if (right->type != MACH_MSG_TYPE_PORT_SEND_ONCE) {
        for (name = 1; name < MAX_NAMES; name++) {
            entry = &tasks[task].names[name];
            if (entry->port != port || (entry->type & SEND_ONCE) != 0) {
                continue;
            }
            if (right->type == MACH_MSG_TYPE_PORT_RECEIVE) {
                entry->type |= RECEIVE;
            }
            else {
                if ((entry->type & SEND) != 0) {
                    port->senders--;
                }
                entry->type |= SEND;
                entry->refs++;
            }
            port_unref(port);
            memset(right, 0, sizeof(*right));
            return name;
        }
    }
    name = new_name(task);
    entry = &tasks[task].names[name];
    entry->port = port;
    entry->refs = right->type == MACH_MSG_TYPE_PORT_RECEIVE ? 0 : 1;
    entry->type = right->type == MACH_MSG_TYPE_PORT_SEND_ONCE ? SEND_ONCE
                  : right->type == MACH_MSG_TYPE_PORT_RECEIVE ? RECEIVE
                                                              : SEND;
    memset(right, 0, sizeof(*right));
    return name;
}

static bool copyin(int task, mach_port_t name, uint32_t disposition, struct right *right)
{
    struct entry *entry;

    memset(right, 0, sizeof(*right));
    if (!MACH_PORT_VALID(name)) {
        return true;
    }
    entry = lookup(task, name);
    if (entry == NULL) {
        return false;
    }
    if (disposition == MACH_MSG_TYPE_COPY_SEND) {
        if (entry->type == DEAD) {
            return true;
        }
        if ((entry->type & SEND) == 0) {
            return false;
        }
        entry->port->senders++;
        right->type = MACH_MSG_TYPE_PORT_SEND;
    }
    else if (disposition == MACH_MSG_TYPE_MAKE_SEND) {
        if ((entry->type & RECEIVE) == 0) {
            return false;
        }
        entry->port->senders++;
        entry->port->made++;
        right->type = MACH_MSG_TYPE_PORT_SEND;
    }
    else if (disposition == MACH_MSG_TYPE_MAKE_SEND_ONCE) {
        if ((entry->type & RECEIVE) == 0) {
            return false;
        }
        right->type = MACH_MSG_TYPE_PORT_SEND_ONCE;
    }
    else if (disposition == MACH_MSG_TYPE_MOVE_SEND_ONCE) {
        if (entry->type != SEND_ONCE) {
            return false;
        }
        right->type = MACH_MSG_TYPE_PORT_SEND_ONCE;
        right->port = entry->port;
        entry->port = NULL;
        entry_clear(entry);
        return true;
    }
    else if (disposition == MACH_MSG_TYPE_MOVE_RECEIVE) {
        if (entry->type != RECEIVE) {
            return false;
        }
        right->type = MACH_MSG_TYPE_PORT_RECEIVE;
        right->port = entry->port;
        entry->port = NULL;
        entry_clear(entry);
        return true;
    }
    else {
        return false;
    }
    right->port = entry->port;
    right->port->refs++;
    return true;
}

struct start {
    int task;
    void *(*function)(void *);
    void *argument;
};

static void *thread_start(void *argument)
{
    struct start start = *(struct start *)argument;

    free(argument);
    current = start.task;
    return start.function(start.argument);
}

int task_thread_create(pthread_t *thread, const pthread_attr_t *attributes,
                       void *(*function)(void *), void *argument)
{
    struct start *start = malloc(sizeof(*start));
    int error;

    *start = (struct start){current, function, argument};
    error = pthread_create(thread, attributes, thread_start, start);
    if (error != 0) {
        free(start);
    }
    return error;
}

int task_create(uint32_t pid, uint32_t euid, uint32_t egid)
{
    int task;

    pthread_mutex_lock(&big);
    if (task_count == MAX_TASKS) {
        abort();
    }
    task = task_count++;
    tasks[task].alive = true;
    tasks[task].token = (audit_token_t){{0, euid, egid, euid, egid, pid, 1, pid * 10}};
    pthread_mutex_unlock(&big);
    return task;
}

void task_enter(int task)
{
    current = task;
}

int task_current(void)
{
    return current;
}

void task_exec(int task, uint32_t euid)
{
    pthread_mutex_lock(&big);
    tasks[task].token.val[1] = euid;
    tasks[task].token.val[7]++;
    pthread_mutex_unlock(&big);
}

void task_stop(int task)
{
    pthread_mutex_lock(&big);
    tasks[task].alive = false;
    pthread_mutex_unlock(&big);
}

void model_quiesce(bool quiet)
{
    if (quiet) {
        pthread_mutex_lock(&big);
    }
    else {
        pthread_mutex_unlock(&big);
    }
}

/* Called with the lock held. */
static void set_destroy(int task, mach_port_t set)
{
    for (mach_port_t name = 1; name < MAX_NAMES; name++) {
        struct entry *entry = &tasks[task].names[name];

        if ((entry->type & RECEIVE) != 0 && entry->port->set == set) {
            entry->port->set = MACH_PORT_NULL;
        }
    }
    entry_clear(&tasks[task].names[set]);
}

void task_kill(int task)
{
    pthread_mutex_lock(&big);
    for (mach_port_t name = 1; name < MAX_NAMES; name++) {
        struct entry *entry = &tasks[task].names[name];

        if (entry->type == SET) {
            set_destroy(task, name);
        }
        if ((entry->type & RECEIVE) != 0) {
            drop_receive(entry);
        }
    }
    for (mach_port_t name = 1; name < MAX_NAMES; name++) {
        struct entry *entry = &tasks[task].names[name];

        if ((entry->type & (SEND | DEAD)) != 0) {
            (void)drop_send(entry, entry->refs);
        }
    }
    tasks[task].alive = false;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&big);
}

int task_names(int task)
{
    int used = 0;

    pthread_mutex_lock(&big);
    for (mach_port_t name = 1; name < MAX_NAMES; name++) {
        used += tasks[task].names[name].type != 0 && !tasks[task].names[name].reply;
    }
    pthread_mutex_unlock(&big);
    return used;
}

mach_port_t task_copy_send(int from, mach_port_t name, int to)
{
    struct right right;
    mach_port_t copy = MACH_PORT_NULL;

    pthread_mutex_lock(&big);
    if (copyin(from, name, MACH_MSG_TYPE_COPY_SEND, &right)) {
        copy = copyout(to, &right);
    }
    pthread_mutex_unlock(&big);
    return copy;
}

void port_is_service(mach_port_t name)
{
    pthread_mutex_lock(&big);
    lookup(current, name)->port->service = true;
    pthread_mutex_unlock(&big);
}

mach_port_t task_move_receive(int from, mach_port_t name, int to)
{
    struct right right = {0};
    struct entry *entry;
    mach_port_t moved = MACH_PORT_NULL;

    pthread_mutex_lock(&big);
    entry = lookup(from, name);
    if (entry != NULL && (entry->type & RECEIVE) != 0) {
        right.port = entry->port;
        right.type = MACH_MSG_TYPE_PORT_RECEIVE;
        entry->port->refs++;
        entry->port->set = MACH_PORT_NULL;
        entry->type &= ~(unsigned)RECEIVE;
        if (entry->type == 0) {
            port_unref(entry->port);
            entry->port = NULL;
            entry_clear(entry);
        }
        moved = copyout(to, &right);
    }
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&big);
    return moved;
}

int task_queued(int task, mach_port_t name)
{
    struct entry *entry;
    int count = -1;

    pthread_mutex_lock(&big);
    entry = lookup(task, name);
    if (entry != NULL && entry->port != NULL) {
        count = (int)entry->port->count;
    }
    pthread_mutex_unlock(&big);
    return count;
}

mach_port_t mach_task_self(void)
{
    return (mach_port_t)current + 0x100000u;
}

kern_return_t task_get_special_port(mach_port_t task, int which, mach_port_t *port)
{
    (void)task;
    if (which != TASK_BOOTSTRAP_PORT || port == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    *port = inherited_bootstrap_port;
    return KERN_SUCCESS;
}

kern_return_t mach_port_allocate(mach_port_t task, mach_port_right_t right, mach_port_t *name)
{
    struct port *port;

    (void)task;
    if (right == MACH_PORT_RIGHT_PORT_SET) {
        pthread_mutex_lock(&big);
        *name = new_name(current);
        tasks[current].names[*name].type = SET;
        pthread_mutex_unlock(&big);
        return KERN_SUCCESS;
    }
    if (right != MACH_PORT_RIGHT_RECEIVE) {
        return KERN_INVALID_VALUE;
    }
    pthread_mutex_lock(&big);
    if (!tasks[current].alive) {
        pthread_mutex_unlock(&big);
        return KERN_FAILURE;
    }
    port = calloc(1, sizeof(*port));
    port->refs = 1;
    port->alive = true;
    port->limit = DEFAULT_QLIMIT;
    *name = new_name(current);
    tasks[current].names[*name].type = RECEIVE;
    tasks[current].names[*name].port = port;
    pthread_mutex_unlock(&big);
    return KERN_SUCCESS;
}

kern_return_t mach_port_insert_member(mach_port_t task, mach_port_t name, mach_port_t set)
{
    struct entry *member;
    struct entry *entry;
    kern_return_t kr = KERN_INVALID_RIGHT;

    (void)task;
    pthread_mutex_lock(&big);
    member = lookup(current, name);
    entry = lookup(current, set);
    if (member != NULL && (member->type & RECEIVE) != 0 && entry != NULL && entry->type == SET) {
        member->port->set = set;
        kr = KERN_SUCCESS;
    }
    pthread_mutex_unlock(&big);
    return kr;
}

/* A member of the set that has a message, or NULL: the one named last, as a set
 * promises no order and a notification port comes after the service's. */
static struct entry *set_ready(int task, mach_port_t set, mach_port_t *member)
{
    for (mach_port_t name = MAX_NAMES - 1; name > 0; name--) {
        struct entry *entry = &tasks[task].names[name];

        if ((entry->type & RECEIVE) != 0 && entry->port->set == set && entry->port->head != NULL) {
            *member = name;
            return entry;
        }
    }
    return NULL;
}

static _Thread_local mach_port_t reply_ports[MAX_TASKS];

mach_port_t mig_get_reply_port(void)
{
    mach_port_t *port = &reply_ports[current];

    if (*port == MACH_PORT_NULL) {
        (void)mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, port);
        pthread_mutex_lock(&big);
        lookup(current, *port)->reply = true;
        pthread_mutex_unlock(&big);
    }
    return *port;
}

void mig_dealloc_reply_port(mach_port_t port)
{
    (void)port;
    (void)mach_port_mod_refs(mach_task_self(), reply_ports[current], MACH_PORT_RIGHT_RECEIVE, -1);
    reply_ports[current] = MACH_PORT_NULL;
}

kern_return_t mach_port_insert_right(mach_port_t task, mach_port_t name, mach_port_t source,
                                     mach_msg_type_name_t type)
{
    struct right right;
    kern_return_t kr = KERN_INVALID_RIGHT;

    (void)task;
    pthread_mutex_lock(&big);
    if (name == source && copyin(current, source, type, &right)) {
        kr = copyout(current, &right) == name ? KERN_SUCCESS : KERN_FAILURE;
    }
    pthread_mutex_unlock(&big);
    return kr;
}

kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, mach_port_right_t right,
                                 int delta)
{
    struct entry *entry;
    kern_return_t kr = KERN_SUCCESS;

    (void)task;
    pthread_mutex_lock(&big);
    entry = lookup(current, name);
    if (entry == NULL) {
        kr = KERN_INVALID_NAME;
    }
    else if (right == MACH_PORT_RIGHT_PORT_SET) {
        if (entry->type != SET || delta != -1) {
            kr = KERN_INVALID_RIGHT;
        }
        else {
            set_destroy(current, name);
        }
    }
    else if (right == MACH_PORT_RIGHT_RECEIVE) {
        if ((entry->type & RECEIVE) == 0 || delta != -1) {
            kr = KERN_INVALID_RIGHT;
        }
        else {
            drop_receive(entry);
        }
    }
    else if ((entry->type & SEND) == 0) {
        kr = KERN_INVALID_RIGHT;
    }
    else if (delta > 0) {
        entry->refs += (unsigned)delta;
    }
    else {
        kr = drop_send(entry, (unsigned)-delta);
    }
    pthread_mutex_unlock(&big);
    return kr;
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name)
{
    struct entry *entry;
    kern_return_t kr;

    (void)task;
    pthread_mutex_lock(&big);
    entry = lookup(current, name);
    if (entry == NULL) {
        kr = KERN_INVALID_NAME;
    }
    else if ((entry->type & (SEND | DEAD)) != 0) {
        kr = drop_send(entry, 1);
    }
    else if ((entry->type & SEND_ONCE) != 0) {
        post_notification(entry->port, MACH_NOTIFY_SEND_ONCE, 0);
        port_unref(entry->port);
        entry_clear(entry);
        kr = KERN_SUCCESS;
    }
    else {
        kr = KERN_INVALID_RIGHT;
    }
    pthread_mutex_unlock(&big);
    return kr;
}

kern_return_t mach_port_type(mach_port_t task, mach_port_t name, mach_port_type_t *type)
{
    struct entry *entry;

    (void)task;
    pthread_mutex_lock(&big);
    entry = lookup(current, name);
    *type = 0;
    if (entry != NULL) {
        *type |= (entry->type & SEND) != 0 ? MACH_PORT_TYPE_SEND : 0;
        *type |= (entry->type & RECEIVE) != 0 ? MACH_PORT_TYPE_RECEIVE : 0;
        *type |= (entry->type & SEND_ONCE) != 0 ? MACH_PORT_TYPE_SEND_ONCE : 0;
        *type |= (entry->type & DEAD) != 0 ? MACH_PORT_TYPE_DEAD_NAME : 0;
    }
    pthread_mutex_unlock(&big);
    return entry != NULL ? KERN_SUCCESS : KERN_INVALID_NAME;
}

kern_return_t mach_port_destroy(mach_port_t task, mach_port_t name)
{
    return mach_port_mod_refs(task, name, MACH_PORT_RIGHT_RECEIVE, -1);
}

kern_return_t mach_port_set_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t count)
{
    struct entry *entry;
    kern_return_t kr = KERN_INVALID_RIGHT;

    (void)task;
    if (flavor != MACH_PORT_LIMITS_INFO || count != MACH_PORT_LIMITS_INFO_COUNT) {
        return KERN_INVALID_ARGUMENT;
    }
    pthread_mutex_lock(&big);
    entry = lookup(current, name);
    if (entry != NULL && (entry->type & RECEIVE) != 0) {
        entry->port->limit = (uint32_t)info[0];
        kr = KERN_SUCCESS;
    }
    pthread_mutex_unlock(&big);
    return kr;
}

kern_return_t mach_port_request_notification(mach_port_t task, mach_port_t name, mach_msg_id_t id,
                                             mach_port_mscount_t sync, mach_port_t notify,
                                             mach_msg_type_name_t type, mach_port_t *previous)
{
    struct right to;
    struct entry *entry;
    kern_return_t kr = KERN_SUCCESS;

    (void)task;
    *previous = MACH_PORT_NULL;
    pthread_mutex_lock(&big);
    entry = lookup(current, name);
    if (entry == NULL) {
        pthread_mutex_unlock(&big);
        return KERN_INVALID_NAME;
    }
    if (type != MACH_MSG_TYPE_MAKE_SEND_ONCE || !copyin(current, notify, type, &to)) {
        pthread_mutex_unlock(&big);
        return KERN_INVALID_RIGHT;
    }
    if (id == MACH_NOTIFY_NO_SENDERS && (entry->type & RECEIVE) != 0) {
        if (entry->port->senders == 0 && sync <= entry->port->made) {
            post_notification(to.port, id, entry->port->made);
            port_unref(to.port);
        }
        else {
            port_unref(entry->port->no_senders);
            entry->port->no_senders = to.port;
        }
    }
    else if (id == MACH_NOTIFY_DEAD_NAME && (entry->type & SEND) != 0) {
        struct right armed = {entry->dead_name, MACH_MSG_TYPE_PORT_SEND_ONCE};

        *previous = copyout(current, &armed);
        entry->dead_name = to.port;
    }
    else {
        right_drop(&to);
        kr = entry->type == DEAD ? KERN_INVALID_ARGUMENT : KERN_INVALID_RIGHT;
    }
    pthread_mutex_unlock(&big);
    return kr;
}

kern_return_t vm_deallocate(mach_port_t task, vm_address_t address, vm_size_t size)
{
    (void)task;
    (void)size;
    free((void *)address);
    return KERN_SUCCESS;
}

static bool wait_change(const struct timespec *deadline)
{
    if (deadline == NULL) {
        pthread_cond_wait(&changed, &big);
        return true;
    }
    return pthread_cond_timedwait(&changed, &big, deadline) != ETIMEDOUT;
}

static mach_msg_return_t send_message(mach_msg_header_t *header, const struct timespec *deadline)
{
    const unsigned char *body = (const unsigned char *)(header + 1);
    size_t length = header->msgh_size - sizeof(*header);
    size_t descriptors = 0;
    struct right remote;
    struct kmsg *message;
    struct entry *entry;

    entry = lookup(current, header->msgh_remote_port);
    if (!tasks[current].alive || entry == NULL || (entry->type & (SEND | SEND_ONCE)) == 0 ||
        !copyin(current, header->msgh_remote_port, MACH_MSGH_BITS_REMOTE(header->msgh_bits),
                &remote) ||
        remote.port == NULL) {
        return MACH_SEND_INVALID_DEST;
    }
    entry = lookup(current, header->msgh_local_port);
    if (remote.port->service && entry != NULL && !entry->reply) {
        /* kGUARD_EXC_REQUIRE_REPLY_PORT_SEMANTICS */
        fprintf(stderr, "the kernel kills a client whose reply port is an ordinary port\n");
        abort();
    }
    message = calloc(1, sizeof(*message));
    message->header = *header;
    message->token = tasks[current].token;
    if (!copyin(current, header->msgh_local_port, MACH_MSGH_BITS_LOCAL(header->msgh_bits),
                &message->reply)) {
        kmsg_free(message);
        right_drop(&remote);
        return MACH_SEND_INVALID_REPLY;
    }
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        mach_msg_body_t count;
        size_t offset = sizeof(count);

        message->complex = true;
        memcpy(&count, body, sizeof(count));
        for (uint32_t i = 0; i < count.msgh_descriptor_count; i++) {
            mach_msg_ool_descriptor_t ool;
            mach_msg_port_descriptor_t port;

            if (body[offset + 11] == MACH_MSG_OOL_DESCRIPTOR) {
                memcpy(&ool, body + offset, sizeof(ool));
                offset += sizeof(ool);
                message->out_of_line = true;
                message->memory = malloc(ool.size);
                message->memory_length = ool.size;
                memcpy(message->memory, ool.address, ool.size);
                continue;
            }
            memcpy(&port, body + offset, sizeof(port));
            offset += sizeof(port);
            if (!copyin(current, port.name, port.disposition,
                        &message->rights[message->right_count++])) {
                kmsg_free(message);
                right_drop(&remote);
                return MACH_SEND_INVALID_RIGHT;
            }
        }
        descriptors = offset;
    }
    message->inline_length = length - descriptors;
    message->inline_body = malloc(message->inline_length + 1);
    memcpy(message->inline_body, body + descriptors, message->inline_length);
    while (remote.port->alive && remote.port->count >= remote.port->limit) {
        if (!wait_change(deadline)) {
            unsigned char *out = (unsigned char *)(header + 1) + sizeof(mach_msg_body_t);

            /* The kernel returns the message with rights of its own. */
            header->msgh_remote_port = copyout(current, &remote);
            header->msgh_bits = (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) |
                                MACH_MSGH_BITS(MACH_MSG_TYPE_PORT_SEND, 0u);
            if (message->complex) {
                if (message->out_of_line) {
                    mach_msg_ool_descriptor_t ool;

                    memcpy(&ool, out, sizeof(ool));
                    ool.address = message->memory;
                    ool.deallocate = TRUE;
                    memcpy(out, &ool, sizeof(ool));
                    message->memory = NULL;
                    out += sizeof(ool);
                }
                for (size_t i = 0; i < message->right_count; i++) {
                    mach_msg_port_descriptor_t port;

                    memcpy(&port, out, sizeof(port));
                    port.disposition = message->rights[i].type & 0xffu;
                    port.name = copyout(current, &message->rights[i]);
                    memcpy(out, &port, sizeof(port));
                    out += sizeof(port);
                }
            }
            kmsg_free(message);
            return MACH_SEND_TIMED_OUT;
        }
    }
    if (remote.port->alive) {
        port_push(remote.port, message);
        if (remote.type == MACH_MSG_TYPE_PORT_SEND_ONCE) {
            /* Used up by this message, so it yields no other. */
            port_unref(remote.port);
            remote.port = NULL;
        }
    }
    else {
        kmsg_free(message);
    }
    right_drop(&remote);
    return MACH_MSG_SUCCESS;
}

static mach_msg_return_t receive_message(mach_msg_header_t *header, mach_msg_option_t option,
                                         mach_msg_size_t limit, mach_port_t name,
                                         const struct timespec *deadline)
{
    bool audit = (option & MACH_RCV_TRAILER_ELEMENTS(0xf)) ==
                 MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT);
    mach_msg_audit_trailer_t trailer;
    size_t trailer_size = audit ? sizeof(trailer) : 8;
    unsigned char *out = (unsigned char *)(header + 1);
    struct kmsg *message;
    struct entry *entry;
    struct port *port;
    size_t size;

    for (;;) {
        entry = lookup(current, name);
        if (entry != NULL && entry->type == SET) {
            entry = set_ready(current, name, &name);
            if (entry != NULL) {
                port = entry->port;
                break;
            }
            if (!wait_change(deadline)) {
                return MACH_RCV_TIMED_OUT;
            }
            continue;
        }
        if (entry == NULL || (entry->type & RECEIVE) == 0) {
            return MACH_RCV_INVALID_NAME;
        }
        port = entry->port;
        if (port->head != NULL) {
            break;
        }
        if (!wait_change(deadline)) {
            return MACH_RCV_TIMED_OUT;
        }
    }
    message = port->head;
    port->head = message->next;
    if (port->head == NULL) {
        port->tail = NULL;
    }
    port->count--;
    pthread_cond_broadcast(&changed);

    size = sizeof(*header) + message->inline_length;
    if (message->complex) {
        size += sizeof(mach_msg_body_t) +
                (message->out_of_line ? sizeof(mach_msg_ool_descriptor_t) : 0) +
                message->right_count * sizeof(mach_msg_port_descriptor_t);
    }
    size = (size + 3) & ~(size_t)3;
    if (size + trailer_size > limit) {
        kmsg_free(message);
        return MACH_RCV_TOO_LARGE;
    }
    *header = message->header;
    header->msgh_size = (mach_msg_size_t)size;
    header->msgh_voucher_port = MACH_PORT_NULL;
    header->msgh_bits = message->complex ? MACH_MSGH_BITS_COMPLEX : 0;
    header->msgh_bits |= message->reply.type;
    header->msgh_remote_port = copyout(current, &message->reply);
    header->msgh_local_port = name;
    if (message->complex) {
        mach_msg_body_t body = {(message->out_of_line ? 1 : 0) +
                                (mach_msg_size_t)message->right_count};

        memcpy(out, &body, sizeof(body));
        out += sizeof(body);
        if (message->out_of_line) {
            mach_msg_ool_descriptor_t ool;

            memset(&ool, 0, sizeof(ool));
            ool.address = message->memory;
            ool.size = (mach_msg_size_t)message->memory_length;
            ool.deallocate = TRUE;
            ool.copy = MACH_MSG_VIRTUAL_COPY;
            ool.type = MACH_MSG_OOL_DESCRIPTOR;
            message->memory = NULL;
            memcpy(out, &ool, sizeof(ool));
            out += sizeof(ool);
        }
        for (size_t i = 0; i < message->right_count; i++) {
            mach_msg_port_descriptor_t descriptor;

            memset(&descriptor, 0, sizeof(descriptor));
            descriptor.type = MACH_MSG_PORT_DESCRIPTOR;
            descriptor.disposition = message->rights[i].type & 0xffu;
            descriptor.name = copyout(current, &message->rights[i]);
            memcpy(out, &descriptor, sizeof(descriptor));
            out += sizeof(descriptor);
        }
    }
    memcpy(out, message->inline_body, message->inline_length);
    memset(&trailer, 0, sizeof(trailer));
    trailer.msgh_trailer_size = (uint32_t)trailer_size;
    trailer.msgh_audit = message->token;
    memcpy((unsigned char *)header + size, &trailer, trailer_size);
    kmsg_free(message);
    return MACH_MSG_SUCCESS;
}

mach_msg_return_t mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                           mach_port_t receive_name, mach_msg_timeout_t timeout, mach_port_t notify)
{
    struct timespec deadline;
    const struct timespec *until = NULL;
    mach_msg_return_t kr;

    (void)send_size;
    (void)notify;
    if ((option & (MACH_SEND_TIMEOUT | MACH_RCV_TIMEOUT)) != 0) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += timeout / 1000;
        deadline.tv_nsec += (long)(timeout % 1000) * 1000000;
        if (deadline.tv_nsec >= 1000000000) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000;
        }
        until = &deadline;
    }
    pthread_mutex_lock(&big);
    kr = MACH_MSG_SUCCESS;
    if ((option & MACH_SEND_MSG) != 0) {
        kr = send_message(message, until);
    }
    if (kr == MACH_MSG_SUCCESS && (option & MACH_RCV_MSG) != 0) {
        kr = receive_message(message, option, receive_limit, receive_name, until);
    }
    pthread_mutex_unlock(&big);
    return kr;
}

static void destroy_right(mach_port_t name, uint32_t type)
{
    if (!MACH_PORT_VALID(name)) {
        return;
    }
    if (type == MACH_MSG_TYPE_PORT_RECEIVE) {
        (void)mach_port_mod_refs(mach_task_self(), name, MACH_PORT_RIGHT_RECEIVE, -1);
    }
    else if (type != 0) {
        (void)mach_port_deallocate(mach_task_self(), name);
    }
}

void mach_msg_destroy(mach_msg_header_t *message)
{
    unsigned char *cursor = (unsigned char *)(message + 1);
    mach_msg_body_t body;

    destroy_right(message->msgh_remote_port, MACH_MSGH_BITS_REMOTE(message->msgh_bits));
    if ((message->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return;
    }
    memcpy(&body, cursor, sizeof(body));
    cursor += sizeof(body);
    for (uint32_t i = 0; i < body.msgh_descriptor_count; i++) {
        if (cursor[11] == MACH_MSG_OOL_DESCRIPTOR) {
            mach_msg_ool_descriptor_t ool;

            memcpy(&ool, cursor, sizeof(ool));
            cursor += sizeof(ool);
            if (ool.deallocate) {
                free(ool.address);
            }
        }
        else {
            mach_msg_port_descriptor_t port;

            memcpy(&port, cursor, sizeof(port));
            cursor += sizeof(port);
            destroy_right(port.name, port.disposition);
        }
    }
}
