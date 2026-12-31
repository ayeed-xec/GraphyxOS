/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "NSCollectionDifferenceCore.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define GX_NO_INDEX (~(unsigned long)0)
/* Trace snapshots take 8 * (D + 1)^2 bytes; beyond this depth the linear-space search runs. */
#ifndef GX_TRACE_DEPTH
#define GX_TRACE_DEPTH ((unsigned long)1024)
#endif

typedef struct {
    const void *const *other;
    const void *const *receiver;
    GXCollectionEqual equal;
    const void *context;
} DiffEnv;

typedef struct {
    GXCollectionChangeRecord *items;
    unsigned long count;
    unsigned long capacity;
} RecordList;

static bool list_reserve(RecordList *list, unsigned long extra)
{
    if (extra <= list->capacity - list->count)
        return true;
    unsigned long wanted = list->count + extra;
    unsigned long capacity = list->capacity ? list->capacity : 8;
    while (capacity < wanted) {
        if (capacity > ULONG_MAX / 2)
            return false;
        capacity *= 2;
    }
    GXCollectionChangeRecord *items = realloc(list->items, capacity * sizeof(*items));
    if (items == NULL)
        return false;
    list->items = items;
    list->capacity = capacity;
    return true;
}

static bool list_push(RecordList *list, unsigned long index, const void *object)
{
    if (!list_reserve(list, 1))
        return false;
    list->items[list->count].index = index;
    list->items[list->count].associatedIndex = GX_NO_INDEX;
    list->items[list->count].object = object;
    list->count++;
    return true;
}

static bool list_reverse(RecordList *list)
{
    for (unsigned long low = 0, high = list->count; low + 1 < high; low++, high--) {
        GXCollectionChangeRecord swap = list->items[low];
        list->items[low] = list->items[high - 1];
        list->items[high - 1] = swap;
    }
    return true;
}

static bool env_equal(const DiffEnv *env, const void *left, const void *right)
{
    return env->equal(env->context, left, right);
}

/*
 * Greedy Myers search that keeps a snapshot of the furthest-reaching x for
 * every diagonal after each edit distance. Both lists are filled from the end
 * of the path backwards, so they are reversed before returning.
 * Returns 0 when the whole path was found, 1 when the depth limit was reached.
 */
static int myers_trace(const DiffEnv *env, unsigned long otherCount, unsigned long receiverCount,
                       RecordList *removals, RecordList *insertions)
{
    unsigned long maxD = otherCount + receiverCount;
    if (maxD < otherCount)
        return 1;
    unsigned long depth = maxD < GX_TRACE_DEPTH ? maxD : GX_TRACE_DEPTH;
    size_t snapshotCount = (size_t)(depth + 1) * (size_t)(depth + 1);
    if (snapshotCount / (depth + 1) != depth + 1)
        return 1;
    long *trace = malloc(snapshotCount * sizeof(*trace));
    if (trace == NULL)
        return 1;
    size_t diagonalCount = (size_t)(2 * maxD + 3);
    long *v = malloc(diagonalCount * sizeof(*v));
    if (v == NULL) {
        free(trace);
        return 1;
    }
    long offset = (long)maxD + 1;
    memset(v, 0, diagonalCount * sizeof(*v));
    v[offset + 1] = 0;

    unsigned long found = 0;
    bool complete = false;
    for (unsigned long d = 0; d <= depth; d++) {
        long *snapshot = trace + (size_t)d * (size_t)d;
        if (d > 0) {
            for (long k = -(long)(d - 1); k <= (long)(d - 1); k += 2)
                snapshot[k + (long)d] = v[offset + k];
        }
        for (long k = -(long)d; k <= (long)d; k += 2) {
            long x;
            if (k == -(long)d || (k != (long)d && v[offset + k - 1] < v[offset + k + 1]))
                x = v[offset + k + 1];
            else
                x = v[offset + k - 1] + 1;
            long y = x - k;
            while ((unsigned long)x < otherCount && (unsigned long)y < receiverCount &&
                   env_equal(env, env->other[x], env->receiver[y])) {
                x++;
                y++;
            }
            v[offset + k] = x;
            if ((unsigned long)x >= otherCount && (unsigned long)y >= receiverCount) {
                found = d;
                complete = true;
                break;
            }
        }
        if (complete)
            break;
    }

    if (complete) {
        long x = (long)otherCount;
        long y = (long)receiverCount;
        bool ok = true;
        for (unsigned long d = found; d >= 1 && ok; d--) {
            long *snapshot = trace + (size_t)d * (size_t)d;
            long k = x - y;
            long previousK;
            if (k == -(long)d ||
                (k != (long)d && snapshot[k - 1 + (long)d] < snapshot[k + 1 + (long)d]))
                previousK = k + 1;
            else
                previousK = k - 1;
            long previousX = snapshot[previousK + (long)d];
            long previousY = previousX - previousK;
            while (x > previousX && y > previousY) {
                x--;
                y--;
            }
            if (x == previousX) {
                y--;
                ok = list_push(insertions, (unsigned long)y, env->receiver[y]);
            }
            else {
                x--;
                ok = list_push(removals, (unsigned long)x, env->other[x]);
            }
        }
        if (ok) {
            list_reverse(removals);
            list_reverse(insertions);
        }
        free(trace);
        free(v);
        return ok ? 0 : -1;
    }
    free(trace);
    free(v);
    return 1;
}

/*
 * Linear-space Myers search (middle snake): splits the problem at a point on
 * a shortest edit path and recurses on both halves. Used when the trace
 * search would need too much memory. Edits are emitted in ascending order.
 */
static bool linear_diff(const DiffEnv *env, unsigned long a0, unsigned long a1, unsigned long b0,
                        unsigned long b1, RecordList *removals, RecordList *insertions);

static bool emit_all(const DiffEnv *env, unsigned long a0, unsigned long a1, unsigned long b0,
                     unsigned long b1, RecordList *removals, RecordList *insertions)
{
    for (unsigned long i = a0; i < a1; i++) {
        if (!list_push(removals, i, env->other[i]))
            return false;
    }
    for (unsigned long j = b0; j < b1; j++) {
        if (!list_push(insertions, j, env->receiver[j]))
            return false;
    }
    return true;
}

static bool linear_split(const DiffEnv *env, unsigned long a0, unsigned long a1, unsigned long b0,
                         unsigned long b1, RecordList *removals, RecordList *insertions)
{
    unsigned long n = a1 - a0;
    unsigned long m = b1 - b0;
    unsigned long maxD = (n + m + 1) / 2;
    long delta = (long)n - (long)m;
    bool front = (delta & 1) != 0;
    long offset = (long)maxD + 1;
    size_t length = (size_t)(2 * maxD + 3);
    long *forward = malloc(length * sizeof(*forward));
    long *backward = malloc(length * sizeof(*backward));
    bool ok = false;
    if (forward == NULL || backward == NULL)
        goto done;
    for (size_t i = 0; i < length; i++) {
        forward[i] = -1;
        backward[i] = -1;
    }
    forward[offset + 1] = 0;
    backward[offset + 1] = 0;
    long k1start = 0, k1end = 0, k2start = 0, k2end = 0;
    for (long d = 0; d < (long)maxD; d++) {
        for (long k1 = -d + k1start; k1 <= d - k1end; k1 += 2) {
            long k1o = offset + k1;
            long x1;
            if (k1 == -d || (k1 != d && forward[k1o - 1] < forward[k1o + 1]))
                x1 = forward[k1o + 1];
            else
                x1 = forward[k1o - 1] + 1;
            long y1 = x1 - k1;
            while ((unsigned long)x1 < n && (unsigned long)y1 < m &&
                   env_equal(env, env->other[a0 + x1], env->receiver[b0 + y1])) {
                x1++;
                y1++;
            }
            forward[k1o] = x1;
            if ((unsigned long)x1 > n) {
                k1end += 2;
            }
            else if ((unsigned long)y1 > m) {
                k1start += 2;
            }
            else if (front) {
                long k2o = offset + delta - k1;
                if (k2o >= 0 && k2o < (long)length && backward[k2o] != -1) {
                    long x2 = (long)n - backward[k2o];
                    if (x1 >= x2) {
                        ok = linear_diff(env, a0, a0 + (unsigned long)x1, b0,
                                         b0 + (unsigned long)y1, removals, insertions) &&
                             linear_diff(env, a0 + (unsigned long)x1, a1, b0 + (unsigned long)y1,
                                         b1, removals, insertions);
                        goto done;
                    }
                }
            }
        }
        for (long k2 = -d + k2start; k2 <= d - k2end; k2 += 2) {
            long k2o = offset + k2;
            long x2;
            if (k2 == -d || (k2 != d && backward[k2o - 1] < backward[k2o + 1]))
                x2 = backward[k2o + 1];
            else
                x2 = backward[k2o - 1] + 1;
            long y2 = x2 - k2;
            while ((unsigned long)x2 < n && (unsigned long)y2 < m &&
                   env_equal(env, env->other[a1 - 1 - (unsigned long)x2],
                             env->receiver[b1 - 1 - (unsigned long)y2])) {
                x2++;
                y2++;
            }
            backward[k2o] = x2;
            if ((unsigned long)x2 > n) {
                k2end += 2;
            }
            else if ((unsigned long)y2 > m) {
                k2start += 2;
            }
            else if (!front) {
                long k1o = offset + delta - k2;
                if (k1o >= 0 && k1o < (long)length && forward[k1o] != -1) {
                    long x1 = forward[k1o];
                    long y1 = offset + x1 - k1o;
                    long x2f = (long)n - x2;
                    if (x1 >= x2f) {
                        ok = linear_diff(env, a0, a0 + (unsigned long)x1, b0,
                                         b0 + (unsigned long)y1, removals, insertions) &&
                             linear_diff(env, a0 + (unsigned long)x1, a1, b0 + (unsigned long)y1,
                                         b1, removals, insertions);
                        goto done;
                    }
                }
            }
        }
    }
    /* No split point: only possible when the caller's bounds disagree with the data. */
    ok = emit_all(env, a0, a1, b0, b1, removals, insertions);
done:
    free(forward);
    free(backward);
    return ok;
}

static bool linear_diff(const DiffEnv *env, unsigned long a0, unsigned long a1, unsigned long b0,
                        unsigned long b1, RecordList *removals, RecordList *insertions)
{
    while (a0 < a1 && b0 < b1 && env_equal(env, env->other[a0], env->receiver[b0])) {
        a0++;
        b0++;
    }
    while (a0 < a1 && b0 < b1 && env_equal(env, env->other[a1 - 1], env->receiver[b1 - 1])) {
        a1--;
        b1--;
    }
    if (a0 == a1 || b0 == b1)
        return emit_all(env, a0, a1, b0, b1, removals, insertions);
    if (a1 - a0 == 1 && b1 - b0 == 1) {
        /* Both elements differ: one removal and one insertion. */
        return list_push(removals, a0, env->other[a0]) &&
               list_push(insertions, b0, env->receiver[b0]);
    }
    return linear_split(env, a0, a1, b0, b1, removals, insertions);
}

/*
 * Finds the single equal entry of object in list: returns its index, or ULONG_MAX when none or
 * more than one entry is equal. With a hash table only the matching bucket is scanned.
 */
static unsigned long unique_equal(const RecordList *list, const unsigned long *heads,
                                  const unsigned long *next, unsigned long buckets,
                                  unsigned long mask, const void *object, GXCollectionHash hash,
                                  GXCollectionEqual equal, const void *context)
{
    unsigned long found = ULONG_MAX;
    if (heads != NULL) {
        unsigned long h = hash(object);
        for (unsigned long j = heads[h & mask]; j != ULONG_MAX; j = next[j]) {
            if (equal(context, object, list->items[j].object)) {
                if (found != ULONG_MAX)
                    return ULONG_MAX;
                found = j;
            }
        }
        return found;
    }
    for (unsigned long j = 0; j < list->count; j++) {
        if (equal(context, object, list->items[j].object)) {
            if (found != ULONG_MAX)
                return ULONG_MAX;
            found = j;
        }
    }
    (void)buckets;
    return found;
}

/*
 * Pairs a removal with an insertion of an equal object: a move. A move is inferred only when the
 * object is unambiguous on both sides, that is it appears exactly once among the removals and
 * exactly once among the insertions; with duplicates on either side no move is reported.
 */
static bool infer_moves(RecordList *removals, RecordList *insertions, GXCollectionHash hash,
                        GXCollectionEqual equal, const void *context)
{
    unsigned long count = insertions->count;
    if (removals->count == 0 || count == 0)
        return true;
    unsigned long buckets = 16;
    unsigned long *heads = NULL;
    unsigned long *next = NULL;
    if (hash != NULL) {
        while (buckets < count * 2) {
            if (buckets > ULONG_MAX / 2)
                return false;
            buckets *= 2;
        }
        buckets *= 2; /* keep below the load factor even with the removals lookup */
        heads = malloc(buckets * sizeof(*heads));
        next = malloc(count * sizeof(*next));
        if (heads == NULL || next == NULL) {
            free(heads);
            free(next);
            return false;
        }
        for (unsigned long i = 0; i < buckets; i++)
            heads[i] = ULONG_MAX;
        for (unsigned long i = 0; i < count; i++) {
            unsigned long bucket = hash(insertions->items[i].object) & (buckets - 1);
            next[i] = heads[bucket];
            heads[bucket] = i;
        }
    }
    unsigned long mask = buckets - 1;
    bool ok = true;
    for (unsigned long r = 0; r < removals->count && ok; r++) {
        const void *object = removals->items[r].object;
        unsigned long j =
            unique_equal(insertions, heads, next, buckets, mask, object, hash, equal, context);
        if (j == ULONG_MAX)
            continue;
        unsigned long other = unique_equal(removals, NULL, NULL, 0, 0, insertions->items[j].object,
                                           hash, equal, context);
        if (other != ULONG_MAX) {
            removals->items[r].associatedIndex = insertions->items[j].index;
            insertions->items[j].associatedIndex = removals->items[r].index;
        }
    }
    free(heads);
    free(next);
    return ok;
}

bool GXCollectionDifferenceCompute(const void *const *other, unsigned long otherCount,
                                   const void *const *receiver, unsigned long receiverCount,
                                   unsigned long options, GXCollectionEqual equal,
                                   const void *context, GXCollectionHash hash,
                                   GXCollectionDifferenceResult *result)
{
    memset(result, 0, sizeof(*result));
    DiffEnv env = {other, receiver, equal, context};
    RecordList removals = {0};
    RecordList insertions = {0};
    int outcome = myers_trace(&env, otherCount, receiverCount, &removals, &insertions);
    bool ok;
    if (outcome == 0) {
        ok = true;
    }
    else if (outcome < 0) {
        ok = false;
    }
    else {
        removals.count = 0;
        insertions.count = 0;
        ok = linear_diff(&env, 0, otherCount, 0, receiverCount, &removals, &insertions);
    }
    if (ok && (options & GXCollectionDiffInferMoves))
        ok = infer_moves(&removals, &insertions, hash, equal, context);
    if (!ok) {
        free(removals.items);
        free(insertions.items);
        return false;
    }
    if (options & GXCollectionDiffOmitInserted) {
        for (unsigned long i = 0; i < insertions.count; i++)
            insertions.items[i].object = NULL;
    }
    if (options & GXCollectionDiffOmitRemoved) {
        for (unsigned long i = 0; i < removals.count; i++)
            removals.items[i].object = NULL;
    }
    result->removals = removals.items;
    result->removalCount = removals.count;
    result->insertions = insertions.items;
    result->insertionCount = insertions.count;
    return true;
}

void GXCollectionDifferenceFree(GXCollectionDifferenceResult *result)
{
    free(result->removals);
    free(result->insertions);
    memset(result, 0, sizeof(*result));
}
