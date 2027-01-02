/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The set of one owner. Its file is a dictionary of label to boolean, true for
 * disabled.
 *
 * Every change gets the next number. A write takes the whole set and remembers the
 * number it was made at; when it succeeds, every label whose last change is not
 * younger is on the disk. A label that is changed and changed back during a write is
 * younger than the write, so nobody takes the value in the middle for the last one.
 * A write that failed proves nothing about what is in the file, but the labels that
 * were saved before and did not change since are the same in the old and the new file.
 */

#include "overrides.h"

#include "hash.h"
#include "launchd.h"
#include "map.h"
#include "target.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* Above what plist_write_xml puts around the entries and around one label. */
#define FILE_FRAME_BYTES 512u
#define ENTRY_FRAME_BYTES 32u

struct entry {
    struct map_node node;
    struct entry *next;
    uint64_t changed; /* number of the last change; 0: as the file had it */
    bool disabled;
    char label[];
};

struct waiters {
    struct override_waiter *first;
    struct override_waiter **end; /* NULL while the queue is empty */
};

struct overrides {
    struct alloc mem;
    bool system;
    uid_t owner;
    bool loaded;    /* what the file has is in the set, or it has nothing of use */
    bool previous;  /* the file is no set and its previous copy is asked for; problem is why */
    bool set_aside; /* the old file has something this set has not */
    bool wanted;    /* a write is to be made */
    bool writing;
    bool ending;
    bool sorted;
    struct map by_label;
    struct entry *entries;
    size_t count;
    size_t file_bytes;   /* at least the size of the file, were it written now */
    uint64_t changes;    /* number of the last change */
    uint64_t saved;      /* changes up to this one are on the disk */
    uint64_t write_made; /* the running write has the changes up to this one */
    struct waiters next_write;
    struct waiters this_write;
    const char *problem; /* why labels of the file do not count, or NULL */
    int problem_error;
};

static void waiters_add(struct waiters *queue, struct override_waiter *waiter)
{
    waiter->next = NULL;
    if (queue->end == NULL) {
        queue->first = waiter;
    }
    else {
        *queue->end = waiter;
    }
    queue->end = &waiter->next;
}

static struct waiters waiters_take(struct waiters *queue)
{
    struct waiters taken = *queue;

    memset(queue, 0, sizeof(*queue));
    return taken;
}

/*
 * done may free its waiter, change the set or end it, so this comes last and
 * works on a queue that the set no longer has.
 */
static void waiters_answer(struct waiters queue, int error)
{
    struct override_waiter *waiter = queue.first;

    while (waiter != NULL) {
        struct override_waiter *next = waiter->next;

        waiter->next = NULL;
        waiter->done(waiter, error);
        waiter = next;
    }
}

struct overrides *overrides_create(const struct alloc *mem, bool system, uid_t owner)
{
    struct overrides *set = mem->alloc(mem->ctx, sizeof(*set));

    if (set == NULL) {
        return NULL;
    }
    memset(set, 0, sizeof(*set));
    set->mem = *mem;
    set->system = system;
    set->owner = owner;
    set->sorted = true;
    set->file_bytes = FILE_FRAME_BYTES;
    return set;
}

void overrides_destroy(struct overrides *set)
{
    struct alloc mem;
    struct entry *entry;

    if (set == NULL || set->ending) {
        return;
    }
    set->ending = true;
    waiters_answer(waiters_take(&set->this_write), ECANCELED);
    waiters_answer(waiters_take(&set->next_write), ECANCELED);
    mem = set->mem;
    entry = set->entries;
    while (entry != NULL) {
        struct entry *next = entry->next;

        mem.free(mem.ctx, entry);
        entry = next;
    }
    map_free(&set->by_label, &mem);
    mem.free(mem.ctx, set);
}

static struct entry *find(const struct overrides *set, const char *label)
{
    struct map_node *node = map_first(&set->by_label, hash_string(0, label));

    for (; node != NULL; node = map_next(node)) {
        struct entry *entry = MAP_ENTRY(node, struct entry, node);

        if (strcmp(entry->label, label) == 0) {
            return entry;
        }
    }
    return NULL;
}

static size_t entry_bytes(const char *label)
{
    size_t bytes = ENTRY_FRAME_BYTES;

    for (; *label != '\0'; label++) {
        bytes += *label == '&' ? 5u : *label == '<' || *label == '>' ? 4u : 1u;
    }
    return bytes;
}

/* label is valid and not in the set. */
static int add(struct overrides *set, const char *label, bool disabled, uint64_t changed)
{
    size_t length = strlen(label);
    size_t bytes = entry_bytes(label);
    struct entry *entry;

    if (set->count >= OVERRIDES_MAX || bytes > OVERRIDES_BYTES_MAX - set->file_bytes) {
        return ENOSPC;
    }
    entry = set->mem.alloc(set->mem.ctx, sizeof(*entry) + length + 1);
    if (entry == NULL) {
        return ENOMEM;
    }
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->label, label, length + 1);
    entry->disabled = disabled;
    entry->changed = changed;
    map_insert(&set->by_label, &set->mem, &entry->node, hash_string(0, label));
    entry->next = set->entries;
    set->entries = entry;
    set->sorted = false;
    set->count++;
    set->file_bytes += bytes;
    return 0;
}

static struct entry *merge(struct entry *a, struct entry *b)
{
    struct entry *first = NULL;
    struct entry **end = &first;

    while (a != NULL && b != NULL) {
        struct entry **least = strcmp(a->label, b->label) <= 0 ? &a : &b;

        *end = *least;
        end = &(*least)->next;
        *least = *end;
    }
    *end = a != NULL ? a : b;
    return first;
}

/* A merge sort of the list itself: it needs no memory, so it cannot fail. */
static void sort(struct overrides *set)
{
    struct entry *runs[16] = {NULL}; /* runs[i] is empty or has 2^i entries, the last any number */
    const size_t last = sizeof(runs) / sizeof(runs[0]) - 1;
    struct entry *all = NULL;

    if (set->sorted) {
        return;
    }
    while (set->entries != NULL) {
        struct entry *run = set->entries;
        size_t i = 0;

        set->entries = run->next;
        run->next = NULL;
        for (; i < last && runs[i] != NULL; i++) {
            run = merge(runs[i], run);
            runs[i] = NULL;
        }
        runs[i] = merge(runs[i], run);
    }
    for (size_t i = 0; i <= last; i++) {
        all = merge(runs[i], all);
    }
    set->entries = all;
    set->sorted = true;
}

/* Takes out what add put in for the file: it has no number of a change. */
static void forget_file(struct overrides *set)
{
    struct entry **link = &set->entries;

    while (*link != NULL) {
        struct entry *entry = *link;

        if (entry->changed != 0) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        map_remove(&set->by_label, &entry->node);
        set->count--;
        set->file_bytes -= entry_bytes(entry->label);
        set->mem.free(set->mem.ctx, entry);
    }
}

/* Whose lines in the log are about the set: 0 for the system. */
static uid_t log_uid(const struct overrides *set)
{
    return set->system ? 0 : set->owner;
}

/* False, with nothing taken, when memory runs out. */
static bool take_file(struct overrides *set, struct log *log, const char *name,
                      const struct plist *file)
{
    const uid_t uid = log_uid(set);
    size_t no_room = 0;
    size_t no_use = 0;

    for (size_t i = 0; i < file->u.dict.count; i++) {
        const char *label = file->u.dict.keys[i];
        const struct plist *value = file->u.dict.values[i];
        int error = 0;

        if (!target_label_valid(label)) {
            /* The label is not printed: it can hold anything. */
            log_message_for(log, uid, LOG_ERROR, "%s: entry %zu has no valid label, ignored", name,
                            i + 1);
            no_use++;
        }
        else if (value->type != PLIST_BOOL) {
            log_message_for(log, uid, LOG_ERROR, "%s: the value of %s is no boolean, ignored", name,
                            label);
            no_use++;
        }
        else if (find(set, label) == NULL) {
            /* A label that is there was set before the file was read, and that is newer. */
            error = add(set, label, value->u.boolean, 0);
        }
        if (error == ENOMEM) {
            forget_file(set);
            return false;
        }
        no_room += error != 0;
    }
    if (no_room != 0) {
        log_message_for(log, uid, LOG_ERROR,
                        "%s: no room for %zu labels, the next write keeps the old file", name,
                        no_room);
    }
    if (no_room != 0 || no_use != 0) {
        set->set_aside = true;
        set->problem =
            no_room != 0 ? "it has more labels than fit" : "it has entries that are of no use";
    }
    return true;
}

/* It could not be read this time. It may be a good one, so no write may take its place. */
static void not_read(struct overrides *set, struct log *log, const char *name, int error)
{
    log_message_for(log, log_uid(set), LOG_ERROR,
                    "%s: cannot be read: error %d; what it disables is not disabled, and the next "
                    "change reads it again",
                    name, error);
    set->problem = "it could not be read";
    set->problem_error = error;
    set->wanted = false;
    waiters_answer(waiters_take(&set->next_write), error);
}

/* It is there and no set. Whether anything counts is known when its previous copy was read. */
static void ask_previous(struct overrides *set, const char *why)
{
    set->previous = true;
    set->problem = why;
}

/*
 * Neither the file nor its previous copy is a set. The next write takes the file's place
 * and keeps it under another name.
 */
static void not_usable(struct overrides *set, struct log *log, const char *name, const char *why)
{
    log_message_for(log, log_uid(set), LOG_ERROR,
                    "%s: cannot be used: %s; what it disables is not disabled, and the next change "
                    "keeps it as %s.damaged",
                    name, why, name);
    set->loaded = true;
    set->set_aside = true;
    set->problem = why;
}

void overrides_loaded(struct overrides *set, struct log *log, const unsigned char *bytes,
                      size_t length, int error)
{
    const char *why = NULL;
    struct plist *file = NULL;
    bool taken;
    char name[64];

    if (set->loaded) {
        return;
    }
    overrides_file_name(set, name);
    set->previous = false;
    set->problem = NULL;
    set->problem_error = 0;
    switch (error) {
    case 0:
        break;
    case ENOENT:
        set->loaded = true;
        return;
    case EPERM:
        ask_previous(set,
                     "it is no regular file, or others than root can write it or its directory");
        return;
    case EFBIG:
        ask_previous(set, "it is too large");
        return;
    default:
        not_read(set, log, name, error);
        return;
    }
    file = plist_parse(&set->mem, bytes, length, &why);
    if (file == NULL && why == plist_no_memory) {
        not_read(set, log, name, ENOMEM);
        return;
    }
    if (file == NULL || file->type != PLIST_DICT) {
        ask_previous(set, file != NULL ? "it is no dictionary" : why);
        plist_free(&set->mem, file);
        return;
    }
    taken = take_file(set, log, name, file);
    plist_free(&set->mem, file);
    if (!taken) {
        not_read(set, log, name, ENOMEM);
        return;
    }
    set->loaded = true;
}

bool overrides_want_previous(const struct overrides *set)
{
    return set->previous;
}

void overrides_previous_loaded(struct overrides *set, struct log *log, const unsigned char *bytes,
                               size_t length, int error)
{
    const char *unusable = set->problem; /* why the file is no set */
    const char *why = NULL;
    struct plist *file = NULL;
    char name[64];
    char copy[80];

    if (set->loaded || !set->previous) {
        return;
    }
    /* Whatever the answer is, it is not asked for again before the file was read again. */
    set->previous = false;
    overrides_file_name(set, name);
    snprintf(copy, sizeof(copy), "%s.previous", name);
    if (error == 0) {
        file = plist_parse(&set->mem, bytes, length, &why);
        if (file == NULL && why == plist_no_memory) {
            error = ENOMEM;
        }
        else if (file == NULL || file->type != PLIST_DICT) {
            error = EPERM; /* it is there and no set */
        }
        else if (!take_file(set, log, copy, file)) {
            error = ENOMEM;
        }
        plist_free(&set->mem, file);
    }
    switch (error) {
    case 0:
        break;
    case ENOENT:
    case EPERM:
    case EFBIG:
        not_usable(set, log, name, unusable);
        return;
    default:
        /* The copy may be a good one, so the file is not given up for damaged. */
        not_read(set, log, copy, error);
        return;
    }
    log_message_for(log, log_uid(set), LOG_ERROR,
                    "%s: cannot be used: %s; %s is used, the last change may be missing, and the "
                    "next change keeps the file as %s.damaged",
                    name, unusable, copy, name);
    set->loaded = true;
    set->set_aside = true;
    set->problem = "it cannot be used, and the copy from before its last change is used";
}

const char *overrides_problem(const struct overrides *set, int *error)
{
    *error = set->problem_error;
    return set->problem;
}

bool overrides_were_read(const struct overrides *set)
{
    return set->loaded;
}

bool overrides_wait(const struct overrides *set)
{
    return set->wanted;
}

enum override overrides_get(const struct overrides *set, const char *label)
{
    const struct entry *entry = find(set, label);

    if (entry == NULL) {
        return OVERRIDE_NONE;
    }
    return entry->disabled ? OVERRIDE_DISABLED : OVERRIDE_ENABLED;
}

int overrides_set(struct overrides *set, const char *label, bool enabled,
                  struct override_waiter *waiter)
{
    struct entry *entry;

    if (set->ending) {
        return ECANCELED;
    }
    /* One label that the reader refuses would make the whole file a damaged one. */
    if (!target_label_valid(label)) {
        return EINVAL;
    }
    entry = find(set, label);
    if (entry == NULL) {
        int error = add(set, label, !enabled, set->changes + 1);

        if (error != 0) {
            return error;
        }
        set->changes++;
    }
    else if (entry->disabled == enabled) {
        entry->disabled = !enabled;
        entry->changed = ++set->changes;
    }
    else if (entry->changed <= set->saved) {
        if (waiter != NULL) {
            waiter->next = NULL;
            waiter->done(waiter, 0);
        }
        return 0;
    }
    /* Also for a value that a write failed to save: to say it again is to try again. */
    set->wanted = true;
    if (waiter != NULL) {
        waiters_add(&set->next_write, waiter);
    }
    return 0;
}

void overrides_each(const struct overrides *set,
                    bool (*callback)(void *ctx, const char *label, bool enabled), void *ctx)
{
    /* Sorting changes the order of the list and nothing that a caller can see. */
    sort((struct overrides *)(uintptr_t)set);
    for (const struct entry *entry = set->entries; entry != NULL; entry = entry->next) {
        if (!callback(ctx, entry->label, !entry->disabled)) {
            return;
        }
    }
}

static char *file_make(struct overrides *set, size_t *length)
{
    /* The writer changes nothing, so all entries can share two values. */
    struct plist off = {.type = PLIST_BOOL, .u.boolean = false};
    struct plist on = {.type = PLIST_BOOL, .u.boolean = true};
    struct plist dict = {.type = PLIST_DICT};
    size_t n = set->count != 0 ? set->count : 1;
    struct alloc *mem = &set->mem;
    char *text = NULL;

    dict.u.dict.keys = mem->alloc(mem->ctx, n * sizeof(*dict.u.dict.keys));
    dict.u.dict.values = mem->alloc(mem->ctx, n * sizeof(*dict.u.dict.values));
    if (dict.u.dict.keys != NULL && dict.u.dict.values != NULL) {
        sort(set);
        for (struct entry *entry = set->entries; entry != NULL; entry = entry->next) {
            dict.u.dict.keys[dict.u.dict.count] = entry->label;
            dict.u.dict.values[dict.u.dict.count++] = entry->disabled ? &on : &off;
        }
        text = plist_write_xml(mem, &dict, length);
    }
    mem->free(mem->ctx, dict.u.dict.keys);
    mem->free(mem->ctx, dict.u.dict.values);
    return text;
}

int overrides_next_write(struct overrides *set, unsigned char **bytes, size_t *length,
                         bool *set_aside)
{
    char *text;

    *bytes = NULL;
    *length = 0;
    *set_aside = false;
    /* Before the file is read a write would throw away what is in it. */
    if (!set->loaded || !set->wanted || set->writing || set->ending) {
        return 0;
    }
    set->wanted = false;
    text = file_make(set, length);
    if (text == NULL) {
        waiters_answer(waiters_take(&set->next_write), ENOMEM);
        return 0;
    }
    set->writing = true;
    set->write_made = set->changes;
    set->this_write = waiters_take(&set->next_write);
    *bytes = (unsigned char *)text;
    *set_aside = set->set_aside;
    return 1;
}

void overrides_written(struct overrides *set, int error)
{
    if (!set->writing) {
        return;
    }
    set->writing = false;
    if (error == 0) {
        set->saved = set->write_made;
        set->set_aside = false;
    }
    waiters_answer(waiters_take(&set->this_write), error);
}

void overrides_file_name(const struct overrides *set, char name[64])
{
    if (set->system) {
        snprintf(name, 64, "disabled.plist");
    }
    else {
        snprintf(name, 64, "disabled.%u.plist", (unsigned)set->owner);
    }
}
