/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Domains and the launchd property-list loader. A directory is read through
 * the platform, every entry is checked (regular file, owned by root, not
 * group or other writable, within the size cap) and the accepted plists are
 * sorted by file name and loaded in that order. A bad file is skipped with a
 * log and the rest of the directory still loads.
 */

#include "launchd.h"

#include "environment.h"
#include "hash.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define DOMAIN_PATH_MAX 1024

struct listing {
    const struct alloc *mem;
    struct log *log;
    char **names;
    size_t count;
    size_t cap;
    bool failed;
};

void domain_init_system(struct domain *domain)
{
    memset(domain, 0, sizeof(*domain));
    domain->kind = DOMAIN_SYSTEM;
    domain->owner.uid = 0;
}

struct service *domain_find(struct domain *domain, const char *label)
{
    struct map_node *node = map_first(&domain->labels, hash_string(0, label));

    while (node != NULL) {
        struct service *s = MAP_ENTRY(node, struct service, by_label);

        if (strcmp(s->def.label, label) == 0) {
            return s;
        }
        node = map_next(node);
    }
    return NULL;
}

void domain_add(struct domain *domain, const struct alloc *mem, struct service *service)
{
    service->next = NULL;
    service->previous = domain->last;
    if (domain->last != NULL) {
        domain->last->next = service;
    }
    else {
        domain->services = service;
    }
    domain->last = service;
    service->domain = domain;
    domain->count++;
    map_insert(&domain->labels, mem, &service->by_label, hash_string(0, service->def.label));
}

void domain_remove(struct domain *domain, const struct alloc *mem, struct service *service)
{
    if (service->previous != NULL) {
        service->previous->next = service->next;
    }
    else {
        domain->services = service->next;
    }
    if (service->next != NULL) {
        service->next->previous = service->previous;
    }
    else {
        domain->last = service->previous;
    }
    domain->count--;
    map_remove(&domain->labels, &service->by_label);
    definition_free(mem, &service->def);
    mem->free(mem->ctx, service);
}

void domain_free(const struct alloc *mem, struct domain *domain)
{
    while (domain->services != NULL) {
        domain_remove(domain, mem, domain->services);
    }
    map_free(&domain->labels, mem);
    environment_free(&domain->environment, mem);
}

static bool ends_with_plist(const char *name)
{
    size_t len = strlen(name);

    return len > 6 && strcmp(name + len - 6, ".plist") == 0;
}

static int listing_add(struct listing *list, const char *name)
{
    char *copy;
    size_t len = strlen(name);

    if (len == 0 || len >= LABEL_MAX) {
        return 0;
    }
    if (list->count >= MAX_PLIST_FILES) {
        log_message(list->log, LOG_NOTE, "more than %d plist files; rest skipped", MAX_PLIST_FILES);
        return 1;
    }
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? 16 : list->cap * 2;
        char **names = list->mem->realloc(list->mem->ctx, list->names, cap * sizeof(*names));

        if (names == NULL) {
            log_message(list->log, LOG_ERROR, "out of memory listing directory");
            list->failed = true;
            return 1;
        }
        list->names = names;
        list->cap = cap;
    }
    copy = list->mem->alloc(list->mem->ctx, len + 1);
    if (copy == NULL) {
        log_message(list->log, LOG_ERROR, "out of memory listing directory");
        list->failed = true;
        return 1;
    }
    memcpy(copy, name, len + 1);
    list->names[list->count++] = copy;
    return 0;
}

static int listing_callback(void *ctx, const struct dir_entry *entry)
{
    struct listing *list = ctx;

    if (entry->name == NULL || !ends_with_plist(entry->name)) {
        return 0;
    }
    if (strchr(entry->name, '/') != NULL || strlen(entry->name) >= LABEL_MAX) {
        log_message(list->log, LOG_NOTE, "plist file name rejected");
        return 0;
    }
    if (entry->type != ENTRY_FILE) {
        log_message(list->log, LOG_NOTE, "%s: not a regular file; skipped", entry->name);
        return 0;
    }
    if (entry->uid != 0) {
        log_message(list->log, LOG_NOTE, "%s: not owned by root; skipped", entry->name);
        return 0;
    }
    if ((entry->mode & 022u) != 0) {
        log_message(list->log, LOG_NOTE, "%s: group or other writable; skipped", entry->name);
        return 0;
    }
    if (entry->size == 0 || entry->size > MAX_PLIST_BYTES) {
        log_message(list->log, LOG_NOTE, "%s: file size %llu out of range; skipped", entry->name,
                    (unsigned long long)entry->size);
        return 0;
    }
    return listing_add(list, entry->name);
}

static void listing_sort(struct listing *list)
{
    size_t i, j;

    for (i = 1; i < list->count; i++) {
        char *key = list->names[i];

        j = i;
        while (j > 0 && strcmp(list->names[j - 1], key) > 0) {
            list->names[j] = list->names[j - 1];
            j--;
        }
        list->names[j] = key;
    }
}

static void listing_free(struct listing *list)
{
    size_t i;

    for (i = 0; i < list->count; i++) {
        list->mem->free(list->mem->ctx, list->names[i]);
    }
    list->mem->free(list->mem->ctx, list->names);
}

static size_t services_max(enum domain_kind kind)
{
    return kind == DOMAIN_SYSTEM ? SYSTEM_SERVICES_MAX : DOMAIN_SERVICES_MAX;
}

int domain_load_plist(const struct platform *platform, struct log *log, struct domain *domain,
                      const struct plist *plist, struct service **service, const char **why)
{
    const struct alloc mem = platform_alloc(platform);
    struct definition def;
    struct service *svc;
    int error;

    if (domain->count >= services_max(domain->kind)) {
        *why = "the domain has as many services as it can have";
        return ENOSPC;
    }
    error = definition_from_plist(platform, log, domain->kind, plist, &def);
    if (error != 0) {
        *why = "the property list describes no job that can run";
        return error;
    }
    if (!environment_leaves_room(&def)) {
        *why = "the job is too large to start";
        definition_free(&mem, &def);
        return ENOSPC;
    }
    if (domain_find(domain, def.label) != NULL) {
        *why = "label already loaded";
        log_message(log, LOG_NOTE, "%s: label already loaded", def.label);
        definition_free(&mem, &def);
        return EALREADY;
    }
    svc = mem.alloc(mem.ctx, sizeof(*svc));
    if (svc == NULL) {
        *why = "out of memory";
        definition_free(&mem, &def);
        return ENOMEM;
    }
    service_init(svc, &def);
    domain_add(domain, &mem, svc);
    *service = svc;
    return 0;
}

static bool load_one(const struct platform *platform, struct log *log, struct domain *domain,
                     const char *dir, const char *name)
{
    const struct alloc mem = platform_alloc(platform);
    char path[DOMAIN_PATH_MAX];
    unsigned char *bytes = NULL;
    size_t length = 0;
    const char *why = NULL;
    struct plist *plist;
    struct service *svc;
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    int error;

    if (dlen + 1 + nlen + 1 > sizeof(path)) {
        log_message(log, LOG_NOTE, "%s: path too long; skipped", name);
        return false;
    }
    memcpy(path, dir, dlen);
    path[dlen] = '/';
    memcpy(path + dlen + 1, name, nlen + 1);

    error = platform->plist_read(platform->ctx, path, MAX_PLIST_BYTES, &bytes, &length);
    if (error != 0) {
        log_message(log, LOG_NOTE, "%s: cannot read (errno %d); skipped", name, error);
        return false;
    }
    plist = plist_parse(&mem, bytes, length, &why);
    mem.free(mem.ctx, bytes);
    if (plist == NULL) {
        log_message(log, LOG_NOTE, "%s: bad plist: %s; skipped", name,
                    why != NULL ? why : "invalid");
        return false;
    }
    error = domain_load_plist(platform, log, domain, plist, &svc, &why);
    plist_free(&mem, plist);
    if (error != 0) {
        log_message(log, error == ENOMEM ? LOG_ERROR : LOG_NOTE, "%s: %s; skipped", name, why);
        return false;
    }
    return true;
}

int domain_load_dir(const struct platform *platform, struct log *log, struct domain *domain,
                    const char *path)
{
    const struct alloc mem = platform_alloc(platform);
    struct listing list;
    size_t i;
    int loaded = 0;

    memset(&list, 0, sizeof(list));
    list.mem = &mem;
    list.log = log;
    (void)platform->jobs_read_dir(platform->ctx, listing_callback, &list, path);
    if (list.failed) {
        listing_free(&list);
        return 0;
    }
    listing_sort(&list);
    for (i = 0; i < list.count; i++) {
        if (load_one(platform, log, domain, path, list.names[i])) {
            loaded++;
        }
    }
    listing_free(&list);
    if (loaded > 0) {
        domain->generation++;
    }
    return loaded;
}
