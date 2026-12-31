/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The variables of a domain and the environment of a job. A domain has at most
 * 512 variables, so finding one is a scan. A merge has more, and names that a
 * user picks: it sorts, which no choice of names makes slow, as it would a hash.
 */

#include "environment.h"

#include "launchd.h"

#include <errno.h>
#include <string.h>

/* ---- a domain's variables ---- */

/* The index of the variable, or count. A name with '=' in it is nobody's. */
static size_t find(const struct environment *env, const char *name)
{
    size_t length = strlen(name);
    size_t i;

    if (length == 0 || strchr(name, '=') != NULL) {
        return env->count;
    }
    for (i = 0; i < env->count; i++) {
        if (strncmp(env->entries[i], name, length) == 0 && env->entries[i][length] == '=') {
            break;
        }
    }
    return i;
}

int environment_set(struct environment *env, const struct alloc *mem, const char *name,
                    const char *value)
{
    size_t name_length = strlen(name);
    size_t value_length = strlen(value);
    size_t index;
    size_t size;
    size_t others;
    char *entry;

    if (name_length == 0 || strchr(name, '=') != NULL) {
        return EINVAL;
    }
    if (name_length > ENVIRONMENT_TOTAL_MAX || value_length > ENVIRONMENT_TOTAL_MAX) {
        return E2BIG;
    }
    size = name_length + value_length + 2;
    if (size - 1 > JOBWIRE_MAX_STRING) {
        return E2BIG; /* no job of the domain could start with it */
    }
    index = find(env, name);
    others = env->bytes;
    if (index < env->count) {
        others -= strlen(env->entries[index]) + 1;
    }
    else if (env->count >= ENVIRONMENT_VARIABLES_MAX) {
        return E2BIG;
    }
    if (size > ENVIRONMENT_TOTAL_MAX - others) {
        return E2BIG;
    }

    entry = mem->alloc(mem->ctx, size);
    if (entry == NULL) {
        return ENOMEM;
    }
    memcpy(entry, name, name_length);
    entry[name_length] = '=';
    memcpy(entry + name_length + 1, value, value_length + 1);

    if (env->entries == NULL) {
        /* All of it at once: 4 KB, and only for a domain that has a variable. */
        env->entries =
            mem->alloc(mem->ctx, (ENVIRONMENT_VARIABLES_MAX + 1) * sizeof(*env->entries));
        if (env->entries == NULL) {
            mem->free(mem->ctx, entry);
            return ENOMEM;
        }
    }
    if (index < env->count) {
        /* Last, because name or value can point into it. */
        mem->free(mem->ctx, env->entries[index]);
    }
    else {
        env->count++;
        env->entries[env->count] = NULL;
    }
    env->entries[index] = entry;
    env->bytes = others + size;
    return 0;
}

int environment_unset(struct environment *env, const struct alloc *mem, const char *name)
{
    size_t index = find(env, name);

    if (index == env->count) {
        return ENOENT;
    }
    if (env->count == 1) {
        environment_free(env, mem);
        return 0;
    }
    env->bytes -= strlen(env->entries[index]) + 1;
    mem->free(mem->ctx, env->entries[index]);
    /* With the NULL at the end. */
    memmove(&env->entries[index], &env->entries[index + 1],
            (env->count - index) * sizeof(*env->entries));
    env->count--;
    return 0;
}

const char *environment_get(const struct environment *env, const char *name)
{
    size_t index = find(env, name);

    return index < env->count ? env->entries[index] + strlen(name) + 1 : NULL;
}

void environment_free(struct environment *env, const struct alloc *mem)
{
    for (size_t i = 0; i < env->count; i++) {
        mem->free(mem->ctx, env->entries[i]);
    }
    if (env->entries != NULL) {
        mem->free(mem->ctx, env->entries);
    }
    memset(env, 0, sizeof(*env));
}

/* ---- the room in a request ---- */

/* What a definition can have in one string has to fit in one of a request. */
_Static_assert(MAX_STRING <= JOBWIRE_MAX_STRING, "a string of a definition");

static size_t string_bytes(const char *text)
{
    return text != NULL ? strlen(text) + JOBWIRE_STRING_BYTES : 0;
}

bool environment_leaves_room(const struct definition *def)
{
    const char *const single[] = {
        def->program,    def->working_directory, def->root_directory, def->user_name,
        def->stdin_path, def->stdout_path,       def->stderr_path,    def->bundle_path,
    };
    size_t bytes = 0;

    for (size_t i = 0; i < sizeof(single) / sizeof(single[0]); i++) {
        bytes += string_bytes(single[i]);
    }
    for (size_t i = 0; i < def->nargv; i++) {
        bytes += string_bytes(def->argv[i]);
    }
    for (size_t i = 0; i < def->nenvp; i++) {
        bytes += string_bytes(def->envp[i]);
    }
    return bytes <= JOBWIRE_DEFINITION_BYTES;
}

/* ---- the environment of a job ---- */

struct item {
    const char *entry;
    size_t name_length;
    size_t place; /* in the order they were given */
};

static bool same_name(const struct item *a, const struct item *b)
{
    return a->name_length == b->name_length && memcmp(a->entry, b->entry, a->name_length) == 0;
}

/* By name, and equal names in the order they were given. */
static bool before(const struct item *a, const struct item *b)
{
    size_t shorter = a->name_length < b->name_length ? a->name_length : b->name_length;
    int order = memcmp(a->entry, b->entry, shorter);

    if (order != 0) {
        return order < 0;
    }
    if (a->name_length != b->name_length) {
        return a->name_length < b->name_length;
    }
    return a->place < b->place;
}

static void sift_down(struct item *items, size_t at, size_t count)
{
    struct item moving = items[at];

    while (at < count / 2) {
        size_t child = 2 * at + 1;

        if (child + 1 < count && before(&items[child], &items[child + 1])) {
            child++;
        }
        if (!before(&moving, &items[child])) {
            break;
        }
        items[at] = items[child];
        at = child;
    }
    items[at] = moving;
}

/* A heap sort: no recursion, no memory and no slow input, which qsort(3) does not promise. */
static void sort(struct item *items, size_t count)
{
    for (size_t i = count / 2; i-- > 0;) {
        sift_down(items, i, count);
    }
    for (size_t end = count; end-- > 1;) {
        struct item last = items[end];

        items[end] = items[0];
        items[0] = last;
        sift_down(items, 0, end);
    }
}

static size_t count_of(const char *const *entries)
{
    size_t count = 0;

    while (entries != NULL && entries[count] != NULL) {
        count++;
    }
    return count;
}

/* Takes what is "NAME=value"; the rest is no variable. */
static size_t collect(struct item *items, size_t at, const char *const *entries, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const char *equals = strchr(entries[i], '=');

        if (equals != NULL && equals != entries[i]) {
            items[at].entry = entries[i];
            items[at].name_length = (size_t)(equals - entries[i]);
            items[at].place = at;
            at++;
        }
    }
    return at;
}

/* Copies the chosen entries, those that are not NULL, into one block. */
static int copy_block(const struct alloc *mem, const char *const *chosen, size_t count,
                      char ***merged)
{
    size_t kept = 0;
    size_t size = sizeof(char *);
    char **block;
    char *bytes;

    for (size_t i = 0; i < count; i++) {
        if (chosen[i] != NULL &&
            __builtin_add_overflow(size, strlen(chosen[i]) + 1 + sizeof(char *), &size)) {
            return E2BIG;
        }
        kept += chosen[i] != NULL;
    }
    block = mem->alloc(mem->ctx, size);
    if (block == NULL) {
        return ENOMEM;
    }
    bytes = (char *)(block + kept + 1);
    kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (chosen[i] != NULL) {
            size_t length = strlen(chosen[i]) + 1;

            memcpy(bytes, chosen[i], length);
            block[kept++] = bytes;
            bytes += length;
        }
    }
    block[kept] = NULL;
    *merged = block;
    return 0;
}

int environment_merge(const struct alloc *mem, const char *const *base,
                      const struct environment *const *domains, size_t ndomains,
                      const char *const *own, char ***merged)
{
    size_t nbase = count_of(base);
    size_t nown = count_of(own);
    size_t total = nbase;
    struct item *items;
    const char **chosen;
    size_t size;
    size_t count;
    size_t base_end;
    int error;

    for (size_t i = 0; i < ndomains; i++) {
        if (__builtin_add_overflow(total, domains[i]->count, &total)) {
            return E2BIG;
        }
    }
    if (__builtin_add_overflow(total, nown, &total) ||
        __builtin_mul_overflow(total, sizeof(*items) + sizeof(*chosen), &size)) {
        return E2BIG;
    }
    if (total == 0) {
        return copy_block(mem, NULL, 0, merged);
    }
    items = mem->alloc(mem->ctx, size);
    if (items == NULL) {
        return ENOMEM;
    }
    chosen = (const char **)(items + total);
    memset(chosen, 0, total * sizeof(*chosen));

    base_end = collect(items, 0, base, nbase);
    count = base_end;
    for (size_t i = 0; i < ndomains; i++) {
        count = collect(items, count, (const char *const *)domains[i]->entries, domains[i]->count);
    }
    count = collect(items, count, own, nown);
    sort(items, count);

    /* A variable has the place where its name came first and the value that came last. */
    for (size_t first = 0, last; first < count; first = last + 1) {
        for (last = first; last + 1 < count && same_name(&items[first], &items[last + 1]);) {
            last++;
        }
        /* Of two in the base the first counts, as for getenv(3) (platform.h). */
        chosen[items[first].place] =
            items[last].place < base_end ? items[first].entry : items[last].entry;
    }
    error = copy_block(mem, chosen, count, merged);
    mem->free(mem->ctx, items);
    return error;
}
