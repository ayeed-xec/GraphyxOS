/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "NotificationTable.h"

#include "LibSystem.h"

enum { MinimumSlots = 8, MinimumSweepThreshold = 64 };

/* Pointers share their low and high bits, and a string hash may be weak in its low bits; the
   slot is taken from the low bits, so every bit has to reach them. */
static uintptr_t mix(uintptr_t value)
{
    unsigned long long x = value;

    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return (uintptr_t)x;
}

static bool mapResize(NotificationHashMap *map, size_t slotCount)
{
    NotificationHashLink **const slots = calloc(slotCount, sizeof(*slots));

    if (slots == NULL)
        return false;
    for (size_t i = 0; i < map->slotCount; i++) {
        NotificationHashLink *link = map->slots[i];

        while (link != NULL) {
            NotificationHashLink *const next = link->next;
            NotificationHashLink **const slot = &slots[link->hash & (slotCount - 1)];

            link->next = *slot;
            *slot = link;
            link = next;
        }
    }
    free(map->slots);
    map->slots = slots;
    map->slotCount = slotCount;
    return true;
}

static NotificationHashLink *mapFirst(const NotificationHashMap *map, uintptr_t hash)
{
    return (map->slotCount == 0) ? NULL : map->slots[hash & (map->slotCount - 1)];
}

static bool mapInsert(NotificationHashMap *map, NotificationHashLink *link, uintptr_t hash)
{
    if (map->count >= map->slotCount) {
        size_t const wanted = (map->slotCount == 0) ? MinimumSlots : map->slotCount * 2;

        /* A table that cannot grow still works, with longer chains. */
        if (!mapResize(map, wanted) && map->slotCount == 0)
            return false;
    }
    NotificationHashLink **const slot = &map->slots[hash & (map->slotCount - 1)];

    link->hash = hash;
    link->next = *slot;
    *slot = link;
    map->count++;
    return true;
}

static void mapRemove(NotificationHashMap *map, NotificationHashLink *link)
{
    NotificationHashLink **at = &map->slots[link->hash & (map->slotCount - 1)];

    while (*at != link)
        at = &(*at)->next;
    *at = link->next;
    link->next = NULL;
    map->count--;
    if (map->count == 0) {
        free(map->slots);
        map->slots = NULL;
        map->slotCount = 0;
    }
    else if (map->slotCount > MinimumSlots && map->count <= map->slotCount / 8) {
        /* Grown at one entry a slot and shrunk at an eighth, so a table that hovers around one
           size is not rebuilt again and again. */
        (void)mapResize(map, map->slotCount / 2);
    }
}

static NotificationNameEntry *findName(const NotificationTable *table, const void *name,
                                       uintptr_t hash)
{
    for (NotificationHashLink *link = mapFirst(&table->names, hash); link != NULL;
         link = link->next) {
        NotificationNameEntry *const entry = (NotificationNameEntry *)link;

        if (link->hash == hash && table->callbacks.namesEqual(entry->name, name))
            return entry;
    }
    return NULL;
}

static NotificationBucket *findBucket(const NotificationNameEntry *entry, const void *object,
                                      uintptr_t hash)
{
    for (NotificationHashLink *link = mapFirst(&entry->objects, hash); link != NULL;
         link = link->next) {
        NotificationBucket *const bucket = (NotificationBucket *)link;

        if (bucket->object == object)
            return bucket;
    }
    return NULL;
}

static NotificationIdentityEntry *findIdentity(const NotificationTable *table, const void *identity,
                                               uintptr_t hash)
{
    for (NotificationHashLink *link = mapFirst(&table->identities, hash); link != NULL;
         link = link->next) {
        NotificationIdentityEntry *const entry = (NotificationIdentityEntry *)link;

        if (entry->identity == identity)
            return entry;
    }
    return NULL;
}

static void dropNameIfEmpty(NotificationTable *table, NotificationNameEntry *entry)
{
    if (entry == &table->anyName || entry->anyObject.count != 0 || entry->objects.count != 0)
        return;
    mapRemove(&table->names, &entry->link);
    table->callbacks.releaseName(entry->name);
    free(entry);
}

static void dropBucketIfEmpty(NotificationTable *table, NotificationBucket *bucket)
{
    NotificationNameEntry *const owner = bucket->owner;

    if (bucket->count != 0)
        return;
    if (bucket != &owner->anyObject) {
        mapRemove(&owner->objects, &bucket->link);
        free(bucket);
    }
    dropNameIfEmpty(table, owner);
}

static void dropIdentityIfEmpty(NotificationTable *table, NotificationIdentityEntry *entry)
{
    if (entry->first != NULL)
        return;
    mapRemove(&table->identities, &entry->link);
    free(entry);
}

void NotificationTableInit(NotificationTable *table, const NotificationTableCallbacks *callbacks)
{
    memset(table, 0, sizeof(*table));
    table->callbacks = *callbacks;
    table->anyName.anyObject.owner = &table->anyName;
    table->sweepThreshold = MinimumSweepThreshold;
}

void NotificationTableDestroy(NotificationTable *table)
{
    free(table->names.slots);
    free(table->identities.slots);
    free(table->anyName.objects.slots);
    memset(table, 0, sizeof(*table));
}

bool NotificationTableInsert(NotificationTable *table, NotificationRecord *record, const void *name,
                             uintptr_t nameHash, const void *object, const void *identity)
{
    uintptr_t const identityHash = mix((uintptr_t)identity);
    NotificationIdentityEntry *identityEntry = findIdentity(table, identity, identityHash);

    if (identityEntry == NULL) {
        identityEntry = calloc(1, sizeof(*identityEntry));
        if (identityEntry == NULL)
            return false;
        identityEntry->identity = identity;
        if (!mapInsert(&table->identities, &identityEntry->link, identityHash)) {
            free(identityEntry);
            return false;
        }
    }

    NotificationNameEntry *entry = &table->anyName;

    if (name != NULL) {
        uintptr_t const hash = mix(nameHash);

        entry = findName(table, name, hash);
        if (entry == NULL) {
            entry = calloc(1, sizeof(*entry));
            if (entry == NULL) {
                dropIdentityIfEmpty(table, identityEntry);
                return false;
            }
            entry->anyObject.owner = entry;
            if (!mapInsert(&table->names, &entry->link, hash)) {
                free(entry);
                dropIdentityIfEmpty(table, identityEntry);
                return false;
            }
            entry->name = table->callbacks.retainName(name);
        }
    }

    NotificationBucket *bucket = &entry->anyObject;

    if (object != NULL) {
        uintptr_t const hash = mix((uintptr_t)object);

        bucket = findBucket(entry, object, hash);
        if (bucket == NULL) {
            bucket = calloc(1, sizeof(*bucket));
            if (bucket != NULL && !mapInsert(&entry->objects, &bucket->link, hash)) {
                free(bucket);
                bucket = NULL;
            }
            if (bucket == NULL) {
                dropNameIfEmpty(table, entry);
                dropIdentityIfEmpty(table, identityEntry);
                return false;
            }
            bucket->object = object;
            bucket->owner = entry;
        }
    }

    record->sequence = table->nextSequence++;
    record->bucket = bucket;
    record->next = NULL;
    record->previous = bucket->last;
    if (bucket->last != NULL)
        bucket->last->next = record;
    else
        bucket->first = record;
    bucket->last = record;
    bucket->count++;

    record->identityEntry = identityEntry;
    record->identityPrevious = NULL;
    record->identityNext = identityEntry->first;
    if (identityEntry->first != NULL)
        identityEntry->first->identityPrevious = record;
    identityEntry->first = record;

    table->count++;
    return true;
}

/* The record is linked. Frees the bucket, the name entry and the identity entry it was the
   last record of. */
static void unlinkRecord(NotificationTable *table, NotificationRecord *record)
{
    NotificationBucket *const bucket = record->bucket;
    NotificationIdentityEntry *const identityEntry = record->identityEntry;

    if (record->previous != NULL)
        record->previous->next = record->next;
    else
        bucket->first = record->next;
    if (record->next != NULL)
        record->next->previous = record->previous;
    else
        bucket->last = record->previous;
    bucket->count--;

    if (record->identityPrevious != NULL)
        record->identityPrevious->identityNext = record->identityNext;
    else
        identityEntry->first = record->identityNext;
    if (record->identityNext != NULL)
        record->identityNext->identityPrevious = record->identityPrevious;

    record->next = record->previous = NULL;
    record->identityNext = record->identityPrevious = NULL;
    record->bucket = NULL;
    record->identityEntry = NULL;
    __atomic_store_n(&record->removed, 1, __ATOMIC_RELEASE);
    table->count--;

    dropBucketIfEmpty(table, bucket);
    dropIdentityIfEmpty(table, identityEntry);
}

static bool snapshotReserve(NotificationSnapshot *snapshot, size_t count)
{
    if (count <= NotificationSnapshotInline) {
        snapshot->records = snapshot->inlineRecords;
        return true;
    }
    if (count > (size_t)-1 / sizeof(*snapshot->records))
        return false;
    snapshot->records = malloc(count * sizeof(*snapshot->records));
    if (snapshot->records == NULL) {
        snapshot->records = snapshot->inlineRecords;
        return false;
    }
    return true;
}

bool NotificationTableMatch(NotificationTable *table, const void *name, uintptr_t nameHash,
                            const void *object, NotificationSnapshot *snapshot)
{
    NotificationNameEntry *const entries[2] = {
        (name != NULL) ? findName(table, name, mix(nameHash)) : NULL, &table->anyName};
    NotificationRecord *cursors[4];
    size_t lists = 0, total = 0;

    for (int i = 0; i < 2; i++) {
        NotificationNameEntry *const entry = entries[i];

        if (entry == NULL)
            continue;
        if (object != NULL && entry->objects.count != 0) {
            NotificationBucket *const bucket = findBucket(entry, object, mix((uintptr_t)object));

            if (bucket != NULL) {
                cursors[lists++] = bucket->first;
                total += bucket->count;
            }
        }
        if (entry->anyObject.count != 0) {
            cursors[lists++] = entry->anyObject.first;
            total += entry->anyObject.count;
        }
    }
    snapshot->count = 0;
    if (total == 0)
        return true;
    if (!snapshotReserve(snapshot, total))
        return false;
    /* Each list is in registration order; taking the oldest head each time gives that order
       over all of them. */
    for (size_t taken = 0; taken < total; taken++) {
        size_t oldest = lists;

        for (size_t i = 0; i < lists; i++)
            if (cursors[i] != NULL &&
                (oldest == lists || cursors[i]->sequence < cursors[oldest]->sequence))
                oldest = i;
        NotificationRecord *const record = cursors[oldest];

        cursors[oldest] = record->next;
        NotificationRecordRetain(record);
        snapshot->records[snapshot->count++] = record;
    }
    return true;
}

bool NotificationTableCopyAll(NotificationTable *table, NotificationSnapshot *snapshot)
{
    snapshot->count = 0;
    if (table->count == 0)
        return true;
    if (!snapshotReserve(snapshot, table->count))
        return false;
    for (size_t i = 0; i < table->identities.slotCount; i++)
        for (NotificationHashLink *link = table->identities.slots[i]; link != NULL;
             link = link->next)
            for (NotificationRecord *record = ((NotificationIdentityEntry *)link)->first;
                 record != NULL; record = record->identityNext) {
                NotificationRecordRetain(record);
                snapshot->records[snapshot->count++] = record;
            }
    return true;
}

NotificationRecord *NotificationTableRemove(NotificationTable *table, const void *identity,
                                            const void *name, uintptr_t nameHash,
                                            const void *object)
{
    NotificationIdentityEntry *const identityEntry =
        findIdentity(table, identity, mix((uintptr_t)identity));
    NotificationRecord *removed = NULL, **tail = &removed;
    NotificationRecord *next;
    const NotificationNameEntry *wanted = NULL;

    if (identityEntry == NULL)
        return NULL;
    if (name != NULL) {
        wanted = findName(table, name, mix(nameHash));
        if (wanted == NULL)
            return NULL;
    }
    /* Unlinking the last record of the name entry or of the identity entry frees that entry.
       Neither is read after that: no record is left to compare with the first, and `next` is
       NULL by then for the second. */
    for (NotificationRecord *record = identityEntry->first; record != NULL; record = next) {
        next = record->identityNext;
        if (wanted != NULL && record->bucket->owner != wanted)
            continue;
        if (object != NULL && record->bucket->object != object)
            continue;
        unlinkRecord(table, record);
        record->removedNext = NULL;
        *tail = record;
        tail = &record->removedNext;
    }
    return removed;
}

bool NotificationTableUnlink(NotificationTable *table, NotificationRecord *record)
{
    if (record->bucket == NULL)
        return false;
    unlinkRecord(table, record);
    return true;
}

NotificationRecord *NotificationTableRemoveAll(NotificationTable *table)
{
    NotificationRecord *all = NULL;

    /* Collected first: unlinking frees the entries this walks over. */
    for (size_t i = 0; i < table->identities.slotCount; i++)
        for (NotificationHashLink *link = table->identities.slots[i]; link != NULL;
             link = link->next)
            for (NotificationRecord *record = ((NotificationIdentityEntry *)link)->first;
                 record != NULL; record = record->identityNext) {
                record->removedNext = all;
                all = record;
            }
    for (NotificationRecord *record = all; record != NULL; record = record->removedNext)
        unlinkRecord(table, record);
    return all;
}

bool NotificationTableWantsSweep(const NotificationTable *table)
{
    return table->count >= table->sweepThreshold;
}

void NotificationTableSwept(NotificationTable *table)
{
    size_t const doubled = (table->count > (size_t)-1 / 2) ? (size_t)-1 : table->count * 2;

    table->sweepThreshold = (doubled < MinimumSweepThreshold) ? MinimumSweepThreshold : doubled;
}

void NotificationSnapshotInit(NotificationSnapshot *snapshot)
{
    snapshot->records = snapshot->inlineRecords;
    snapshot->count = 0;
}

void NotificationSnapshotFree(NotificationSnapshot *snapshot)
{
    if (snapshot->records != snapshot->inlineRecords)
        free(snapshot->records);
    snapshot->records = snapshot->inlineRecords;
    snapshot->count = 0;
}
