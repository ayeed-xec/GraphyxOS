// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#define _GNU_SOURCE
#include "kernel.h"

#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <mach/mk_timer.h>
#include <mach/notify.h>
#include <mach_debug/ipc_info.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "IOSurfaceConnection.h"
#include "testing.h"

#define TASKS 1200
#define NAMES 20000u
#define SETS_OF_PORT 4
#define QUEUE_DEFAULT 5u
#define NUMER 125u // of the timebase, as Apple's processors have it
#define DENOM 3u

long kernel_countdown;
bool kernel_failed;
unsigned long kernel_misuses;
unsigned long kernel_calls;
uint64_t vm_page_size = 4096;

struct memory {
    size_t refs;
    size_t size;
    int file;
    bool external;
    bool purgeable;
    bool pieces;
};

// IOSurface.kext, for the one task that looks surfaces up.
struct iosurface {
    struct iosurface *next;
    struct IOSurfaceInfo info;
    struct memory *memory;
    bool purgeable;
    bool right; // there is one
    int task;   // that has the references
    size_t references;
    size_t uses;
    mach_vm_address_t mapped;
};

struct port {
    size_t refs; // names, rights in messages, requests
    bool alive;
    uint32_t object; // IPC_OTYPE_UNKNOWN for a message queue
    struct memory *memory;
    struct iosurface *iosurface;
    vm_prot_t protection;
    int task; // that receives
    mach_port_name_t name;
    size_t senders;
    uint32_t made;
    uint32_t limit;
    uint32_t count;
    struct message *first;
    struct message *last;
    struct port *no_senders; // whom to tell
    bool guarded;
    uint64_t guard;
    struct set *sets[SETS_OF_PORT];
    uint64_t timer; // ticks, 0 for not set
    struct port *previous_timer;
    struct port *next_timer;
};

struct set {
    struct port **ready; // those with messages, the next one first
    size_t count;
    size_t capacity;
};

struct right {
    struct port *port;
    uint32_t type; // MACH_MSG_TYPE_PORT_*
};

struct message {
    struct message *next;
    struct right to; // the send right it was sent with is its own until it is received
    struct right reply;
    struct right *rights; // for each descriptor; without a port for memory
    size_t right_count;
    audit_token_t token;
    mach_msg_size_t size;
    uint8_t bytes[]; // the header and all, as sent
};

struct name {
    mach_port_type_t type; // 0: free
    uint32_t refs;         // of a send right or a dead name
    struct port *port;
    struct set *set;
    struct port *request; // whom to tell of a dead name, or
    bool request_room;    // of room as well,
    bool armed;           // which a send that had none asked for
};

struct mapping {
    mach_vm_address_t address;
    size_t size;
    struct memory *memory; // NULL for that of a message
    vm_prot_t protection;
};

struct task {
    bool there;
    bool killed;
    audit_token_t token;
    struct name *names;
    mach_port_name_t names_end; // none in use from here on
    size_t names_used;
    struct mapping *mappings;
    size_t mapping_count;
};

static struct task tasks[TASKS];
static int task_count;
static int running;
static struct port *timers;
static struct iosurface *iosurfaces;
static uint32_t iosurface_last;
static uint64_t ticks;

static void *need(void *memory)
{
    if (memory == NULL)
        abort();
    return memory;
}

static void *new_zero(size_t size)
{
    return memset(need(__real_malloc(size)), 0, size);
}

static bool fails(void)
{
    kernel_calls++;
    if (kernel_countdown <= 0 || --kernel_countdown > 0)
        return false;
    kernel_countdown = -1;
    kernel_failed = true;
    return true;
}

static kern_return_t misuse(const char *what, kern_return_t result)
{
    kernel_misuses++;
    if (getenv("KERNEL_TRACE") != NULL)
        fprintf(stderr, "kernel: task %d: %s\n", running, what);
    return result;
}

// ---- ports ----

static void notify(struct port *to, mach_msg_id_t id, uint32_t value);
static void port_die(struct port *port);
static void unmap(int task, mach_vm_address_t address);
static void iosurface_let_go(struct iosurface *surface);

static void port_unref(struct port *port)
{
    if (--port->refs > 0)
        return;
    free(port);
}

static struct port *port_new(uint32_t object)
{
    struct port *port = new_zero(sizeof *port);
    port->alive = true;
    port->object = object;
    port->task = -1;
    port->limit = QUEUE_DEFAULT;
    return port;
}

static void sender_gone(struct port *port)
{
    if (--port->senders > 0 || !port->alive)
        return;
    if (port->object != IPC_OTYPE_UNKNOWN && port->object != IPC_OTYPE_TIMER) {
        port->refs++;
        port_die(port); // nobody can reach a kernel object any more
        port_unref(port);
        return;
    }
    struct port *to = port->no_senders;
    port->no_senders = NULL;
    if (to != NULL) {
        notify(to, MACH_NOTIFY_NO_SENDERS, port->made);
        port_unref(to);
    }
}

static void right_drop(struct right right)
{
    if (right.port == NULL)
        return;
    if (right.type == MACH_MSG_TYPE_PORT_RECEIVE)
        port_die(right.port);
    else if (right.type == MACH_MSG_TYPE_PORT_SEND)
        sender_gone(right.port);
    else
        notify(right.port, MACH_NOTIFY_SEND_ONCE, 0);
    port_unref(right.port);
}

// The right that a message came with has done its work.
static void to_drop(struct message *message)
{
    if (message->to.port == NULL)
        return;
    if (message->to.type == MACH_MSG_TYPE_PORT_SEND)
        sender_gone(message->to.port);
    port_unref(message->to.port);
    message->to.port = NULL;
}

static void message_free(struct message *message)
{
    to_drop(message);
    right_drop(message->reply);
    for (size_t i = 0; i < message->right_count; i++)
        right_drop(message->rights[i]);
    free(message->rights);
    free(message);
}

static void set_add(struct set *set, struct port *port)
{
    for (size_t i = 0; i < set->count; i++) {
        if (set->ready[i] == port)
            return;
    }
    if (set->count == set->capacity) {
        set->capacity = set->capacity * 2 + 8;
        set->ready = need(__real_realloc(set->ready, set->capacity * sizeof *set->ready));
    }
    set->ready[set->count++] = port;
}

static void set_remove(struct set *set, const struct port *port)
{
    for (size_t i = 0; i < set->count; i++) {
        if (set->ready[i] != port)
            continue;
        set->count--;
        memmove(&set->ready[i], &set->ready[i + 1], (set->count - i) * sizeof *set->ready);
        return;
    }
}

static void port_put(struct port *port, struct message *message)
{
    message->next = NULL;
    if (port->last != NULL)
        port->last->next = message;
    else
        port->first = message;
    port->last = message;
    port->count++;
    for (int i = 0; i < SETS_OF_PORT; i++) {
        if (port->sets[i] != NULL)
            set_add(port->sets[i], port);
    }
}

static void notify(struct port *to, mach_msg_id_t id, uint32_t value)
{
    if (!to->alive)
        return;
    struct message *message = new_zero(sizeof *message + sizeof(mach_dead_name_notification_t));
    mach_dead_name_notification_t *notice = (mach_dead_name_notification_t *)message->bytes;
    message->size = offsetof(mach_dead_name_notification_t, trailer);
    notice->not_header.msgh_size = message->size;
    notice->not_header.msgh_id = id;
    notice->not_port = value;
    port_put(to, message); // whatever its limit is
}

static void timer_stop(struct port *port)
{
    if (port->timer == 0)
        return;
    port->timer = 0;
    if (port->previous_timer != NULL)
        port->previous_timer->next_timer = port->next_timer;
    else
        timers = port->next_timer;
    if (port->next_timer != NULL)
        port->next_timer->previous_timer = port->previous_timer;
    port->previous_timer = NULL;
    port->next_timer = NULL;
}

static void request_fire(struct name *entry, mach_msg_id_t id, uint32_t value)
{
    struct port *to = entry->request;
    entry->request = NULL;
    entry->armed = false;
    if (to == NULL)
        return;
    notify(to, id, value);
    port_unref(to);
}

static void name_free(struct task *t, struct name *entry)
{
    struct port *port = entry->port;
    struct port *to = entry->request;
    uint32_t number = (uint32_t)(entry - t->names);
    memset(entry, 0, sizeof *entry);
    t->names_used--;
    if (to != NULL) {
        notify(to, MACH_NOTIFY_PORT_DELETED, number);
        port_unref(to);
    }
    if (port != NULL)
        port_unref(port);
}

// The receive right is gone.
static void port_die(struct port *port)
{
    if (!port->alive)
        return;
    port->alive = false;
    port->refs++;
    timer_stop(port);
    for (int i = 0; i < SETS_OF_PORT; i++) {
        if (port->sets[i] != NULL)
            set_remove(port->sets[i], port);
        port->sets[i] = NULL;
    }
    if (port->no_senders != NULL)
        port_unref(port->no_senders);
    port->no_senders = NULL;
    for (int i = 0; i < task_count; i++) {
        for (mach_port_name_t n = 1; n < tasks[i].names_end && port->senders > 0; n++) {
            struct name *entry = &tasks[i].names[n];
            if (entry->port != port || (entry->type & MACH_PORT_TYPE_SEND) == 0)
                continue;
            port->senders--;
            entry->port = NULL;
            entry->type = MACH_PORT_TYPE_DEAD_NAME;
            if (entry->request != NULL)
                entry->refs++; // the notification's
            request_fire(entry, MACH_NOTIFY_DEAD_NAME, n);
            port_unref(port);
        }
    }
    while (port->first != NULL) {
        struct message *message = port->first;
        port->first = message->next;
        message_free(message);
    }
    port->last = NULL;
    port->count = 0;
    if (port->memory != NULL && --port->memory->refs == 0) {
        close(port->memory->file);
        free(port->memory);
    }
    port->memory = NULL;
    if (port->iosurface != NULL) {
        port->iosurface->right = false;
        iosurface_let_go(port->iosurface);
    }
    port->iosurface = NULL;
    port_unref(port);
}

// ---- names ----

static struct name *name_find(mach_port_name_t name, mach_port_type_t type)
{
    struct task *t = &tasks[running];
    if (name == MACH_PORT_NULL || name >= t->names_end || (t->names[name].type & type) == 0)
        return NULL;
    return &t->names[name];
}

// The lowest that is free, so that a name used too late is soon another right.
static struct name *name_new(int task)
{
    struct task *t = &tasks[task];
    mach_port_name_t name = 1;
    while (name < t->names_end && t->names[name].type != 0)
        name++;
    if (name == NAMES)
        abort();
    if (name >= t->names_end)
        t->names_end = name + 1;
    t->names_used++;
    return &t->names[name];
}

static struct name *name_of_port(int task, const struct port *port)
{
    struct task *t = &tasks[task];
    for (mach_port_name_t n = 1; n < t->names_end; n++) {
        if (t->names[n].port == port && t->names[n].type != MACH_PORT_TYPE_SEND_ONCE)
            return &t->names[n];
    }
    return NULL;
}

// Gives a right to a task. `right` had a reference to the port, and that goes to the name.
static mach_port_name_t copy_out(int task, struct right right)
{
    struct port *port = right.port;
    if (port == NULL)
        return MACH_PORT_NULL;
    if (!port->alive) {
        port_unref(port);
        return MACH_PORT_DEAD;
    }
    struct name *entry =
        right.type == MACH_MSG_TYPE_PORT_SEND_ONCE ? NULL : name_of_port(task, port);
    if (entry == NULL) {
        entry = name_new(task);
        entry->port = port;
    }
    else {
        port_unref(port);
    }
    if (right.type == MACH_MSG_TYPE_PORT_RECEIVE) {
        entry->type |= MACH_PORT_TYPE_RECEIVE;
        port->task = task;
        port->name = (mach_port_name_t)(entry - tasks[task].names);
    }
    else if (right.type == MACH_MSG_TYPE_PORT_SEND_ONCE) {
        entry->type = MACH_PORT_TYPE_SEND_ONCE;
        entry->refs = 1;
    }
    else {
        if ((entry->type & MACH_PORT_TYPE_SEND) != 0)
            port->senders--; // a name counts once, however often it was given
        entry->type |= MACH_PORT_TYPE_SEND;
        entry->refs++;
    }
    return (mach_port_name_t)(entry - tasks[task].names);
}

static void send_drop(struct name *entry)
{
    struct task *t = &tasks[running];
    if (--entry->refs > 0)
        return;
    if (entry->type == MACH_PORT_TYPE_DEAD_NAME) {
        name_free(t, entry);
        return;
    }
    struct port *port = entry->port;
    port->refs++;
    entry->type &= ~MACH_PORT_TYPE_SEND;
    if (entry->type == 0) {
        name_free(t, entry);
    }
    else if (entry->request != NULL) {
        request_fire(entry, MACH_NOTIFY_PORT_DELETED, (uint32_t)(entry - t->names));
    }
    sender_gone(port);
    port_unref(port);
}

static void receive_drop(struct name *entry)
{
    struct task *t = &tasks[running];
    struct port *port = entry->port;
    port->refs++;
    entry->type &= ~MACH_PORT_TYPE_RECEIVE;
    if (entry->type == 0)
        name_free(t, entry);
    port_die(port);
    port_unref(port);
}

// false: there is no such right.
static bool copy_in(mach_port_name_t name, uint32_t how, struct right *right)
{
    *right = (struct right){0};
    if (!MACH_PORT_VALID(name))
        return true;
    struct name *entry = name_find(name, MACH_PORT_TYPE_ALL_RIGHTS);
    if (entry == NULL || entry->set != NULL)
        return false;
    if (entry->type == MACH_PORT_TYPE_DEAD_NAME) {
        if (how == MACH_MSG_TYPE_MOVE_SEND)
            send_drop(entry);
        return true;
    }
    struct port *port = entry->port;
    const bool receives = (entry->type & MACH_PORT_TYPE_RECEIVE) != 0;
    const bool sends = (entry->type & MACH_PORT_TYPE_SEND) != 0;
    switch (how) {
    case MACH_MSG_TYPE_MAKE_SEND:
    case MACH_MSG_TYPE_MAKE_SEND_ONCE:
        if (!receives)
            return false;
        break;
    case MACH_MSG_TYPE_COPY_SEND:
    case MACH_MSG_TYPE_MOVE_SEND:
        if (!sends)
            return false;
        break;
    case MACH_MSG_TYPE_MOVE_SEND_ONCE:
        if (entry->type != MACH_PORT_TYPE_SEND_ONCE)
            return false;
        break;
    case MACH_MSG_TYPE_MOVE_RECEIVE:
        if (!receives || port->guarded)
            return false;
        break;
    default:
        return false;
    }
    port->refs++;
    right->port = port;
    if (how == MACH_MSG_TYPE_MAKE_SEND_ONCE) {
        right->type = MACH_MSG_TYPE_PORT_SEND_ONCE;
    }
    else if (how == MACH_MSG_TYPE_MOVE_SEND_ONCE) {
        right->type = MACH_MSG_TYPE_PORT_SEND_ONCE;
        name_free(&tasks[running], entry);
    }
    else if (how == MACH_MSG_TYPE_MOVE_RECEIVE) {
        right->type = MACH_MSG_TYPE_PORT_RECEIVE;
        for (int i = 0; i < SETS_OF_PORT; i++) {
            if (port->sets[i] != NULL)
                set_remove(port->sets[i], port);
            port->sets[i] = NULL;
        }
        port->task = -1;
        entry->type &= ~MACH_PORT_TYPE_RECEIVE;
        if (entry->type == 0)
            name_free(&tasks[running], entry);
    }
    else {
        right->type = MACH_MSG_TYPE_PORT_SEND;
        port->senders++;
        port->made += how == MACH_MSG_TYPE_MAKE_SEND;
        if (how == MACH_MSG_TYPE_MOVE_SEND)
            send_drop(entry);
    }
    return true;
}

mach_port_t mach_task_self(void)
{
    return 0x103;
}

kern_return_t mach_port_allocate(mach_port_t task, mach_port_right_t right, mach_port_name_t *name)
{
    (void)task;
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    if (right == MACH_PORT_RIGHT_RECEIVE) {
        struct port *port = port_new(IPC_OTYPE_UNKNOWN);
        port->refs = 1;
        *name = copy_out(running, (struct right){port, MACH_MSG_TYPE_PORT_RECEIVE});
        return KERN_SUCCESS;
    }
    if (right != MACH_PORT_RIGHT_PORT_SET)
        abort();
    struct name *entry = name_new(running);
    entry->type = MACH_PORT_TYPE_PORT_SET;
    entry->set = new_zero(sizeof *entry->set);
    *name = (mach_port_name_t)(entry - tasks[running].names);
    return KERN_SUCCESS;
}

kern_return_t mach_port_construct(mach_port_t task, mach_port_options_t *options,
                                  mach_port_context_t context, mach_port_name_t *name)
{
    kern_return_t result = mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, name);
    if (result != KERN_SUCCESS)
        return result;
    struct port *port = tasks[running].names[*name].port;
    port->guarded = (options->flags & MPO_CONTEXT_AS_GUARD) != 0;
    port->guard = context;
    if ((options->flags & MPO_QLIMIT) != 0)
        port->limit = options->mpl.mpl_qlimit;
    struct right right;
    if ((options->flags & MPO_INSERT_SEND_RIGHT) != 0 &&
        copy_in(*name, MACH_MSG_TYPE_MAKE_SEND, &right))
        copy_out(running, right);
    return KERN_SUCCESS;
}

kern_return_t mach_port_destruct(mach_port_t task, mach_port_name_t name, mach_port_delta_t send,
                                 mach_port_context_t guard)
{
    (void)task;
    struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
    if (entry == NULL || send != 0)
        return misuse("destruct of a name that is not there", KERN_INVALID_NAME);
    if (entry->port->guarded && entry->port->guard != guard) {
        tasks[running].killed = true;
        return misuse("destruct with another guard", KERN_INVALID_ARGUMENT);
    }
    receive_drop(entry);
    return KERN_SUCCESS;
}

kern_return_t mach_port_insert_right(mach_port_t task, mach_port_name_t name, mach_port_t source,
                                     natural_t type)
{
    (void)task;
    struct right right;
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    if (name != source || !copy_in(source, type, &right))
        return misuse("insert of a right that is not there", KERN_INVALID_RIGHT);
    copy_out(running, right);
    return KERN_SUCCESS;
}

kern_return_t mach_port_insert_member(mach_port_t task, mach_port_name_t name, mach_port_name_t set)
{
    (void)task;
    struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
    struct name *in = name_find(set, MACH_PORT_TYPE_PORT_SET);
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    if (entry == NULL || in == NULL)
        return misuse("insert into a set", KERN_INVALID_NAME);
    for (int i = 0; i < SETS_OF_PORT; i++) {
        if (entry->port->sets[i] != NULL)
            continue;
        entry->port->sets[i] = in->set;
        if (entry->port->count > 0)
            set_add(in->set, entry->port);
        return KERN_SUCCESS;
    }
    abort();
}

kern_return_t mach_port_extract_member(mach_port_t task, mach_port_name_t name,
                                       mach_port_name_t set)
{
    (void)task;
    struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
    struct name *in = name_find(set, MACH_PORT_TYPE_PORT_SET);
    if (entry == NULL || in == NULL)
        return misuse("extract from a set", KERN_INVALID_NAME);
    for (int i = 0; i < SETS_OF_PORT; i++) {
        if (entry->port->sets[i] != in->set)
            continue;
        set_remove(in->set, entry->port);
        entry->port->sets[i] = NULL;
        return KERN_SUCCESS;
    }
    return KERN_INVALID_ARGUMENT; // not in it
}

kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 mach_port_delta_t delta)
{
    (void)task;
    struct name *entry = name_find(name, MACH_PORT_TYPE(right));
    if (entry == NULL)
        return misuse("mod_refs of a right that is not there", KERN_INVALID_RIGHT);
    if (right == MACH_PORT_RIGHT_PORT_SET && delta == -1) {
        for (mach_port_name_t n = 1; n < tasks[running].names_end; n++) {
            struct port *port = tasks[running].names[n].port;
            for (int i = 0; port != NULL && i < SETS_OF_PORT; i++) {
                if (port->sets[i] == entry->set)
                    port->sets[i] = NULL;
            }
        }
        free(entry->set->ready);
        free(entry->set);
        name_free(&tasks[running], entry);
        return KERN_SUCCESS;
    }
    if (right == MACH_PORT_RIGHT_RECEIVE && delta == -1) {
        if (entry->port->guarded) {
            tasks[running].killed = true;
            return misuse("end of a guarded port", KERN_INVALID_ARGUMENT);
        }
        receive_drop(entry);
        return KERN_SUCCESS;
    }
    if ((right != MACH_PORT_RIGHT_SEND && right != MACH_PORT_RIGHT_DEAD_NAME) ||
        (int64_t)entry->refs + delta < 0)
        return misuse("mod_refs", KERN_INVALID_VALUE);
    if (delta > 0)
        entry->refs += (uint32_t)delta;
    while (delta++ < 0)
        send_drop(entry);
    return KERN_SUCCESS;
}

kern_return_t mach_port_get_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 mach_port_urefs_t *refs)
{
    (void)task;
    const struct name *entry = name_find(name, MACH_PORT_TYPE_ALL_RIGHTS);
    if (entry == NULL)
        return misuse("get_refs", KERN_INVALID_NAME);
    *refs = (entry->type & MACH_PORT_TYPE(right)) != 0 ? entry->refs : 0;
    return KERN_SUCCESS;
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_name_t name)
{
    (void)task;
    struct name *entry =
        name_find(name, MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_SEND_ONCE | MACH_PORT_TYPE_DEAD_NAME);
    if (entry == NULL)
        return misuse("deallocate of a name that is not there", KERN_INVALID_NAME);
    if (entry->type == MACH_PORT_TYPE_SEND_ONCE) {
        struct right right = {entry->port, MACH_MSG_TYPE_PORT_SEND_ONCE};
        entry->port->refs++;
        name_free(&tasks[running], entry);
        right_drop(right);
        return KERN_SUCCESS;
    }
    send_drop(entry);
    return KERN_SUCCESS;
}

kern_return_t mach_port_type(mach_port_t task, mach_port_name_t name, mach_port_type_t *type)
{
    (void)task;
    const struct name *entry = name_find(name, MACH_PORT_TYPE_ALL_RIGHTS);
    if (entry == NULL)
        return misuse("type of a name that is not there", KERN_INVALID_NAME);
    *type = entry->type;
    if (entry->request != NULL)
        *type |= entry->request_room ? MACH_PORT_TYPE_SPREQUEST : MACH_PORT_TYPE_DNREQUEST;
    return KERN_SUCCESS;
}

kern_return_t mach_port_kobject(mach_port_t task, mach_port_name_t name, natural_t *type,
                                uint64_t *address)
{
    (void)task;
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    const struct name *entry = name_find(name, MACH_PORT_TYPE_ALL_RIGHTS);
    if (entry == NULL)
        return KERN_INVALID_NAME;
    if ((entry->type & (MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_RECEIVE)) == 0)
        return KERN_INVALID_RIGHT;
    *type = entry->port->object;
    *address = 0;
    return KERN_SUCCESS;
}

kern_return_t mach_port_request_notification(mach_port_t task, mach_port_name_t name, int32_t id,
                                             mach_port_mscount_t sync, mach_port_t to,
                                             natural_t type, mach_port_t *previous)
{
    (void)task;
    struct right right;
    *previous = MACH_PORT_NULL;
    if (sync != 0 || type != MACH_MSG_TYPE_MAKE_SEND_ONCE)
        abort();
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    if (to == MACH_PORT_NULL && id == MACH_NOTIFY_SEND_POSSIBLE) { // only an end of the last one
        struct name *entry = name_find(name, MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_DEAD_NAME);
        if (entry == NULL)
            return misuse("the end of a request", KERN_INVALID_RIGHT);
        struct port *before = entry->request;
        entry->request = NULL;
        entry->armed = false;
        if (before != NULL)
            *previous = copy_out(running, (struct right){before, MACH_MSG_TYPE_PORT_SEND_ONCE});
        return KERN_SUCCESS;
    }
    if (!copy_in(to, type, &right) || right.port == NULL)
        return misuse("request for a port that is not ours", KERN_INVALID_CAPABILITY);
    if (id == MACH_NOTIFY_NO_SENDERS) {
        struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
        if (entry == NULL) {
            port_unref(right.port);
            return misuse("no-senders request", KERN_INVALID_RIGHT);
        }
        struct port *port = entry->port;
        struct port *before = port->no_senders;
        port->no_senders = NULL;
        if (before != NULL)
            *previous = copy_out(running, (struct right){before, MACH_MSG_TYPE_PORT_SEND_ONCE});
        if (port->senders == 0) {
            notify(right.port, MACH_NOTIFY_NO_SENDERS, port->made);
            port_unref(right.port);
        }
        else {
            port->no_senders = right.port;
        }
        return KERN_SUCCESS;
    }
    struct name *entry = name_find(name, MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_DEAD_NAME);
    if (id != MACH_NOTIFY_SEND_POSSIBLE || entry == NULL || entry->set != NULL) {
        port_unref(right.port);
        return misuse("send-possible request", KERN_INVALID_RIGHT);
    }
    if (entry->type == MACH_PORT_TYPE_DEAD_NAME) { // with sync 0 there is nothing to wait for
        port_unref(right.port);
        return KERN_INVALID_ARGUMENT;
    }
    struct port *before = entry->request;
    entry->request = right.port;
    entry->request_room = true;
    entry->armed = false;
    if (before != NULL)
        *previous = copy_out(running, (struct right){before, MACH_MSG_TYPE_PORT_SEND_ONCE});
    return KERN_SUCCESS;
}

// ---- messages ----

static bool descriptors_fit(const mach_msg_header_t *header, size_t size)
{
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0)
        return true;
    const uint8_t *bytes = (const uint8_t *)header;
    size_t at = sizeof *header + sizeof(mach_msg_body_t);
    if (size < at)
        return false;
    size_t count = ((const mach_msg_body_t *)(header + 1))->msgh_descriptor_count;
    for (size_t i = 0; i < count; i++) {
        if (size - at < sizeof(mach_msg_port_descriptor_t))
            return false;
        const bool memory =
            ((const mach_msg_port_descriptor_t *)(bytes + at))->type == MACH_MSG_OOL_DESCRIPTOR;
        at += memory ? sizeof(mach_msg_ool_descriptor_t) : sizeof(mach_msg_port_descriptor_t);
        if (at > size)
            return false;
    }
    return true;
}

static mach_msg_return_t send_message(mach_msg_header_t *header, mach_msg_option_t option,
                                      mach_msg_size_t size)
{
    struct right to;
    if ((option & MACH_SEND_TIMEOUT) == 0)
        abort(); // nobody here may wait for room
    if (fails())
        return MACH_SEND_NO_BUFFER;
    const mach_port_name_t name = header->msgh_remote_port;
    struct name *entry = name_find(name, MACH_PORT_TYPE_ALL_RIGHTS);
    if (size % 4 != 0 || size < sizeof *header)
        return misuse("a message of a wrong size", MACH_SEND_INVALID_DATA);
    if (entry == NULL || entry->type == MACH_PORT_TYPE_DEAD_NAME)
        return MACH_SEND_INVALID_DEST;
    if (entry->port->object != IPC_OTYPE_UNKNOWN) {
        // mach_msg says that it means a message queue.
        tasks[running].killed = true;
        return misuse("a message to a kernel object", MACH_SEND_INVALID_DEST);
    }
    if (!descriptors_fit(header, size))
        return MACH_SEND_MSG_TOO_SMALL;
    struct message *message = new_zero(sizeof *message + size);
    message->size = size;
    memcpy(message->bytes, header, size);
    message->token = tasks[running].token;
    mach_msg_header_t *kept = (mach_msg_header_t *)message->bytes;
    if (!copy_in(name, MACH_MSGH_BITS_REMOTE(header->msgh_bits), &to)) {
        free(message);
        return MACH_SEND_INVALID_DEST;
    }
    bool ok =
        copy_in(header->msgh_local_port, MACH_MSGH_BITS_LOCAL(header->msgh_bits), &message->reply);
    if (ok && (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        size_t count = ((const mach_msg_body_t *)(kept + 1))->msgh_descriptor_count;
        mach_msg_port_descriptor_t *at = (mach_msg_port_descriptor_t *)((uint8_t *)(kept + 1) + 4);
        message->rights = new_zero((count + 1) * sizeof *message->rights);
        for (size_t i = 0; ok && i < count; i++) {
            if (at->type == MACH_MSG_OOL_DESCRIPTOR) {
                message->right_count++;
                at = (mach_msg_port_descriptor_t *)((uint8_t *)at +
                                                    sizeof(mach_msg_ool_descriptor_t));
                continue;
            }
            ok = copy_in(at->name, at->disposition, &message->rights[i]);
            message->right_count += ok;
            at->disposition = message->rights[i].port != NULL ? message->rights[i].type & 0xff
                              : at->disposition == MACH_MSG_TYPE_MOVE_RECEIVE
                                  ? MACH_MSG_TYPE_PORT_RECEIVE
                                  : MACH_MSG_TYPE_PORT_SEND;
            if (at->name == MACH_PORT_DEAD || (at->name != 0 && message->rights[i].port == NULL))
                at->name = MACH_PORT_DEAD;
            else
                at->name = MACH_PORT_NULL;
            at++;
        }
    }
    if (!ok) {
        message_free(message);
        right_drop(to);
        return MACH_SEND_INVALID_RIGHT;
    }
    struct port *port = to.port;
    if (to.type == MACH_MSG_TYPE_PORT_SEND && port->count >= port->limit) {
        // All goes back, as if the sender had received it.
        entry = name_find(name, MACH_PORT_TYPE_SEND);
        if ((option & MACH_SEND_NOTIFY) != 0 && entry != NULL && entry->request != NULL)
            entry->armed = true;
        memcpy(header, message->bytes, size);
        header->msgh_bits = (kept->msgh_bits & MACH_MSGH_BITS_COMPLEX) |
                            MACH_MSGH_BITS(to.type, message->reply.type);
        header->msgh_remote_port = copy_out(running, to);
        header->msgh_local_port = copy_out(running, message->reply);
        mach_msg_port_descriptor_t *at =
            (mach_msg_port_descriptor_t *)((uint8_t *)(header + 1) + 4);
        for (size_t i = 0; i < message->right_count; i++, at++) {
            if (message->rights[i].port != NULL)
                at->name = copy_out(running, message->rights[i]);
        }
        free(message->rights);
        free(message);
        return MACH_SEND_TIMED_OUT;
    }
    message->to = to;
    port_put(port, message);
    return MACH_MSG_SUCCESS;
}

static void timers_look(void)
{
    struct port *port = timers;
    while (port != NULL) {
        struct port *next = port->next_timer;
        if (port->timer <= ticks) {
            timer_stop(port);
            if (port->count == 0) // it has one message
                notify(port, 0, 0);
        }
        port = next;
    }
}

static struct port *port_next(mach_port_name_t name)
{
    const struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE | MACH_PORT_TYPE_PORT_SET);
    if (entry == NULL)
        return NULL;
    if (entry->set == NULL)
        return entry->port;
    return entry->set->count == 0 ? NULL : entry->set->ready[0];
}

static void port_took(struct port *port)
{
    port->count--;
    for (int i = 0; i < SETS_OF_PORT; i++) {
        if (port->sets[i] == NULL)
            continue;
        set_remove(port->sets[i], port); // it goes behind the others
        if (port->count > 0)
            set_add(port->sets[i], port);
    }
    if (port->count >= port->limit)
        return;
    for (int i = 0; i < task_count; i++) {
        for (mach_port_name_t n = 1; n < tasks[i].names_end; n++) {
            struct name *entry = &tasks[i].names[n];
            if (entry->port == port && entry->armed)
                request_fire(entry, MACH_NOTIFY_SEND_POSSIBLE, n);
        }
    }
}

static mach_msg_return_t receive_message(mach_msg_header_t *header, mach_msg_option_t option,
                                         mach_msg_size_t room, mach_port_name_t name)
{
    timers_look();
    struct port *port = port_next(name);
    if (name_find(name, MACH_PORT_TYPE_RECEIVE | MACH_PORT_TYPE_PORT_SET) == NULL)
        return misuse("a receive on a name that is not there", MACH_RCV_INVALID_NAME);
    while (port == NULL || port->first == NULL) {
        if ((option & MACH_RCV_TIMEOUT) != 0)
            return MACH_RCV_TIMED_OUT;
        uint64_t next = UINT64_MAX;
        for (const struct port *at = timers; at != NULL; at = at->next_timer)
            next = at->timer < next ? at->timer : next;
        if (next == UINT64_MAX)
            abort(); // it would wait for ever
        ticks = next > ticks ? next : ticks;
        timers_look();
        port = port_next(name);
    }
    struct message *message = port->first;
    const mach_port_name_t local = port->name;
    const size_t place = round_msg(message->size);
    if (place + sizeof(mach_msg_audit_trailer_t) > room) {
        if ((option & MACH_RCV_LARGE) != 0) {
            header->msgh_size = message->size;
            header->msgh_local_port = port->name;
            return MACH_RCV_TOO_LARGE;
        }
        port->first = message->next;
        port->last = port->first == NULL ? NULL : port->last;
        port_took(port);
        message_free(message);
        return MACH_RCV_TOO_LARGE;
    }
    port->first = message->next;
    port->last = port->first == NULL ? NULL : port->last;
    port_took(port);
    to_drop(message);
    memset(header, 0xA5, room); // nothing of before
    memcpy(header, message->bytes, message->size);
    header->msgh_size = message->size;
    header->msgh_local_port = local;
    header->msgh_remote_port = copy_out(running, message->reply);
    header->msgh_voucher_port = MACH_PORT_NULL;
    header->msgh_bits = (header->msgh_bits & MACH_MSGH_BITS_COMPLEX) |
                        MACH_MSGH_BITS(message->reply.type, MACH_MSG_TYPE_PORT_SEND);
    mach_msg_return_t result = MACH_MSG_SUCCESS;
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        mach_msg_port_descriptor_t *at =
            (mach_msg_port_descriptor_t *)((uint8_t *)(header + 1) + 4);
        for (size_t i = 0; i < message->right_count; i++) {
            if (at->type == MACH_MSG_OOL_DESCRIPTOR) {
                mach_msg_ool_descriptor_t *memory = (mach_msg_ool_descriptor_t *)at;
                struct task *t = &tasks[running];
                memory->address = mmap(NULL, mach_vm_round_page(memory->size + 1), PROT_READ,
                                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                t->mappings =
                    need(__real_realloc(t->mappings, (t->mapping_count + 1) * sizeof *t->mappings));
                t->mappings[t->mapping_count++] = (struct mapping){
                    (uintptr_t)memory->address, mach_vm_round_page(memory->size + 1), NULL, 1};
                at = (mach_msg_port_descriptor_t *)(memory + 1);
                continue;
            }
            if (message->rights[i].port != NULL && fails()) {
                right_drop(message->rights[i]);
                at->name = MACH_PORT_NULL;
                result = MACH_RCV_BODY_ERROR | 0x2000; // MACH_MSG_IPC_SPACE
            }
            else if (message->rights[i].port != NULL) {
                at->name = copy_out(running, message->rights[i]);
            }
            at++;
        }
    }
    mach_msg_audit_trailer_t *trailer = (mach_msg_audit_trailer_t *)((uint8_t *)header + place);
    *trailer = (mach_msg_audit_trailer_t){.msgh_trailer_size = sizeof *trailer,
                                          .msgh_audit = message->token};
    free(message->rights);
    free(message);
    return result;
}

mach_msg_return_t mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_size,
                           mach_port_name_t receive_name, mach_msg_timeout_t timeout,
                           mach_port_name_t other)
{
    if (timeout != 0 || other != MACH_PORT_NULL)
        abort();
    kernel_calls++;
    if ((option & MACH_SEND_MSG) != 0)
        return send_message(message, option, send_size);
    return receive_message(message, option, receive_size, receive_name);
}

static void right_destroy(mach_port_t name, uint32_t type)
{
    if (!MACH_PORT_VALID(name))
        return;
    if (type == MACH_MSG_TYPE_PORT_RECEIVE)
        mach_port_mod_refs(mach_task_self(), name, MACH_PORT_RIGHT_RECEIVE, -1);
    else if (type == MACH_MSG_TYPE_PORT_SEND || type == MACH_MSG_TYPE_PORT_SEND_ONCE)
        mach_port_deallocate(mach_task_self(), name);
}

void mach_msg_destroy(mach_msg_header_t *message)
{
    right_destroy(message->msgh_remote_port, MACH_MSGH_BITS_REMOTE(message->msgh_bits));
    if ((message->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0)
        return;
    size_t count = ((const mach_msg_body_t *)(message + 1))->msgh_descriptor_count;
    mach_msg_port_descriptor_t *at = (mach_msg_port_descriptor_t *)((uint8_t *)(message + 1) + 4);
    for (size_t i = 0; i < count; i++) {
        if (at->type == MACH_MSG_OOL_DESCRIPTOR) {
            unmap(running, (uintptr_t)((mach_msg_ool_descriptor_t *)at)->address);
            at = (mach_msg_port_descriptor_t *)((mach_msg_ool_descriptor_t *)at + 1);
            continue;
        }
        right_destroy(at->name, at->disposition);
        at++;
    }
}

// ---- memory ----

static mach_port_t entry_new(struct memory *memory, vm_prot_t protection)
{
    struct port *port = port_new(IPC_OTYPE_NAMED_ENTRY);
    port->refs = 1;
    port->senders = 1;
    port->memory = memory;
    port->protection = protection;
    memory->refs++;
    return copy_out(running, (struct right){port, MACH_MSG_TYPE_PORT_SEND});
}

static struct memory *memory_make(size_t size)
{
    struct memory *memory = new_zero(sizeof *memory);
    memory->size = size;
    memory->file = memfd_create("memory", MFD_CLOEXEC);
    if (memory->file < 0 || ftruncate(memory->file, (off_t)size) != 0)
        abort();
    return memory;
}

kern_return_t mach_make_memory_entry_64(mach_port_t task, memory_object_size_t *size,
                                        memory_object_offset_t offset, vm_prot_t permission,
                                        mach_port_t *entry, mach_port_t parent)
{
    (void)task;
    if (offset != 0)
        abort();
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    if (permission == (MAP_MEM_ONLY | MAP_MEM_NOOP)) { // only a question
        const struct name *asked = name_find(parent, MACH_PORT_TYPE_SEND);
        if (asked == NULL || asked->port->memory == NULL)
            return misuse("a question about what is no memory", KERN_INVALID_ARGUMENT);
        *entry = MACH_PORT_NULL;
        return asked->port->memory->pieces ? KERN_INVALID_ARGUMENT : KERN_SUCCESS;
    }
    if ((permission & MAP_MEM_NAMED_CREATE) != 0) {
        *size = mach_vm_round_page(*size);
        *entry = entry_new(memory_make(*size), permission & 3);
        return KERN_SUCCESS;
    }
    const struct name *from = name_find(parent, MACH_PORT_TYPE_SEND);
    if (from == NULL || from->port->memory == NULL || *size > from->port->memory->size)
        return misuse("an entry of what is no memory", KERN_INVALID_ARGUMENT);
    *entry = entry_new(from->port->memory, permission & from->port->protection);
    return KERN_SUCCESS;
}

kern_return_t mach_vm_map(mach_port_t task, mach_vm_address_t *address, mach_vm_size_t size,
                          uint64_t mask, int flags, mach_port_t object, uint64_t offset,
                          boolean_t copy, vm_prot_t protection, vm_prot_t most,
                          vm_inherit_t inheritance)
{
    (void)task;
    (void)inheritance;
    if (mask != 0 || flags != VM_FLAGS_ANYWHERE || offset != 0 || copy || protection != most)
        abort();
    if (fails())
        return KERN_NO_SPACE;
    const struct name *entry = name_find(object, MACH_PORT_TYPE_SEND);
    if (entry == NULL || entry->port->memory == NULL)
        return misuse("a mapping of what is no memory", KERN_INVALID_ARGUMENT);
    struct memory *memory = entry->port->memory;
    if (memory->pieces)
        misuse("a mapping that takes as long as its maker likes", KERN_INVALID_ARGUMENT);
    if (size == 0 || size > memory->size)
        return KERN_INVALID_ARGUMENT;
    if ((protection & ~entry->port->protection) != 0)
        return KERN_INVALID_RIGHT;
    size = mach_vm_round_page(size);
    void *at = mmap(NULL, size, PROT_READ | ((protection & VM_PROT_WRITE) != 0 ? PROT_WRITE : 0),
                    MAP_SHARED, memory->file, 0);
    if (at == MAP_FAILED)
        abort();
    struct task *t = &tasks[running];
    t->mappings = need(__real_realloc(t->mappings, (t->mapping_count + 1) * sizeof *t->mappings));
    memory->refs++;
    t->mappings[t->mapping_count++] = (struct mapping){(uintptr_t)at, size, memory, protection};
    *address = (uintptr_t)at;
    return KERN_SUCCESS;
}

static void unmap(int task, mach_vm_address_t address)
{
    struct task *t = &tasks[task];
    for (size_t i = 0; i < t->mapping_count; i++) {
        struct mapping mapping = t->mappings[i];
        if (mapping.address != address)
            continue;
        munmap((void *)(uintptr_t)address, mapping.size);
        if (mapping.memory != NULL && --mapping.memory->refs == 0) {
            close(mapping.memory->file);
            free(mapping.memory);
        }
        t->mappings[i] = t->mappings[--t->mapping_count];
        return;
    }
    misuse("an unmapping of what is not mapped", 0);
}

kern_return_t mach_vm_deallocate(mach_port_t task, mach_vm_address_t address, mach_vm_size_t size)
{
    (void)task;
    (void)size;
    unmap(running, address);
    return KERN_SUCCESS;
}

static const struct mapping *mapping_at(mach_vm_address_t address)
{
    const struct task *t = &tasks[running];
    for (size_t i = 0; i < t->mapping_count; i++) {
        if (address >= t->mappings[i].address &&
            address < t->mappings[i].address + t->mappings[i].size)
            return &t->mappings[i];
    }
    return NULL;
}

kern_return_t mach_vm_region_recurse(mach_port_t task, mach_vm_address_t *address,
                                     mach_vm_size_t *size, natural_t *depth,
                                     vm_region_recurse_info_t info, mach_msg_type_number_t *count)
{
    (void)task;
    (void)depth;
    (void)count;
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    const struct mapping *mapping = mapping_at(*address);
    if (mapping == NULL)
        return KERN_INVALID_ADDRESS;
    *address = mapping->address;
    *size = mapping->size;
    *(vm_region_submap_short_info_data_64_t *)info = (vm_region_submap_short_info_data_64_t){
        .protection = mapping->protection, .external_pager = mapping->memory->external};
    return KERN_SUCCESS;
}

kern_return_t mach_vm_purgable_control(mach_port_t task, mach_vm_address_t address, int control,
                                       int *state)
{
    (void)task;
    if (control != VM_PURGABLE_GET_STATE)
        abort();
    const struct mapping *mapping = mapping_at(address);
    if (mapping == NULL || !mapping->memory->purgeable)
        return KERN_INVALID_ARGUMENT;
    *state = 0;
    return KERN_SUCCESS;
}

int sysctlbyname(const char *name, void *old, size_t *old_size, void *new, size_t new_size)
{
    (void)new;
    (void)new_size;
    if (strcmp(name, "hw.memsize") != 0 || *old_size != 8)
        abort();
    *(uint64_t *)old = UINT64_C(1) << 30;
    return 0;
}

// ---- time ----

int mach_timebase_info(mach_timebase_info_data_t *info)
{
    *info = (mach_timebase_info_data_t){NUMER, DENOM};
    return 0;
}

uint64_t mach_absolute_time(void)
{
    return ticks;
}

uint64_t time_now(void)
{
    return ticks * NUMER / DENOM;
}

void time_pass(uint64_t ns)
{
    ticks += (ns * DENOM + NUMER - 1) / NUMER;
    timers_look();
}

mach_port_name_t mk_timer_create(void)
{
    if (fails())
        return MACH_PORT_NULL;
    struct port *port = port_new(IPC_OTYPE_TIMER);
    port->refs = 1;
    return copy_out(running, (struct right){port, MACH_MSG_TYPE_PORT_RECEIVE});
}

kern_return_t mk_timer_destroy(mach_port_name_t name)
{
    struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
    if (entry == NULL || entry->port->object != IPC_OTYPE_TIMER)
        return misuse("end of what is no timer", KERN_INVALID_ARGUMENT);
    receive_drop(entry);
    return KERN_SUCCESS;
}

kern_return_t mk_timer_arm_leeway(mach_port_name_t name, uint64_t flags, uint64_t time,
                                  uint64_t leeway)
{
    (void)flags;
    (void)leeway;
    struct name *entry = name_find(name, MACH_PORT_TYPE_RECEIVE);
    if (entry == NULL || entry->port->object != IPC_OTYPE_TIMER)
        return misuse("a time for what is no timer", KERN_INVALID_ARGUMENT);
    struct port *port = entry->port;
    timer_stop(port);
    port->timer = time == 0 ? 1 : time;
    port->next_timer = timers;
    if (timers != NULL)
        timers->previous_timer = port;
    timers = port;
    return KERN_SUCCESS;
}

// ---- tasks ----

int task_new(uint32_t pid, uint32_t version, uint32_t user)
{
    if (task_count == TASKS)
        abort();
    struct task *t = &tasks[task_count];
    *t = (struct task){.there = true, .names_end = 1};
    t->token = (audit_token_t){{0, user, user, user, user, pid, 1, version}};
    t->names = need(mmap(NULL, NAMES * sizeof *t->names, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    return task_count++;
}

void task_run(int task)
{
    running = task;
}

// ---- IOSurface.kext ----

static void iosurface_let_go(struct iosurface *surface)
{
    if (surface->right || surface->references > 0)
        return;
    struct iosurface **at = &iosurfaces;
    while (*at != surface)
        at = &(*at)->next;
    *at = surface->next;
    if (--surface->memory->refs == 0) {
        close(surface->memory->file);
        free(surface->memory);
    }
    free(surface);
}

mach_port_t iosurface_new(struct IOSurfaceInfo *info, uint32_t pixel, bool purgeable)
{
    struct iosurface *surface = new_zero(sizeof *surface);
    info->identifier = ++iosurface_last;
    info->allocSize = mach_vm_round_page(info->allocSize);
    surface->info = *info;
    surface->purgeable = purgeable;
    surface->memory = memory_make(info->allocSize);
    surface->memory->refs = 1;
    uint32_t *pixels =
        mmap(NULL, info->allocSize, PROT_WRITE, MAP_SHARED, surface->memory->file, 0);
    if (pixels == MAP_FAILED)
        abort();
    for (size_t i = 0; i < info->allocSize / sizeof *pixels; i++)
        pixels[i] = pixel;
    munmap(pixels, info->allocSize);
    surface->right = true;
    surface->next = iosurfaces;
    iosurfaces = surface;
    struct port *port = port_new(IPC_OTYPE_IOKIT_IDENT);
    port->refs = 1;
    port->senders = 1;
    port->iosurface = surface;
    return copy_out(running, (struct right){port, MACH_MSG_TYPE_PORT_SEND});
}

size_t iosurface_count(void)
{
    size_t count = 0;
    for (const struct iosurface *s = iosurfaces; s != NULL; s = s->next)
        count++;
    return count;
}

static struct iosurface *iosurface_had(uint32_t number)
{
    struct iosurface *s = iosurfaces;
    while (s != NULL && (s->info.identifier != number || s->references == 0 || s->task != running))
        s = s->next;
    if (s == NULL)
        misuse("a call for a surface that this task has not", 0);
    return s;
}

kern_return_t connection_look_up(uint32_t method, uint32_t name, struct IOSurfaceInfo *info)
{
    if (method != kIOSurfaceMethodLookupPort)
        abort();
    if (fails())
        return KERN_RESOURCE_SHORTAGE;
    const struct name *entry = name_find(name, MACH_PORT_TYPE_SEND);
    if (entry == NULL || entry->port->iosurface == NULL)
        return KERN_FAILURE; // also another driver's right
    struct iosurface *surface = entry->port->iosurface;
    if (surface->references > 0 && surface->task != running)
        abort();
    surface->task = running;
    surface->references++;
    *info = surface->info;
    return KERN_SUCCESS;
}

kern_return_t connection_trap(uint32_t trap, uint32_t number, uint32_t in)
{
    struct iosurface *surface = iosurface_had(number);
    if (surface == NULL || in != 0)
        return KERN_FAILURE;
    if (trap == kIOSurfaceTrapUse) {
        if (fails() || surface->purgeable)
            return KERN_FAILURE;
        surface->uses++;
        return KERN_SUCCESS;
    }
    if (trap != kIOSurfaceTrapUnuse || surface->uses == 0)
        return misuse("an end of a use that is none", KERN_FAILURE);
    if (--surface->uses == 0 && surface->mapped != 0)
        misuse("a mapping of a surface that nobody uses", 0);
    return KERN_SUCCESS;
}

kern_return_t connection_call(uint32_t method, uint32_t number, uint32_t in, uint32_t *out)
{
    struct iosurface *surface = iosurface_had(number);
    if (method != kIOSurfaceMethodRelease || in != 0 || out != NULL)
        abort();
    if (surface == NULL)
        return KERN_FAILURE;
    if (--surface->references == 0 && (surface->uses != 0 || surface->mapped != 0))
        misuse("a surface let go of that is used", 0);
    iosurface_let_go(surface);
    return KERN_SUCCESS;
}

void *connection_map(uint32_t number, uint32_t kind)
{
    struct iosurface *surface = iosurface_had(number);
    if (kind != kIOSurfaceMemoryPixelsReadOnly)
        abort();
    if (surface == NULL || fails())
        return NULL;
    if (surface->mapped != 0) // the real one gives the same address again, for one end
        misuse("a second mapping of a surface", 0);
    void *at = mmap(NULL, surface->info.allocSize, PROT_READ, MAP_SHARED, surface->memory->file, 0);
    if (at == MAP_FAILED)
        abort();
    surface->mapped = (uintptr_t)at;
    return at;
}

void connection_unmap(uint32_t number, uint32_t kind, void *address)
{
    struct iosurface *surface = iosurface_had(number);
    if (surface == NULL || kind != kIOSurfaceMemoryPixelsReadOnly ||
        surface->mapped != (uintptr_t)address) {
        misuse("an unmapping of what is not mapped", 0);
        return;
    }
    munmap(address, surface->info.allocSize);
    surface->mapped = 0;
}

static void iosurfaces_task_ended(int task)
{
    struct iosurface *next;
    for (struct iosurface *s = iosurfaces; s != NULL; s = next) {
        next = s->next;
        if (s->references == 0 || s->task != task)
            continue;
        if (s->mapped != 0)
            munmap((void *)(uintptr_t)s->mapped, s->info.allocSize);
        s->mapped = 0;
        s->uses = 0;
        s->references = 0;
        iosurface_let_go(s);
    }
}

void task_end(int task)
{
    struct task *t = &tasks[task];
    const int before = running;
    if (!t->there)
        return;
    running = task;
    for (mach_port_name_t n = 1; n < t->names_end; n++) {
        struct name *entry = &t->names[n];
        if (entry->set != NULL)
            mach_port_mod_refs(mach_task_self(), n, MACH_PORT_RIGHT_PORT_SET, -1);
        if ((entry->type & MACH_PORT_TYPE_RECEIVE) != 0)
            receive_drop(entry);
        if ((entry->type & (MACH_PORT_TYPE_SEND | MACH_PORT_TYPE_DEAD_NAME)) != 0) {
            entry->refs = 1;
            send_drop(entry);
        }
        if (entry->type == MACH_PORT_TYPE_SEND_ONCE)
            mach_port_deallocate(mach_task_self(), n);
    }
    iosurfaces_task_ended(task);
    while (t->mapping_count > 0)
        unmap(task, t->mappings[0].address);
    free(t->mappings);
    t->mappings = NULL;
    munmap(t->names, NAMES * sizeof *t->names);
    t->names = NULL;
    t->names_end = 0;
    t->there = false;
    running = before;
}

bool task_was_killed(int task)
{
    return tasks[task].killed;
}

size_t task_names(int task)
{
    return tasks[task].names_used;
}

size_t task_mappings(int task)
{
    return tasks[task].mapping_count;
}

mach_port_t right_give(int from, mach_port_t name, int to)
{
    const int before = running;
    struct right right;
    running = from;
    const bool receives = name_find(name, MACH_PORT_TYPE_RECEIVE) != NULL;
    if (!copy_in(name, receives ? MACH_MSG_TYPE_MAKE_SEND : MACH_MSG_TYPE_COPY_SEND, &right) ||
        right.port == NULL)
        abort();
    running = before;
    return copy_out(to, right);
}

size_t port_messages(int task, mach_port_t name)
{
    return tasks[task].names[name].port->count;
}

mach_port_t object_new(uint32_t type)
{
    struct port *port = port_new(type);
    port->refs = 1;
    port->senders = 1;
    return copy_out(running, (struct right){port, MACH_MSG_TYPE_PORT_SEND});
}

mach_port_t memory_new(size_t size, bool file, bool purgeable)
{
    struct memory *memory = memory_make(mach_vm_round_page(size));
    memory->external = file;
    memory->purgeable = purgeable;
    return entry_new(memory, VM_PROT_READ);
}

mach_port_t memory_new_in_pieces(size_t size)
{
    struct memory *memory = memory_make(mach_vm_round_page(size));
    memory->pieces = true;
    return entry_new(memory, VM_PROT_READ);
}

void kernel_start(void)
{
    task_count = 0;
    timers = NULL;
    iosurfaces = NULL;
    iosurface_last = 0;
    ticks = 1000000;
    kernel_countdown = -1;
    kernel_failed = false;
    kernel_misuses = 0;
    task_new(1, 1, 0);
    task_run(0);
}

void kernel_stop(void)
{
    kernel_countdown = -1;
    CHECK(kernel_misuses == 0);
    for (int i = 0; i < task_count; i++) {
        CHECK(!tasks[i].killed);
        task_end(i);
    }
    CHECK(timers == NULL);
    CHECK(iosurfaces == NULL);
}
