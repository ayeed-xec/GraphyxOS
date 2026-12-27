/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The entries of a directory: found by name, and listed in the order they came. */

#include "tmpfs_core.h"

/* It uses types that it does not define. */
#include <sys/unicode.h>

/*
 * By hash. Names of the same hash are told apart by their cookies, so that the tree has an order
 * for them, and a search looks at each in turn.
 */
static int name_order(const struct tmpfs_entry *a, const struct tmpfs_entry *b)
{
    if (a->hash != b->hash)
        return a->hash < b->hash ? -1 : 1;
    return a->cookie < b->cookie ? -1 : a->cookie > b->cookie;
}

static int cookie_order(const struct tmpfs_entry *a, const struct tmpfs_entry *b)
{
    return a->cookie < b->cookie ? -1 : a->cookie > b->cookie;
}

RB_PROTOTYPE_SC(static __attribute__((unused)), tmpfs_names, tmpfs_entry, by_name, name_order);
RB_GENERATE(tmpfs_names, tmpfs_entry, by_name, name_order)
RB_PROTOTYPE_SC(static __attribute__((unused)), tmpfs_cookies, tmpfs_entry, by_cookie,
                cookie_order);
RB_GENERATE(tmpfs_cookies, tmpfs_entry, by_cookie, cookie_order)

void tmpfs_directory_init(struct tmpfs_directory *directory)
{
    RB_INIT(&directory->names);
    RB_INIT(&directory->cookies);
    directory->next_cookie = TMPFS_FIRST_COOKIE;
    directory->count = 0;
}

static void hash_part(void *part, size_t length, void *context)
{
    const uint8_t *at = part;
    uint64_t hash = *(uint64_t *)context;

    for (size_t i = 0; i < length; i++)
        hash = (hash ^ at[i]) * 0x100000001b3ull;
    *(uint64_t *)context = hash;
}

int tmpfs_name_hash(const struct tmpfs_naming *naming, const char *name, size_t length,
                    uint64_t *hash)
{
    uint64_t h = naming->seed;
    const int error =
        utf8_normalizeOptCaseFoldAndHash(name, length, naming->case_sensitive, hash_part, &h);

    if (error != 0)
        return EILSEQ;
    h ^= h >> 32;
    *hash = h * 0x9e3779b97f4a7c15ull;
    return 0;
}

struct tmpfs_entry *tmpfs_directory_find(struct tmpfs_directory *directory,
                                         const struct tmpfs_naming *naming, uint64_t hash,
                                         const char *name, size_t length)
{
    struct tmpfs_entry *at = RB_ROOT(&directory->names);
    struct tmpfs_entry *found = NULL;

    while (at != NULL) {
        if (at->hash < hash) {
            at = RB_RIGHT(at, by_name);
        }
        else {
            found = at;
            at = RB_LEFT(at, by_name);
        }
    }
    for (; found != NULL && found->hash == hash; found = RB_NEXT(tmpfs_names, , found)) {
        bool equal = false;

        if (found->length == length && memcmp(found->name, name, length) == 0)
            return found;
        if (utf8_normalizeOptCaseFoldAndCompare(found->name, found->length, name, length,
                                                naming->case_sensitive, &equal) == 0 &&
            equal)
            return found;
    }
    return NULL;
}

void tmpfs_directory_insert(struct tmpfs_directory *directory, struct tmpfs_entry *entry)
{
    entry->cookie = directory->next_cookie++;
    RB_INSERT(tmpfs_names, &directory->names, entry);
    RB_INSERT(tmpfs_cookies, &directory->cookies, entry);
    directory->count++;
}

void tmpfs_directory_remove(struct tmpfs_directory *directory, struct tmpfs_entry *entry)
{
    RB_REMOVE(tmpfs_names, &directory->names, entry);
    RB_REMOVE(tmpfs_cookies, &directory->cookies, entry);
    directory->count--;
}

struct tmpfs_entry *tmpfs_directory_at(struct tmpfs_directory *directory, uint64_t cookie)
{
    struct tmpfs_entry *at = RB_ROOT(&directory->cookies);
    struct tmpfs_entry *found = NULL;

    while (at != NULL) {
        if (at->cookie < cookie) {
            at = RB_RIGHT(at, by_cookie);
        }
        else {
            found = at;
            at = RB_LEFT(at, by_cookie);
        }
    }
    return found;
}

struct tmpfs_entry *tmpfs_directory_next(struct tmpfs_entry *entry)
{
    return RB_NEXT(tmpfs_cookies, , entry);
}

static uint64_t entry_charge(size_t length)
{
    return sizeof(struct tmpfs_entry) + length + 1;
}

struct tmpfs_entry *tmpfs_entry_new(struct tmpfs_space *space, const char *name, size_t length,
                                    uint64_t hash)
{
    struct tmpfs_entry *entry;

    if (!tmpfs_space_take(space, entry_charge(length)))
        return NULL;
    entry = tmpfs_host_entry_new();
    if (entry != NULL) {
        entry->name = tmpfs_host_data_new(length + 1);
        if (entry->name != NULL) {
            memcpy(entry->name, name, length);
            entry->length = (uint32_t)length;
            entry->hash = hash;
            return entry;
        }
        tmpfs_host_entry_free(entry);
    }
    tmpfs_space_give(space, entry_charge(length));
    return NULL;
}

void tmpfs_entry_free(struct tmpfs_space *space, struct tmpfs_entry *entry)
{
    const size_t length = entry->length;

    tmpfs_host_data_free(entry->name, length + 1);
    tmpfs_host_entry_free(entry);
    tmpfs_space_give(space, entry_charge(length));
}
