// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "globals.h"

enum { BUCKETS = 64 };

struct record {
    struct record *next;
    int key;
    void *value;
    pthread_mutex_t guard;
    pthread_cond_t released;
    pthread_t holder;
    unsigned holds;
};

struct slot {
    int key;
    void *value;
};

struct table {
    size_t count;
    struct slot slots[];
};

struct globals {
    _Atomic(struct record *) buckets[BUCKETS];
    pthread_key_t table_key;
};

static void globals_init(void *block)
{
    struct globals *g = block;

    if (pthread_key_create(&g->table_key, free) != 0)
        abort();
}

static struct globals *globals(void)
{
    return keymgr_globals(sizeof(struct globals), globals_init);
}

static struct record *find(struct record *r, int key)
{
    while (r != NULL && r->key != key)
        r = r->next;
    return r;
}

static struct record *record_for(int key, int add)
{
    _Atomic(struct record *) *head = &globals()->buckets[(unsigned)key % BUCKETS];
    struct record *first = atomic_load(head);
    struct record *r = find(first, key);
    struct record *fresh;

    if (r != NULL || !add)
        return r;
    fresh = calloc(1, sizeof(*fresh));
    if (fresh == NULL || pthread_mutex_init(&fresh->guard, NULL) != 0 ||
        pthread_cond_init(&fresh->released, NULL) != 0)
        abort();
    fresh->key = key;
    for (;;) {
        fresh->next = first;
        if (atomic_compare_exchange_weak(head, &first, fresh))
            return fresh;
        r = find(first, key);
        if (r != NULL) {
            pthread_cond_destroy(&fresh->released);
            pthread_mutex_destroy(&fresh->guard);
            free(fresh);
            return r;
        }
    }
}

static void hold(struct record *r)
{
    pthread_t self = pthread_self();

    pthread_mutex_lock(&r->guard);
    if (r->holds == 0 || !pthread_equal(r->holder, self)) {
        while (r->holds != 0)
            pthread_cond_wait(&r->released, &r->guard);
        r->holder = self;
    }
    r->holds++;
    pthread_mutex_unlock(&r->guard);
}

static void release(struct record *r)
{
    pthread_mutex_lock(&r->guard);
    if (r->holds != 0 && pthread_equal(r->holder, pthread_self()) && --r->holds == 0)
        pthread_cond_signal(&r->released);
    pthread_mutex_unlock(&r->guard);
}

void *_keymgr_get_and_lock_processwide_ptr(int key)
{
    struct record *r = record_for(key, 1);

    hold(r);
    return r->value;
}

void _keymgr_set_and_unlock_processwide_ptr(int key, void *value)
{
    struct record *r = record_for(key, 1);

    hold(r);
    r->value = value;
    release(r);
    release(r);
}

void _keymgr_unlock_processwide_ptr(int key)
{
    struct record *r = record_for(key, 0);

    if (r != NULL)
        release(r);
}

void *_keymgr_get_per_thread_data(int key)
{
    struct table *t = pthread_getspecific(globals()->table_key);

    for (size_t i = 0; t != NULL && i < t->count; i++)
        if (t->slots[i].key == key)
            return t->slots[i].value;
    return NULL;
}

void _keymgr_set_per_thread_data(int key, void *value)
{
    pthread_key_t table_key = globals()->table_key;
    struct table *t = pthread_getspecific(table_key);
    size_t count = t != NULL ? t->count : 0;

    for (size_t i = 0; i < count; i++)
        if (t->slots[i].key == key) {
            t->slots[i].value = value;
            return;
        }
    t = realloc(t, sizeof(*t) + (count + 1) * sizeof(t->slots[0]));
    if (t == NULL || pthread_setspecific(table_key, t) != 0)
        abort();
    t->slots[count] = (struct slot){key, value};
    t->count = count + 1;
}
