/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "store.h"

#include "manage.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define SYSTEM_FILE "disabled.plist"
/* What state_file.c puts behind the name of the copy that a write keeps. */
#define PREVIOUS_MARK ".previous"

static struct saved_set *create_set(struct runtime *rt, bool system, uid_t uid)
{
    struct saved_set *set = rt->mem.alloc(rt->mem.ctx, sizeof(*set));

    if (set == NULL) {
        return NULL;
    }
    memset(set, 0, sizeof(*set));
    set->uid = uid;
    set->overrides = overrides_create(&rt->mem, system, uid);
    if (set->overrides == NULL) {
        rt->mem.free(rt->mem.ctx, set);
        return NULL;
    }
    return set;
}

static void free_set(struct runtime *rt, struct saved_set *set)
{
    overrides_destroy(set->overrides);
    rt->mem.free(rt->mem.ctx, set);
}

/* A set that no domain uses goes once nothing is left to do for it. */
static void drop_unused(struct runtime *rt, struct saved_set *set)
{
    if (set == rt->store.system || set->domains != 0 || set->queued || set == rt->store.running) {
        return;
    }
    map_remove(&rt->store.users, &set->by_uid);
    free_set(rt, set);
}

static void enqueue(struct runtime *rt, struct saved_set *set)
{
    if (!set->queued) {
        set->queued = true;
        set->next = NULL;
        *rt->store.queue_end = set;
        rt->store.queue_end = &set->next;
    }
}

/*
 * What a read gave: the file, or its previous copy when that was asked for. True when the
 * file is there and no set, so that its previous copy is to be read before anything counts.
 * The answer to that is the last word, whatever it is.
 */
static bool read_taken(struct runtime *rt, struct saved_set *set, const unsigned char *bytes,
                       size_t length, int error)
{
    if (overrides_want_previous(set->overrides)) {
        overrides_previous_loaded(set->overrides, &rt->log, bytes, length, error);
        return false;
    }
    overrides_loaded(set->overrides, &rt->log, bytes, length, error);
    return overrides_want_previous(set->overrides);
}

static void set_ready(struct runtime *rt, struct saved_set *set)
{
    set->loaded = true;
    if (set != rt->store.system) {
        manage_saved_set_loaded(rt, set);
    }
    if (overrides_wait(set->overrides)) {
        enqueue(rt, set);
    }
}

static void set_loaded(struct runtime *rt, struct saved_set *set, const unsigned char *bytes,
                       size_t length, int error)
{
    if (read_taken(rt, set, bytes, length, error)) {
        enqueue(rt, set);
    }
    else {
        set_ready(rt, set);
    }
}

static struct saved_set *dequeue(struct runtime *rt)
{
    struct saved_set *set = rt->store.queue;

    rt->store.queue = set->next;
    if (rt->store.queue == NULL) {
        rt->store.queue_end = &rt->store.queue;
    }
    set->next = NULL;
    set->queued = false;
    return set;
}

static int start_program(struct runtime *rt, struct state_request *request)
{
    const struct platform *p = rt->platform;

    if (p->state_start == NULL) {
        return ENOTSUP;
    }
    return rt->store.stuck ? ETIMEDOUT : p->state_start(p->ctx, request);
}

/* Starts what the set needs. False when nothing runs for it now. */
static bool start_next(struct runtime *rt, struct saved_set *set)
{
    struct state_request request;
    unsigned char *bytes = NULL;
    char name[64];
    int error;

    if (!overrides_were_read(set->overrides) &&
        (set->loaded ? !overrides_wait(set->overrides) : set->domains == 0)) {
        return false;
    }
    memset(&request, 0, sizeof(request));
    overrides_file_name(set->overrides, name);
    request.name = name;
    request.previous = overrides_want_previous(set->overrides);
    if (overrides_were_read(set->overrides)) {
        if (overrides_next_write(set->overrides, &bytes, &request.length, &request.set_aside) !=
            1) {
            return false;
        }
        request.write = true;
        request.bytes = bytes;
    }
    error = start_program(rt, &request);
    if (bytes != NULL) {
        rt->mem.free(rt->mem.ctx, bytes);
    }
    if (error == 0) {
        rt->store.running = set;
        rt->store.timer.event = TIMER_STORE;
        timer_arm(&rt->timers, &rt->store.timer,
                  rt->platform->clock_monotonic_ms(rt->platform->ctx) + STORE_TIMEOUT_MS);
        return true;
    }
    log_message_for(&rt->log, set->uid, LOG_ERROR, "%s%s: cannot be %s: %d", name,
                    request.previous ? ".previous" : "", request.write ? "written" : "read", error);
    if (request.write) {
        overrides_written(set->overrides, error);
    }
    else {
        /* These would say something about the file, but it is the program that did not start. */
        if (error == ENOENT || error == EPERM || error == EFBIG) {
            error = EIO;
        }
        set_loaded(rt, set, NULL, 0, error);
    }
    return false;
}

static void start_queued(struct runtime *rt)
{
    while (rt->store.running == NULL && rt->store.queue != NULL) {
        struct saved_set *set = dequeue(rt);

        if (!start_next(rt, set)) {
            drop_unused(rt, set);
        }
    }
}

static void finish_running(struct runtime *rt, const struct state_result *result)
{
    struct saved_set *set = rt->store.running;

    timer_disarm(&rt->timers, &rt->store.timer);
    rt->store.running = NULL;
    if (!overrides_were_read(set->overrides)) {
        set_loaded(rt, set, result->bytes, result->length, result->error);
    }
    else {
        if (result->error != 0) {
            char name[64];

            overrides_file_name(set->overrides, name);
            log_message_for(&rt->log, set->uid, LOG_ERROR, "%s: cannot be written: %d", name,
                            result->error);
        }
        overrides_written(set->overrides, result->error);
    }
    drop_unused(rt, set);
}

int store_init(struct runtime *rt)
{
    rt->store.queue_end = &rt->store.queue;
    rt->store.system = create_set(rt, true, 0);
    return rt->store.system != NULL ? 0 : ENOMEM;
}

void store_free(struct runtime *rt)
{
    struct map_node *node;

    timer_disarm(&rt->timers, &rt->store.timer);
    rt->store.running = NULL;
    rt->store.queue = NULL;
    rt->store.queue_end = &rt->store.queue;
    while ((node = map_any(&rt->store.users)) != NULL) {
        map_remove(&rt->store.users, node);
        free_set(rt, MAP_ENTRY(node, struct saved_set, by_uid));
    }
    map_free(&rt->store.users, &rt->mem);
    if (rt->store.system != NULL) {
        free_set(rt, rt->store.system);
        rt->store.system = NULL;
    }
}

void store_load_system(struct runtime *rt)
{
    const struct platform *p = rt->platform;
    unsigned char *bytes = NULL;
    size_t length = 0;
    int error = p->state_read(p->ctx, SYSTEM_FILE, OVERRIDES_BYTES_MAX, &bytes, &length);
    bool previous = read_taken(rt, rt->store.system, bytes, length, error);

    if (error == 0) {
        rt->mem.free(rt->mem.ctx, bytes);
    }
    if (previous) {
        /* Here and not through the queue: no job starts before the labels of the copy count. */
        bytes = NULL;
        length = 0;
        error =
            p->state_read(p->ctx, SYSTEM_FILE PREVIOUS_MARK, OVERRIDES_BYTES_MAX, &bytes, &length);
        (void)read_taken(rt, rt->store.system, bytes, length, error);
        if (error == 0) {
            rt->mem.free(rt->mem.ctx, bytes);
        }
    }
    set_ready(rt, rt->store.system);
}

struct saved_set *store_acquire(struct runtime *rt, uid_t uid)
{
    struct saved_set *set = MAP_ENTRY(map_first(&rt->store.users, uid), struct saved_set, by_uid);

    if (set == NULL) {
        set = create_set(rt, false, uid);
        if (set == NULL) {
            return NULL;
        }
        map_insert(&rt->store.users, &rt->mem, &set->by_uid, uid);
        enqueue(rt, set);
    }
    set->domains++;
    return set;
}

void store_release(struct runtime *rt, struct saved_set *set)
{
    set->domains--;
    drop_unused(rt, set);
}

void store_changed(struct runtime *rt, struct saved_set *set)
{
    enqueue(rt, set);
}

void store_turn(struct runtime *rt)
{
    const struct platform *p = rt->platform;
    struct state_result result = {0, NULL, 0};

    if (p->next_state_result != NULL && p->next_state_result(p->ctx, &result) > 0) {
        rt->store.stuck = false;
        if (rt->store.running != NULL) {
            finish_running(rt, &result);
        }
        if (result.bytes != NULL) {
            rt->mem.free(rt->mem.ctx, result.bytes);
        }
    }
    start_queued(rt);
}

/*
 * A process that waits for a broken disk can outlive its SIGKILL. Until it is reaped it
 * could still change its file, so nothing else is started and all who ask hear that at once.
 */
void store_timeout(struct runtime *rt)
{
    static const struct state_result late = {ETIMEDOUT, NULL, 0};

    if (rt->store.running != NULL) {
        rt->platform->state_cancel(rt->platform->ctx);
        rt->store.stuck = true;
        finish_running(rt, &late);
    }
}

bool store_busy(const struct runtime *rt)
{
    return rt->store.running != NULL || rt->store.queue != NULL;
}
