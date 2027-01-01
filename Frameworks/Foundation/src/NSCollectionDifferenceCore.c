/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The shortest difference of two sequences, after E. W. Myers, "An O(ND) Difference Algorithm
 * and Its Variations", Algorithmica 1 (1986): the greedy search of section 3 with its trace for
 * up to DIFFERENCE_TRACE_DEPTH edits, and the linear space refinement of section 4b beyond.
 *
 * Cost, for N and M elements after the common start: with a hash, N+M hash calls and about as
 * many equality calls (one per element that shares a hash with an earlier one), then
 * O((N'+M') * D') comparisons of numbers, where N' and M' count the elements that have an equal
 * on the other side and D' is the number of edits among those. Without a hash, O((N+M) * D)
 * equality calls. Memory is O(N+M), plus the trace: D'^2 / 2 words, never more than
 * DIFFERENCE_TRACE_DEPTH^2 / 2 (4 MiB).
 */

#include "NSCollectionDifferenceCore.h"

#include "LibSystem.h"
#include <limits.h>
#include <stdint.h>

#define NO_INDEX (~(unsigned long)0)
/* The trace of a search of D edits takes D^2 / 2 words; deeper searches run in linear space. */
#ifndef DIFFERENCE_TRACE_DEPTH
#define DIFFERENCE_TRACE_DEPTH ((unsigned long)1024)
#endif

/*
 * A search over positions 0..n of other and 0..m of receiver. With numbers the positions are
 * those of the elements that have an equal on the other side, and the place arrays give each
 * one's position among all elements; without, the positions are the elements' own.
 */
typedef struct {
    const void *const *other;
    const void *const *receiver;
    CollectionEqual equal;
    const void *context;
    const bool *stop;
    const uint32_t *otherNumbers;
    const uint32_t *receiverNumbers;
    const uint32_t *otherPlaces;
    const uint32_t *receiverPlaces;
    /* One byte per element: set when the element is removed or inserted. */
    unsigned char *removed;
    unsigned char *inserted;
} Search;

static inline bool is_stopped(const Search *search)
{
    return search->stop != NULL && *search->stop;
}

static inline bool same(const Search *search, unsigned long x, unsigned long y)
{
    if (search->otherNumbers != NULL)
        return search->otherNumbers[x] == search->receiverNumbers[y];
    return search->equal(search->context, search->other[x], search->receiver[y]);
}

static inline void mark_removed(const Search *search, unsigned long x)
{
    search->removed[search->otherPlaces != NULL ? search->otherPlaces[x] : x] = 1;
}

static inline void mark_inserted(const Search *search, unsigned long y)
{
    search->inserted[search->receiverPlaces != NULL ? search->receiverPlaces[y] : y] = 1;
}

static void mark_ranges(const Search *search, unsigned long a0, unsigned long a1, unsigned long b0,
                        unsigned long b1)
{
    for (unsigned long x = a0; x < a1; x++)
        mark_removed(search, x);
    for (unsigned long y = b0; y < b1; y++)
        mark_inserted(search, y);
}

/* Search with a trace */

typedef enum { SearchDone, SearchTooDeep, SearchStopped } SearchOutcome;

/* The furthest x of diagonal k in a snapshot taken before round d, which holds the diagonals
   -(d-1), -(d-3), ... d-1 of round d-1 side by side. */
static inline long snapshot_at(const long *snapshot, unsigned long d, long k)
{
    return snapshot[(k + (long)d - 1) / 2];
}

/*
 * Section 3 of the paper: rounds of d = 0, 1, 2... edits, each extending the furthest reaching
 * path of every diagonal. Before round d the d values of round d-1 are appended to the trace,
 * which so grows with the edits that are really needed; the path is read back from it.
 * SearchTooDeep when the depth limit or the memory for the trace ends first.
 */
static SearchOutcome trace_search(const Search *search, unsigned long n, unsigned long m)
{
    const unsigned long total = n + m;
    const unsigned long depth = total < DIFFERENCE_TRACE_DEPTH ? total : DIFFERENCE_TRACE_DEPTH;
    const long offset = (long)depth + 1;
    const size_t most = (size_t)depth * (depth + 1) / 2;
    SearchOutcome outcome = SearchTooDeep;
    long *trace = NULL;
    size_t capacity = 0;
    unsigned long found = 0;
    long *const v = calloc(2 * (size_t)depth + 3, sizeof(*v));

    if (v == NULL)
        return SearchTooDeep;
    for (unsigned long d = 0; d <= depth; d++) {
        if (is_stopped(search)) {
            outcome = SearchStopped;
            goto done;
        }
        if (d > 0) {
            const size_t start = (size_t)d * (d - 1) / 2;
            size_t at = start;

            if (start + d > capacity) {
                size_t wanted = capacity * 2 > start + d ? capacity * 2 : start + d;
                long *grown;

                if (wanted < 64)
                    wanted = 64;
                /* Never more than the last round needs. */
                if (wanted > most)
                    wanted = most;
                grown = realloc(trace, wanted * sizeof(*trace));
                if (grown == NULL)
                    goto done;
                trace = grown;
                capacity = wanted;
            }
            for (long k = -(long)(d - 1); k <= (long)(d - 1); k += 2)
                trace[at++] = v[offset + k];
        }
        for (long k = -(long)d; k <= (long)d; k += 2) {
            long x;
            if (k == -(long)d || (k != (long)d && v[offset + k - 1] < v[offset + k + 1]))
                x = v[offset + k + 1];
            else
                x = v[offset + k - 1] + 1;
            long y = x - k;
            while ((unsigned long)x < n && (unsigned long)y < m &&
                   same(search, (unsigned long)x, (unsigned long)y)) {
                x++;
                y++;
            }
            v[offset + k] = x;
            if ((unsigned long)x >= n && (unsigned long)y >= m) {
                found = d;
                outcome = SearchDone;
                break;
            }
        }
        if (outcome == SearchDone)
            break;
    }
    if (outcome == SearchDone) {
        long x = (long)n;
        long y = (long)m;

        for (unsigned long d = found; d >= 1; d--) {
            const long *const snapshot = trace + (size_t)d * (d - 1) / 2;
            const long k = x - y;
            const bool down =
                k == -(long)d ||
                (k != (long)d && snapshot_at(snapshot, d, k - 1) < snapshot_at(snapshot, d, k + 1));
            const long previousK = down ? k + 1 : k - 1;
            const long previousX = snapshot_at(snapshot, d, previousK);
            const long previousY = previousX - previousK;

            while (x > previousX && y > previousY) {
                x--;
                y--;
            }
            if (down) {
                y--;
                mark_inserted(search, (unsigned long)y);
            }
            else {
                x--;
                mark_removed(search, (unsigned long)x);
            }
        }
    }
done:
    free(trace);
    free(v);
    return outcome;
}

/* Search in linear space */

#define UNREACHED_FORWARD (-1L)
#define UNREACHED_BACKWARD LONG_MAX

/*
 * The two rows of furthest points of section 4b, for the whole recursion: forward[k] is the
 * largest x reached on diagonal k from the top left corner, backward[k - delta] the smallest x
 * reached on diagonal k from the bottom right corner. Both are indexed from `center`.
 */
typedef struct {
    long *forward;
    long *backward;
} Frontiers;

typedef struct {
    long startX, startY;
    long endX, endY;
} Snake;

/*
 * Section 4b: forward and backward searches of d = 0, 1, 2... edits each, until a forward and a
 * backward path meet on one diagonal; the run of equal elements where they meet is the middle
 * of a shortest path. Returns the number of edits of that path, and -1 when no meeting was found
 * within the bound of the paper, which only a stop or an equality that changes its answers
 * brings about.
 *
 * A diagonal outside the rectangle is never entered, and a point is taken only from a neighbour
 * that can really step to it, so every stored x is a point of the rectangle. The entries a
 * round reads one step beyond the previous round are reset as the rounds go, which keeps the
 * cost of a small problem free of the size of the rows.
 */
static long middle_snake(const Search *search, const Frontiers *frontiers, unsigned long a0,
                         unsigned long n, unsigned long b0, unsigned long m, Snake *snake)
{
    const long N = (long)n, M = (long)m;
    const long delta = N - M;
    const bool odd = (delta & 1) != 0;
    const long bound = (N + M + 1) / 2;
    long *const forward = frontiers->forward;
    long *const backward = frontiers->backward;

    for (long d = 0; d <= bound; d++) {
        if (is_stopped(search))
            return -1;
        forward[d + 1] = forward[-(d + 1)] = UNREACHED_FORWARD;
        backward[d + 1] = backward[-(d + 1)] = UNREACHED_BACKWARD;

        for (long k = -d; k <= d; k += 2) {
            long x = d == 0 ? 0 : UNREACHED_FORWARD;

            if (k < -M || k > N)
                continue;
            if (d > 0) {
                const long left = forward[k - 1];
                const long above = forward[k + 1];

                /* One to the right from the diagonal below, or one down from the one above. */
                if (left != UNREACHED_FORWARD && left < N)
                    x = left + 1;
                if (above != UNREACHED_FORWARD && above - (k + 1) < M && above > x)
                    x = above;
            }
            if (x == UNREACHED_FORWARD) {
                forward[k] = UNREACHED_FORWARD;
                continue;
            }
            const long fromX = x;
            long y = x - k;
            while (x < N && y < M && same(search, a0 + (unsigned long)x, b0 + (unsigned long)y)) {
                x++;
                y++;
            }
            forward[k] = x;
            /* An odd delta: a forward path of d edits can only meet a backward one of d-1. */
            if (odd && k - delta >= -(d - 1) && k - delta <= d - 1 &&
                backward[k - delta] != UNREACHED_BACKWARD && x >= backward[k - delta]) {
                snake->startX = fromX;
                snake->startY = fromX - k;
                snake->endX = x;
                snake->endY = y;
                return 2 * d - 1;
            }
        }

        for (long j = -d; j <= d; j += 2) {
            const long k = j + delta;
            long x = d == 0 ? N : UNREACHED_BACKWARD;

            if (k < -M || k > N)
                continue;
            if (d > 0) {
                const long right = backward[j + 1];
                const long below = backward[j - 1];

                /* One to the left from the diagonal above, or one up from the one below. */
                if (right != UNREACHED_BACKWARD && right > 0)
                    x = right - 1;
                if (below != UNREACHED_BACKWARD && below - (k - 1) > 0 && below < x)
                    x = below;
            }
            if (x == UNREACHED_BACKWARD) {
                backward[j] = UNREACHED_BACKWARD;
                continue;
            }
            const long fromX = x;
            long y = x - k;
            while (x > 0 && y > 0 &&
                   same(search, a0 + (unsigned long)x - 1, b0 + (unsigned long)y - 1)) {
                x--;
                y--;
            }
            backward[j] = x;
            /* An even delta: the two paths that meet have d edits each. */
            if (!odd && k >= -d && k <= d && forward[k] != UNREACHED_FORWARD && forward[k] >= x) {
                snake->startX = x;
                snake->startY = y;
                snake->endX = fromX;
                snake->endY = fromX - k;
                return 2 * d;
            }
        }
    }
    return -1;
}

/*
 * The divide and conquer of section 4b over other[a0..a1) and receiver[b0..b1): the part before
 * the middle snake and the part after it are smaller problems with half of the edits each, so
 * the depth of the recursion is the logarithm of the edits. False when the search was stopped.
 */
static bool linear_search(const Search *search, const Frontiers *frontiers, unsigned long a0,
                          unsigned long a1, unsigned long b0, unsigned long b1)
{
    const unsigned long n = a1 - a0;
    const unsigned long m = b1 - b0;
    Snake snake;
    long edits;

    if (n == 0 || m == 0) {
        mark_ranges(search, a0, a1, b0, b1);
        return true;
    }
    edits = middle_snake(search, frontiers, a0, n, b0, m, &snake);
    if (is_stopped(search))
        return false;
    if (edits < 0) {
        /* The equality test changed its answers during the search. Replacing everything is
           still a difference of the two ranges. */
        mark_ranges(search, a0, a1, b0, b1);
        return true;
    }
    if (edits == 0)
        return true;
    if (edits == 1) {
        /* One range is the other with one more element: it is where they first differ. */
        const unsigned long shorter = n < m ? n : m;
        unsigned long i = 0;

        while (i < shorter && same(search, a0 + i, b0 + i))
            i++;
        if (n > m)
            mark_removed(search, a0 + i);
        else
            mark_inserted(search, b0 + i);
        return true;
    }
    /* With two edits or more each side of the snake has at least one, so both are smaller. */
    return linear_search(search, frontiers, a0, a0 + (unsigned long)snake.startX, b0,
                         b0 + (unsigned long)snake.startY) &&
           linear_search(search, frontiers, a0 + (unsigned long)snake.endX, a1,
                         b0 + (unsigned long)snake.endY, b1);
}

static CollectionDifferenceStatus search_all(const Search *search, unsigned long n, unsigned long m)
{
    SearchOutcome outcome;
    Frontiers frontiers;
    size_t center, length;
    long *rows;
    bool finished;

    if (n == 0 || m == 0) {
        mark_ranges(search, 0, n, 0, m);
        return CollectionDifferenceDone;
    }
    outcome = trace_search(search, n, m);
    if (outcome == SearchDone)
        return CollectionDifferenceDone;
    if (outcome == SearchStopped)
        return CollectionDifferenceStopped;

    /* The rounds go up to (n+m+1)/2 edits and read one diagonal further. */
    center = (size_t)((n + m + 1) / 2) + 1;
    length = 2 * center + 1;
    rows = malloc(2 * length * sizeof(*rows));
    if (rows == NULL)
        return CollectionDifferenceNoMemory;
    frontiers.forward = rows + center;
    frontiers.backward = rows + length + center;
    finished = linear_search(search, &frontiers, 0, n, 0, m);
    free(rows);
    return finished ? CollectionDifferenceDone : CollectionDifferenceStopped;
}

/* Numbers for equal elements */

/*
 * Every element gets the number of its class of equal elements. The table is open addressing
 * over the hash; the equality test is only asked of a class whose hash is the same.
 */
typedef struct {
    uint32_t *numbers; /* of other[0..n), then of receiver[0..m) */
    uint32_t count;
    uint32_t otherCount;       /* the classes below this have an element in other */
    unsigned char *inReceiver; /* by class */
} Classes;

static void free_classes(Classes *classes)
{
    free(classes->numbers);
    free(classes->inReceiver);
    classes->numbers = NULL;
    classes->inReceiver = NULL;
}

/* Hashes of objects are often small numbers or addresses; the table index needs all bits. */
static inline uint64_t spread(unsigned long hash)
{
    uint64_t bits = (uint64_t)hash;

    bits ^= bits >> 29;
    bits *= UINT64_C(0x9e3779b97f4a7c15);
    bits ^= bits >> 32;
    return bits;
}

static CollectionDifferenceStatus number_elements(const Search *search, unsigned long n,
                                                  unsigned long m, CollectionHash hash,
                                                  Classes *classes)
{
    const unsigned long total = n + m;
    CollectionDifferenceStatus status = CollectionDifferenceDone;
    uint64_t slots = 16;
    uint32_t *table, *first;
    unsigned long *hashes;

    while (slots < 2 * (uint64_t)total)
        slots *= 2;
    if (slots > SIZE_MAX / sizeof(*table))
        return CollectionDifferenceNoMemory;
    table = calloc((size_t)slots, sizeof(*table)); /* number + 1, or 0 for a free slot */
    first = malloc(total * sizeof(*first));        /* where the first element of a class is */
    hashes = malloc(total * sizeof(*hashes));
    classes->numbers = malloc(total * sizeof(*classes->numbers));
    classes->inReceiver = calloc(total, 1);
    classes->count = 0;
    classes->otherCount = 0;
    if (table == NULL || first == NULL || hashes == NULL || classes->numbers == NULL ||
        classes->inReceiver == NULL) {
        status = CollectionDifferenceNoMemory;
        goto done;
    }
    for (unsigned long place = 0; place < total; place++) {
        const void *const object = place < n ? search->other[place] : search->receiver[place - n];
        const unsigned long objectHash = hash(search->context, object);
        uint64_t slot = spread(objectHash) & (slots - 1);
        uint32_t number;

        if (place == n)
            classes->otherCount = classes->count;
        for (;;) {
            if (is_stopped(search)) {
                status = CollectionDifferenceStopped;
                goto done;
            }
            if (table[slot] == 0) {
                number = classes->count++;
                table[slot] = number + 1;
                first[number] = (uint32_t)place;
                hashes[number] = objectHash;
                break;
            }
            number = table[slot] - 1;
            if (hashes[number] == objectHash) {
                const void *const known = first[number] < n ? search->other[first[number]]
                                                            : search->receiver[first[number] - n];

                if (search->equal(search->context, known, object)) {
                    if (is_stopped(search)) {
                        status = CollectionDifferenceStopped;
                        goto done;
                    }
                    break;
                }
            }
            slot = (slot + 1) & (slots - 1);
        }
        classes->numbers[place] = number;
        if (place >= n)
            classes->inReceiver[number] = 1;
    }
done:
    free(table);
    free(first);
    free(hashes);
    if (status != CollectionDifferenceDone)
        free_classes(classes);
    return status;
}

/*
 * The search with numbers. An element whose class has no element on the other side cannot be
 * kept by any difference, so it is marked at once and the search runs on the others only.
 */
static CollectionDifferenceStatus search_numbered(Search *search, unsigned long n, unsigned long m,
                                                  const Classes *classes)
{
    const unsigned long total = n + m;
    CollectionDifferenceStatus status;
    unsigned long kept = 0, keptOther;
    uint32_t *const numbers = malloc(total * sizeof(*numbers));
    uint32_t *const places = malloc(total * sizeof(*places));

    if (numbers == NULL || places == NULL) {
        free(numbers);
        free(places);
        return CollectionDifferenceNoMemory;
    }
    for (unsigned long i = 0; i < n; i++) {
        if (classes->inReceiver[classes->numbers[i]]) {
            numbers[kept] = classes->numbers[i];
            places[kept++] = (uint32_t)i;
        }
        else {
            search->removed[i] = 1;
        }
    }
    keptOther = kept;
    for (unsigned long j = 0; j < m; j++) {
        if (classes->numbers[n + j] < classes->otherCount) {
            numbers[kept] = classes->numbers[n + j];
            places[kept++] = (uint32_t)j;
        }
        else {
            search->inserted[j] = 1;
        }
    }
    search->otherNumbers = numbers;
    search->receiverNumbers = numbers + keptOther;
    search->otherPlaces = places;
    search->receiverPlaces = places + keptOther;
    status = search_all(search, keptOther, kept - keptOther);
    search->otherNumbers = search->receiverNumbers = NULL;
    search->otherPlaces = search->receiverPlaces = NULL;
    free(numbers);
    free(places);
    return status;
}

/* Result */

/* The marked elements as records, ascending. False when out of memory. */
static bool records_of_marks(const unsigned char *marks, unsigned long count,
                             const void *const *objects, unsigned long firstIndex,
                             CollectionChangeRecord **records, unsigned long *recordCount)
{
    unsigned long marked = 0, at = 0;
    size_t size;

    *records = NULL;
    *recordCount = 0;
    for (unsigned long i = 0; i < count; i++)
        marked += marks[i];
    if (marked == 0)
        return true;
    if (__builtin_mul_overflow((size_t)marked, sizeof(**records), &size))
        return false;
    *records = malloc(size);
    if (*records == NULL)
        return false;
    for (unsigned long i = 0; i < count; i++) {
        if (!marks[i])
            continue;
        (*records)[at].index = firstIndex + i;
        (*records)[at].associatedIndex = NO_INDEX;
        (*records)[at].object = objects[i];
        at++;
    }
    *recordCount = marked;
    return true;
}

#define NO_RECORD UINT32_MAX
#define MANY_RECORDS (UINT32_MAX - 1)

/*
 * A move joins a removal and an insertion of equal objects. It is inferred only when the class
 * is removed exactly once and inserted exactly once. One pass over the changes, with the record
 * of each class kept by its number. False when out of memory.
 */
static bool infer_moves(CollectionDifferenceResult *result, const Classes *classes, unsigned long n,
                        unsigned long firstIndex)
{
    uint32_t *removalOf, *insertionOf;

    if (result->removalCount == 0 || result->insertionCount == 0)
        return true;
    removalOf = malloc(2 * (size_t)classes->count * sizeof(*removalOf));
    if (removalOf == NULL)
        return false;
    insertionOf = removalOf + classes->count;
    for (uint32_t i = 0; i < classes->count; i++)
        removalOf[i] = insertionOf[i] = NO_RECORD;
    for (unsigned long r = 0; r < result->removalCount; r++) {
        const uint32_t number = classes->numbers[result->removals[r].index - firstIndex];

        removalOf[number] = removalOf[number] == NO_RECORD ? (uint32_t)r : MANY_RECORDS;
    }
    for (unsigned long i = 0; i < result->insertionCount; i++) {
        const uint32_t number = classes->numbers[n + (result->insertions[i].index - firstIndex)];

        insertionOf[number] = insertionOf[number] == NO_RECORD ? (uint32_t)i : MANY_RECORDS;
    }
    for (unsigned long r = 0; r < result->removalCount; r++) {
        const uint32_t number = classes->numbers[result->removals[r].index - firstIndex];
        const uint32_t i = insertionOf[number];

        if (removalOf[number] == MANY_RECORDS || i == NO_RECORD || i == MANY_RECORDS)
            continue;
        result->removals[r].associatedIndex = result->insertions[i].index;
        result->insertions[i].associatedIndex = result->removals[r].index;
    }
    free(removalOf);
    return true;
}

CollectionDifferenceStatus CollectionDifferenceCompute(
    const void *const *other, unsigned long otherCount, const void *const *receiver,
    unsigned long receiverCount, unsigned long options, CollectionEqual equal, CollectionHash hash,
    const void *context, const bool *stop, CollectionDifferenceResult *result)
{
    CollectionDifferenceStatus status;
    Classes classes = {NULL, 0, 0, NULL};
    Search search = {NULL, NULL, equal, context, stop, NULL, NULL, NULL, NULL, NULL, NULL};
    unsigned long start = 0, n, m;

    memset(result, 0, sizeof(*result));
    if ((options & CollectionDiffInferMoves) && hash == NULL)
        return CollectionDifferenceInvalid;
    /* Positions and their sums are kept in a long. */
    if (otherCount > LONG_MAX / 4 || receiverCount > LONG_MAX / 4)
        return CollectionDifferenceNoMemory;

    /* The greedy search begins with the common start, so leaving it out changes no answer. */
    while (start < otherCount && start < receiverCount &&
           equal(context, other[start], receiver[start]))
        start++;
    if (is_stopped(&search))
        return CollectionDifferenceStopped;
    n = otherCount - start;
    m = receiverCount - start;
    if (n == 0 && m == 0)
        return CollectionDifferenceDone;
    search.other = other + start;
    search.receiver = receiver + start;
    search.removed = calloc(n + 1, 1);
    search.inserted = calloc(m + 1, 1);
    if (search.removed == NULL || search.inserted == NULL) {
        status = CollectionDifferenceNoMemory;
        goto done;
    }

    if (hash != NULL && n > 0 && m > 0) {
        /* Classes and places are 32-bit numbers. */
        if (n + m >= UINT32_MAX - 1) {
            status = CollectionDifferenceNoMemory;
            goto done;
        }
        status = number_elements(&search, n, m, hash, &classes);
        if (status == CollectionDifferenceDone)
            status = search_numbered(&search, n, m, &classes);
    }
    else {
        status = search_all(&search, n, m);
    }
    /* A search can end in the round in which a callback gave up; its marks mean nothing then. */
    if (status == CollectionDifferenceDone && is_stopped(&search))
        status = CollectionDifferenceStopped;
    if (status != CollectionDifferenceDone)
        goto done;

    if (!records_of_marks(search.removed, n, search.other, start, &result->removals,
                          &result->removalCount) ||
        !records_of_marks(search.inserted, m, search.receiver, start, &result->insertions,
                          &result->insertionCount) ||
        ((options & CollectionDiffInferMoves) && classes.numbers != NULL &&
         !infer_moves(result, &classes, n, start))) {
        status = CollectionDifferenceNoMemory;
        goto done;
    }
    if (options & CollectionDiffOmitInserted) {
        for (unsigned long i = 0; i < result->insertionCount; i++)
            result->insertions[i].object = NULL;
    }
    if (options & CollectionDiffOmitRemoved) {
        for (unsigned long i = 0; i < result->removalCount; i++)
            result->removals[i].object = NULL;
    }
done:
    free_classes(&classes);
    free(search.removed);
    free(search.inserted);
    if (status != CollectionDifferenceDone)
        CollectionDifferenceFree(result);
    return status;
}

void CollectionDifferenceFree(CollectionDifferenceResult *result)
{
    free(result->removals);
    free(result->insertions);
    memset(result, 0, sizeof(*result));
}
