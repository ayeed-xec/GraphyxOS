/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The table of a notification center (Frameworks/Foundation/src/NotificationTable.c) against
 * a flat list that is searched from end to end, which is what the table replaces:
 *   model       random inserts, removals with wildcards, posts, unlinks and sweeps
 *   memory      every allocation failing in turn; nothing left allocated at the end
 *   cost        a post looks at the matching buckets only, whatever else is registered
 *   threads     posts beside inserts and removals, as the center uses the table (for TSan)
 */

#include "NotificationTable.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long checks, failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20)                                                                    \
                printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                     \
        }                                                                                          \
    } while (0)

/* ---- the allocator the table is compiled against (run.sh renames malloc, calloc, free) ---- */

static long liveAllocations;
static long allocationsUntilFailure = -1; /* -1: never fail */
static pthread_mutex_t allocationLock = PTHREAD_MUTEX_INITIALIZER;

static int allocationAllowed(void)
{
    int allowed = 1;

    pthread_mutex_lock(&allocationLock);
    if (allocationsUntilFailure == 0)
        allowed = 0;
    else {
        if (allocationsUntilFailure > 0)
            allocationsUntilFailure--;
        liveAllocations++;
    }
    pthread_mutex_unlock(&allocationLock);
    return allowed;
}

void *hookMalloc(size_t size);
void *hookCalloc(size_t count, size_t size);
void hookFree(void *pointer);

void *hookMalloc(size_t size)
{
    return allocationAllowed() ? malloc(size) : NULL;
}

void *hookCalloc(size_t count, size_t size)
{
    return allocationAllowed() ? calloc(count, size) : NULL;
}

void hookFree(void *pointer)
{
    if (pointer == NULL)
        return;
    pthread_mutex_lock(&allocationLock);
    liveAllocations--;
    pthread_mutex_unlock(&allocationLock);
    free(pointer);
}

/* ---- names: equal by value, and the table keeps its own copy ---- */

static long nameBalance;
static long nameComparisons;
static unsigned hashModulus; /* 0: the value itself; else many names share a hash */

static bool namesEqual(const void *left, const void *right)
{
    nameComparisons++;
    return *(const int *)left == *(const int *)right;
}

static const void *retainName(const void *name)
{
    int *const copy = malloc(sizeof(int));

    *copy = *(const int *)name;
    nameBalance++;
    return copy;
}

static void releaseName(const void *name)
{
    nameBalance--;
    free((void *)name);
}

static const NotificationTableCallbacks callbacks = {namesEqual, retainName, releaseName};

static uintptr_t hashOfName(int value)
{
    return hashModulus ? (uintptr_t)value % hashModulus : (uintptr_t)value;
}

/* ---- records ---- */

typedef struct TestRecord {
    NotificationRecord core;
    int name;     /* -1: any */
    int object;   /* -1: any */
    int identity; /* index into identities */
    long serial;
} TestRecord;

static long liveRecords;

static TestRecord *makeRecord(int name, int object, int identity, long serial)
{
    TestRecord *const record = malloc(sizeof(*record));

    NotificationRecordInit(&record->core);
    record->name = name;
    record->object = object;
    record->identity = identity;
    record->serial = serial;
    __atomic_fetch_add(&liveRecords, 1, __ATOMIC_RELAXED);
    return record;
}

static void releaseRecord(NotificationRecord *record)
{
    if (NotificationRecordRelease(record)) {
        __atomic_fetch_sub(&liveRecords, 1, __ATOMIC_RELAXED);
        free(record);
    }
}

enum { NameCount = 7, ObjectCount = 6, IdentityCount = 9, ModelLimit = 400 };

static int nameValues[NameCount];
static char objects[ObjectCount];
static char identities[IdentityCount];

static const void *nameKey(int name, int *storage)
{
    if (name < 0)
        return NULL;
    /* Never the pointer the table was given before: equality is by value. */
    *storage = nameValues[name];
    return storage;
}

static const void *objectKey(int object)
{
    return (object < 0) ? NULL : &objects[object];
}

static unsigned long long randomState;

static unsigned pick(unsigned bound)
{
    randomState = randomState * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(randomState >> 33) % bound;
}

/* ---- the model: every registration in order ---- */

static TestRecord *model[ModelLimit];
static int modelCount;

static void modelRemoveAt(int index)
{
    memmove(&model[index], &model[index + 1], (size_t)(modelCount - index - 1) * sizeof(model[0]));
    modelCount--;
}

static void checkShape(NotificationTable *table)
{
    int names = 0, ids = 0;
    char seenName[NameCount] = {0}, seenIdentity[IdentityCount] = {0};

    for (int i = 0; i < modelCount; i++) {
        if (model[i]->name >= 0 && !seenName[model[i]->name]) {
            seenName[model[i]->name] = 1;
            names++;
        }
        if (!seenIdentity[model[i]->identity]) {
            seenIdentity[model[i]->identity] = 1;
            ids++;
        }
    }
    CHECK(table->count == (size_t)modelCount);
    /* An entry lives exactly as long as it has a record. */
    CHECK(table->names.count == (size_t)names);
    CHECK(table->identities.count == (size_t)ids);
    CHECK(nameBalance == names);
}

static void checkPost(NotificationTable *table, int name, int object)
{
    NotificationSnapshot snapshot;
    int storage;
    size_t expected = 0;
    bool same = true;

    NotificationSnapshotInit(&snapshot);
    CHECK(NotificationTableMatch(table, nameKey(name, &storage), hashOfName(nameValues[name]),
                                 objectKey(object), &snapshot));
    for (int i = 0; i < modelCount; i++) {
        const TestRecord *const each = model[i];

        if (each->name >= 0 && each->name != name)
            continue;
        if (each->object >= 0 && each->object != object)
            continue;
        if (expected >= snapshot.count || snapshot.records[expected] != &each->core)
            same = false;
        expected++;
    }
    CHECK(same);
    CHECK(expected == snapshot.count);
    for (size_t i = 0; i < snapshot.count; i++) {
        CHECK(snapshot.records[i]->references == 2);
        CHECK(!NotificationRecordIsRemoved(snapshot.records[i]));
        releaseRecord(snapshot.records[i]);
    }
    NotificationSnapshotFree(&snapshot);
}

static void modelRun(unsigned long long seed, long rounds, unsigned modulus)
{
    NotificationTable table;
    long serial = 0;

    randomState = seed;
    hashModulus = modulus;
    NotificationTableInit(&table, &callbacks);
    for (long round = 0; round < rounds; round++) {
        unsigned const action = pick(100);

        if (action < 45 && modelCount < ModelLimit) {
            int const name = (int)pick(NameCount + 2) - 2, object = (int)pick(ObjectCount + 2) - 2;
            int storage;
            TestRecord *const record = makeRecord(name < 0 ? -1 : name, object < 0 ? -1 : object,
                                                  (int)pick(IdentityCount), serial++);

            CHECK(
                NotificationTableInsert(&table, &record->core, nameKey(record->name, &storage),
                                        record->name < 0 ? 0 : hashOfName(nameValues[record->name]),
                                        objectKey(record->object), &identities[record->identity]));
            model[modelCount++] = record;
        }
        else if (action < 65) {
            /* Removal: a NULL name or object is "whatever it is", not "registered without". */
            int const identity = (int)pick(IdentityCount);
            int const name = (int)pick(NameCount + 3) - 3, object = (int)pick(ObjectCount + 3) - 3;
            int storage, expected = 0, got = 0;
            NotificationRecord *removed = NotificationTableRemove(
                &table, &identities[identity], nameKey(name < 0 ? -1 : name, &storage),
                name < 0 ? 0 : hashOfName(nameValues[name]), objectKey(object < 0 ? -1 : object));

            for (int i = modelCount - 1; i >= 0; i--) {
                const TestRecord *const each = model[i];

                if (each->identity != identity || (name >= 0 && each->name != name) ||
                    (object >= 0 && each->object != object))
                    continue;
                CHECK(NotificationRecordIsRemoved(&each->core));
                modelRemoveAt(i);
                expected++;
            }
            while (removed != NULL) {
                NotificationRecord *const next = removed->removedNext;

                CHECK(removed->references == 1);
                CHECK(removed->bucket == NULL);
                releaseRecord(removed);
                removed = next;
                got++;
            }
            CHECK(got == expected);
        }
        else if (action < 90) {
            /* In two statements: the order of two calls among the arguments of one call is
               the compiler's choice, and the run has to be the same with every compiler. */
            int const name = (int)pick(NameCount);
            int const object = (int)pick(ObjectCount + 1) - 1;

            checkPost(&table, name, object);
        }
        else if (action < 95 && modelCount > 0) {
            int const index = (int)pick((unsigned)modelCount);
            TestRecord *const record = model[index];

            CHECK(NotificationTableUnlink(&table, &record->core));
            CHECK(!NotificationTableUnlink(&table, &record->core));
            CHECK(NotificationRecordIsRemoved(&record->core));
            modelRemoveAt(index);
            releaseRecord(&record->core);
        }
        else {
            /* A sweep as the center does it: all records out, the dead ones unlinked. */
            int const dead = (int)pick(IdentityCount);
            NotificationSnapshot snapshot;

            NotificationSnapshotInit(&snapshot);
            CHECK(NotificationTableCopyAll(&table, &snapshot));
            CHECK(snapshot.count == (size_t)modelCount);
            for (int i = modelCount - 1; i >= 0; i--)
                if (model[i]->identity == dead)
                    modelRemoveAt(i);
            for (size_t i = 0; i < snapshot.count; i++) {
                TestRecord *const record = (TestRecord *)snapshot.records[i];

                if (record->identity == dead && NotificationTableUnlink(&table, &record->core))
                    releaseRecord(&record->core);
                releaseRecord(&record->core);
            }
            NotificationSnapshotFree(&snapshot);
            NotificationTableSwept(&table);
            CHECK(!NotificationTableWantsSweep(&table));
        }
        if (round % 16 == 0)
            checkShape(&table);
    }
    checkShape(&table);
    NotificationRecord *all = NotificationTableRemoveAll(&table);
    int left = 0;

    while (all != NULL) {
        NotificationRecord *const next = all->removedNext;

        releaseRecord(all);
        all = next;
        left++;
    }
    CHECK(left == modelCount);
    modelCount = 0;
    checkShape(&table);
    NotificationTableDestroy(&table);
    CHECK(liveAllocations == 0);
    CHECK(liveRecords == 0);
    CHECK(nameBalance == 0);
}

/* ---- memory: each allocation of an insert and of a large post fails once ---- */

static void memoryRun(void)
{
    NotificationTable table;
    int storage;

    hashModulus = 0;
    NotificationTableInit(&table, &callbacks);
    for (long failAt = 0; failAt < 8; failAt++) {
        TestRecord *const record = makeRecord(1, 2, 3, failAt);
        long const before = liveAllocations;

        allocationsUntilFailure = failAt;
        bool const inserted = NotificationTableInsert(&table, &record->core, nameKey(1, &storage),
                                                      hashOfName(1), objectKey(2), &identities[3]);
        allocationsUntilFailure = -1;
        if (!inserted) {
            /* Nothing of the half-made registration stays behind. */
            CHECK(liveAllocations == before);
            CHECK(table.count == 0 && table.names.count == 0 && table.identities.count == 0);
            CHECK(nameBalance == 0);
            CHECK(record->core.bucket == NULL);
            releaseRecord(&record->core);
            continue;
        }
        /* Six allocations: the identity entry, the name entry and the bucket, and the slot
           array of the map each of them goes into. */
        CHECK(failAt >= 6);
        CHECK(NotificationTableUnlink(&table, &record->core));
        releaseRecord(&record->core);
        CHECK(liveAllocations == 0);
    }

    TestRecord *records[40];

    for (int i = 0; i < 40; i++) {
        records[i] = makeRecord(1, -1, i % IdentityCount, i);
        CHECK(NotificationTableInsert(&table, &records[i]->core, nameKey(1, &storage),
                                      hashOfName(1), NULL, &identities[i % IdentityCount]));
    }
    NotificationSnapshot snapshot;

    NotificationSnapshotInit(&snapshot);
    allocationsUntilFailure = 0;
    CHECK(!NotificationTableMatch(&table, nameKey(1, &storage), hashOfName(1), NULL, &snapshot));
    CHECK(!NotificationTableCopyAll(&table, &snapshot));
    allocationsUntilFailure = -1;
    CHECK(snapshot.count == 0);
    for (int i = 0; i < 40; i++)
        CHECK(records[i]->core.references == 1);
    CHECK(NotificationTableMatch(&table, nameKey(1, &storage), hashOfName(1), NULL, &snapshot));
    CHECK(snapshot.count == 40);
    for (size_t i = 0; i < snapshot.count; i++) {
        CHECK(snapshot.records[i] == &records[i]->core);
        releaseRecord(snapshot.records[i]);
    }
    NotificationSnapshotFree(&snapshot);
    NotificationRecord *all = NotificationTableRemoveAll(&table);

    while (all != NULL) {
        NotificationRecord *const next = all->removedNext;

        releaseRecord(all);
        all = next;
    }
    NotificationTableDestroy(&table);
    CHECK(liveAllocations == 0 && liveRecords == 0 && nameBalance == 0);
}

/* ---- cost ---- */

enum { Crowd = 5000, ShortLived = 200000 };

static void costRun(void)
{
    NotificationTable table;
    static int crowdNames[Crowd];
    static TestRecord *crowd[Crowd];
    static char crowdIdentities[Crowd];
    NotificationSnapshot snapshot;
    int posted = 77, unknown = Crowd + 5;

    hashModulus = 0;
    NotificationTableInit(&table, &callbacks);
    NotificationSnapshotInit(&snapshot);
    for (int i = 0; i < Crowd; i++) {
        crowdNames[i] = i;
        crowd[i] = makeRecord(0, -1, 0, i);
        CHECK(NotificationTableInsert(&table, &crowd[i]->core, &crowdNames[i], (uintptr_t)i, NULL,
                                      &crowdIdentities[i]));
    }
    /* With 5000 observers of other names, a post compares a handful of names, not 5000. */
    nameComparisons = 0;
    CHECK(NotificationTableMatch(&table, &posted, 77, &objects[0], &snapshot));
    CHECK(snapshot.count == 1 && snapshot.records[0] == &crowd[77]->core);
    CHECK(nameComparisons >= 1 && nameComparisons <= 8);
    releaseRecord(snapshot.records[0]);
    NotificationSnapshotFree(&snapshot);
    nameComparisons = 0;
    CHECK(NotificationTableMatch(&table, &unknown, (uintptr_t)unknown, NULL, &snapshot));
    CHECK(snapshot.count == 0);
    CHECK(nameComparisons <= 8);
    CHECK(NotificationTableWantsSweep(&table));
    NotificationTableSwept(&table);
    CHECK(!NotificationTableWantsSweep(&table));
    CHECK(table.sweepThreshold == 2 * Crowd);

    /* Many objects that each observe one rare name for themselves and then remove themselves:
       nothing stays behind, and the crowd is untouched. */
    int rare = Crowd + 1;
    char *const lived = malloc(ShortLived);

    for (int i = 0; i < ShortLived; i++) {
        TestRecord *const record = makeRecord(0, 0, 0, i);

        CHECK(NotificationTableInsert(&table, &record->core, &rare, (uintptr_t)rare, &lived[i],
                                      &lived[i]));
        if (i % 2 == 0) {
            NotificationRecord *const removed =
                NotificationTableRemove(&table, &lived[i], NULL, 0, NULL);

            CHECK(removed == &record->core && removed->removedNext == NULL);
            releaseRecord(removed);
        }
    }
    CHECK(table.count == Crowd + ShortLived / 2);
    for (int i = 1; i < ShortLived; i += 2) {
        NotificationRecord *const removed =
            NotificationTableRemove(&table, &lived[i], &rare, (uintptr_t)rare, &lived[i]);

        CHECK(removed != NULL && removed->removedNext == NULL);
        if (removed != NULL)
            releaseRecord(removed);
    }
    free(lived);
    CHECK(table.count == Crowd);
    CHECK(table.names.count == Crowd);
    CHECK(table.identities.count == Crowd);
    /* The tables shrank again with their contents. */
    CHECK(table.identities.slotCount <= 8 * Crowd);

    NotificationRecord *all = NotificationTableRemoveAll(&table);

    while (all != NULL) {
        NotificationRecord *const next = all->removedNext;

        releaseRecord(all);
        all = next;
    }
    NotificationTableDestroy(&table);
    CHECK(liveAllocations == 0 && liveRecords == 0 && nameBalance == 0);
}

/* ---- threads ---- */

static NotificationTable sharedTable;
static pthread_mutex_t tableLock = PTHREAD_MUTEX_INITIALIZER;
static long threadRounds;
static long delivered;
static int sharedName = 1;

static bool sameName(const void *left, const void *right)
{
    return *(const int *)left == *(const int *)right;
}

static const void *keepName(const void *name)
{
    return name;
}

static void leaveName(const void *name)
{
    (void)name;
}

static void *posterThread(void *unused)
{
    long heard = 0;

    (void)unused;
    for (long round = 0; round < threadRounds; round++) {
        NotificationSnapshot snapshot;

        NotificationSnapshotInit(&snapshot);
        pthread_mutex_lock(&tableLock);
        bool const matched =
            NotificationTableMatch(&sharedTable, &sharedName, 1, &objects[round % 2], &snapshot);
        pthread_mutex_unlock(&tableLock);
        if (!matched)
            abort();
        for (size_t i = 0; i < snapshot.count; i++) {
            /* What the center does for each record, with no lock. */
            if (!NotificationRecordIsRemoved(snapshot.records[i]))
                heard += ((TestRecord *)snapshot.records[i])->serial != -1;
            releaseRecord(snapshot.records[i]);
        }
        NotificationSnapshotFree(&snapshot);
    }
    __atomic_fetch_add(&delivered, heard, __ATOMIC_RELAXED);
    return NULL;
}

static void *observerThread(void *argument)
{
    char *const identity = argument;

    for (long round = 0; round < threadRounds; round++) {
        TestRecord *const record = makeRecord(1, (int)(round % 3) - 1, 0, round);

        pthread_mutex_lock(&tableLock);
        bool const inserted = NotificationTableInsert(&sharedTable, &record->core,
                                                      (round % 4 == 0) ? NULL : &sharedName, 1,
                                                      objectKey(record->object), identity);
        pthread_mutex_unlock(&tableLock);
        if (!inserted)
            abort();
        if (round % 5 == 4) {
            pthread_mutex_lock(&tableLock);
            NotificationRecord *removed =
                NotificationTableRemove(&sharedTable, identity, NULL, 0, NULL);
            pthread_mutex_unlock(&tableLock);
            while (removed != NULL) {
                NotificationRecord *const next = removed->removedNext;

                releaseRecord(removed);
                removed = next;
            }
        }
    }
    return NULL;
}

static void threadRun(long rounds)
{
    static const NotificationTableCallbacks plain = {sameName, keepName, leaveName};
    pthread_t threads[5];
    static char threadIdentities[3];

    threadRounds = rounds;
    NotificationTableInit(&sharedTable, &plain);
    for (int i = 0; i < 2; i++)
        pthread_create(&threads[i], NULL, posterThread, NULL);
    for (int i = 0; i < 3; i++)
        pthread_create(&threads[2 + i], NULL, observerThread, &threadIdentities[i]);
    for (int i = 0; i < 5; i++)
        pthread_join(threads[i], NULL);

    NotificationRecord *all = NotificationTableRemoveAll(&sharedTable);

    while (all != NULL) {
        NotificationRecord *const next = all->removedNext;

        releaseRecord(all);
        all = next;
    }
    CHECK(sharedTable.count == 0);
    NotificationTableDestroy(&sharedTable);
    CHECK(liveAllocations == 0);
    CHECK(liveRecords == 0);
    CHECK(delivered >= 0);
}

int main(int argc, char **argv)
{
    long const rounds = (argc > 1) ? atol(argv[1]) : 200000;
    const char *const leg = (argc > 2) ? argv[2] : "all";

    for (int i = 0; i < NameCount; i++)
        nameValues[i] = 100 + i;
    if (strcmp(leg, "threads") == 0) {
        threadRun(rounds);
        printf("foundation_notification_table: threads: %ld checks, %ld failed\n", checks,
               failures);
        return failures != 0;
    }
    for (unsigned long long seed = 1; seed <= 4; seed++) {
        modelRun(seed, rounds / 8, 0);
        /* Three hash values for seven names: chains with unequal names in them. */
        modelRun(seed + 100, rounds / 8, 3);
    }
    memoryRun();
    costRun();
    threadRun(rounds / 20);
    printf("foundation_notification_table: %ld checks, %ld failed\n", checks, failures);
    return failures != 0;
}
