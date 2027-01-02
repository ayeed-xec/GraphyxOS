/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The registrations of a notification center: a hash table keyed by name, then by object, with
 * a separate bucket for "any name" and, under each name, for "any object". A post looks at no
 * more than four buckets, so it costs in proportion to the registrations that match, not to
 * the registrations there are. A second table, keyed by observer, finds the registrations of
 * one observer for removal.
 *
 *   insert   O(1) expected, amortized over the growth of the tables
 *   match    O(m) for m registrations in the (at most four) matching buckets
 *   remove   O(r) for r registrations of that observer
 *
 * The table is plain C and does no locking: the center calls it with its lock held. Two things
 * are safe without the lock, on a record the caller holds a reference to: the reference count
 * and the "removed" mark. The table never calls out except through the three name callbacks.
 */

#ifndef FOUNDATION_NOTIFICATIONTABLE_H
#define FOUNDATION_NOTIFICATIONTABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#pragma GCC visibility push(hidden)

typedef struct NotificationHashLink {
    struct NotificationHashLink *next;
    uintptr_t hash;
} NotificationHashLink;

/* Chained hash table of links that live inside their entries. */
typedef struct NotificationHashMap {
    NotificationHashLink **slots;
    size_t slotCount; /* zero or a power of two */
    size_t count;
} NotificationHashMap;

struct NotificationRecord;
struct NotificationNameEntry;
struct NotificationIdentityEntry;

/* The registrations for one name and one object, oldest first. */
typedef struct NotificationBucket {
    NotificationHashLink link;
    const void *object; /* NULL in the "any object" bucket */
    struct NotificationNameEntry *owner;
    struct NotificationRecord *first;
    struct NotificationRecord *last;
    size_t count;
} NotificationBucket;

typedef struct NotificationNameEntry {
    NotificationHashLink link;
    const void *name; /* NULL in the "any name" entry */
    NotificationHashMap objects;
    NotificationBucket anyObject;
} NotificationNameEntry;

/* One registration. Whoever makes a record puts this first in its own structure and gives the
   record to the table with one reference, which the table owns until the record is unlinked;
   the function that unlinks hands that reference back. */
typedef struct NotificationRecord {
    struct NotificationRecord *next; /* in its bucket */
    struct NotificationRecord *previous;
    struct NotificationRecord *identityNext; /* the registrations of one observer */
    struct NotificationRecord *identityPrevious;
    struct NotificationRecord *removedNext; /* the list a removal gives back */
    NotificationBucket *bucket;             /* NULL once unlinked */
    struct NotificationIdentityEntry *identityEntry;
    unsigned long long sequence; /* registration order over the whole table */
    long references;             /* atomic */
    unsigned char removed;       /* atomic; set when unlinked, never cleared */
} NotificationRecord;

typedef struct NotificationIdentityEntry {
    NotificationHashLink link;
    const void *identity;
    NotificationRecord *first;
} NotificationIdentityEntry;

typedef struct NotificationTableCallbacks {
    bool (*namesEqual)(const void *left, const void *right);
    const void *(*retainName)(const void *name);
    void (*releaseName)(const void *name);
} NotificationTableCallbacks;

typedef struct NotificationTable {
    NotificationTableCallbacks callbacks;
    NotificationHashMap names;
    NotificationNameEntry anyName;
    NotificationHashMap identities;
    size_t count;
    size_t sweepThreshold;
    unsigned long long nextSequence;
} NotificationTable;

enum { NotificationSnapshotInline = 16 };

/* Records with a reference each, for use after the lock is dropped. */
typedef struct NotificationSnapshot {
    NotificationRecord **records;
    size_t count;
    NotificationRecord *inlineRecords[NotificationSnapshotInline];
} NotificationSnapshot;

void NotificationTableInit(NotificationTable *table, const NotificationTableCallbacks *callbacks);

/* Frees the table's own memory. The table is empty: see NotificationTableRemoveAll. */
void NotificationTableDestroy(NotificationTable *table);

/* Registers the record for `name` (NULL: any name) from `object` (NULL: any object), for the
   observer `identity`. Names are compared with namesEqual and must hash alike when equal;
   objects and identities are compared as pointers and never dereferenced. Returns false, with
   nothing changed, when there is no memory. */
bool NotificationTableInsert(NotificationTable *table, NotificationRecord *record, const void *name,
                             uintptr_t nameHash, const void *object, const void *identity);

/* Fills the snapshot with the records that hear a post of `name` from `object` (NULL: no
   object), in registration order, each with one more reference. Returns false, with an empty
   snapshot, when there is no memory. */
bool NotificationTableMatch(NotificationTable *table, const void *name, uintptr_t nameHash,
                            const void *object, NotificationSnapshot *snapshot);

/* The same for every record of the table, in no particular order. */
bool NotificationTableCopyAll(NotificationTable *table, NotificationSnapshot *snapshot);

/* Unlinks the records of `identity` registered for `name` (NULL: whatever the name) and
   `object` (NULL: whatever the object). Returns them as a list through removedNext; each
   carries the reference the table had. */
NotificationRecord *NotificationTableRemove(NotificationTable *table, const void *identity,
                                            const void *name, uintptr_t nameHash,
                                            const void *object);

/* Unlinks one record. Returns false if it was unlinked before; otherwise the caller now has
   the reference the table had. */
bool NotificationTableUnlink(NotificationTable *table, NotificationRecord *record);

/* Unlinks every record and returns them as NotificationTableRemove does. */
NotificationRecord *NotificationTableRemoveAll(NotificationTable *table);

/* Records whose observer has gone are found by asking each record, which costs O(count). The
   table says when that is due: each time it has doubled since the last sweep, so the cost per
   insert stays constant and dead records never outnumber the live ones for long. */
bool NotificationTableWantsSweep(const NotificationTable *table);
void NotificationTableSwept(NotificationTable *table);

void NotificationSnapshotInit(NotificationSnapshot *snapshot);

/* Frees the array. The references of the records are the caller's to give back first. */
void NotificationSnapshotFree(NotificationSnapshot *snapshot);

static inline void NotificationRecordInit(NotificationRecord *record)
{
    record->next = record->previous = NULL;
    record->identityNext = record->identityPrevious = NULL;
    record->removedNext = NULL;
    record->bucket = NULL;
    record->identityEntry = NULL;
    record->sequence = 0;
    record->references = 1;
    record->removed = 0;
}

static inline void NotificationRecordRetain(NotificationRecord *record)
{
    (void)__atomic_fetch_add(&record->references, 1, __ATOMIC_RELAXED);
}

/* Returns true when that was the last reference: the caller then frees the record. */
static inline bool NotificationRecordRelease(NotificationRecord *record)
{
    return __atomic_sub_fetch(&record->references, 1, __ATOMIC_ACQ_REL) == 0;
}

static inline bool NotificationRecordIsRemoved(const NotificationRecord *record)
{
    return __atomic_load_n(&record->removed, __ATOMIC_ACQUIRE) != 0;
}

#pragma GCC visibility pop

#endif /* FOUNDATION_NOTIFICATIONTABLE_H */
