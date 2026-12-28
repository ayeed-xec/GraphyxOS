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
#include "platform.h"

#include <errno.h>
#include <string.h>

#define LD_PATH_MAX 1024

struct listing {
    const struct ld_alloc *mem;
    struct ld_log *log;
    char **names;
    size_t count;
    size_t cap;
    bool failed;
};

void ld_domain_init_system(struct ld_domain *domain)
{
    memset(domain, 0, sizeof(*domain));
    domain->kind = LD_DOMAIN_SYSTEM;
    domain->owner.uid = 0;
}

struct ld_service *ld_domain_find(struct ld_domain *domain, const char *label)
{
    struct ld_service *s;

    for (s = domain->services; s != NULL; s = s->next) {
        if (strcmp(s->def.label, label) == 0) {
            return s;
        }
    }
    return NULL;
}

void ld_domain_remove(struct ld_domain *domain, const struct ld_alloc *mem,
    struct ld_service *service)
{
    struct ld_service **link = &domain->services;

    while (*link != NULL) {
        if (*link == service) {
            *link = service->next;
            domain->count--;
            ld_definition_free(mem, &service->def);
            mem->free(mem->ctx, service);
            return;
        }
        link = &(*link)->next;
    }
}

void ld_domain_free(const struct ld_alloc *mem, struct ld_domain *domain)
{
    struct ld_service *s = domain->services;

    while (s != NULL) {
        struct ld_service *next = s->next;

        ld_definition_free(mem, &s->def);
        mem->free(mem->ctx, s);
        s = next;
    }
    domain->services = NULL;
    domain->count = 0;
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

    if (len == 0 || len >= LD_LABEL_MAX) {
        return 0;
    }
    if (list->count >= LD_MAX_PLIST_FILES) {
        ld_logf(list->log, LD_LOG_NOTE, "more than %d plist files; rest skipped",
            LD_MAX_PLIST_FILES);
        return 1;
    }
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? 16 : list->cap * 2;
        char **names = list->mem->realloc(list->mem->ctx, list->names,
            cap * sizeof(*names));

        if (names == NULL) {
            ld_logf(list->log, LD_LOG_ERROR, "out of memory listing directory");
            list->failed = true;
            return 1;
        }
        list->names = names;
        list->cap = cap;
    }
    copy = list->mem->alloc(list->mem->ctx, len + 1);
    if (copy == NULL) {
        ld_logf(list->log, LD_LOG_ERROR, "out of memory listing directory");
        list->failed = true;
        return 1;
    }
    memcpy(copy, name, len + 1);
    list->names[list->count++] = copy;
    return 0;
}

static int listing_callback(void *ctx, const struct ld_dir_entry *entry)
{
    struct listing *list = ctx;

    if (entry->name == NULL || !ends_with_plist(entry->name)) {
        return 0;
    }
    if (strchr(entry->name, '/') != NULL || strlen(entry->name) >= LD_LABEL_MAX) {
        ld_logf(list->log, LD_LOG_NOTE, "plist file name rejected");
        return 0;
    }
    if (entry->type != LD_ENTRY_FILE) {
        ld_logf(list->log, LD_LOG_NOTE, "%s: not a regular file; skipped",
            entry->name);
        return 0;
    }
    if (entry->uid != 0) {
        ld_logf(list->log, LD_LOG_NOTE, "%s: not owned by root; skipped",
            entry->name);
        return 0;
    }
    if ((entry->mode & 022u) != 0) {
        ld_logf(list->log, LD_LOG_NOTE, "%s: group or other writable; skipped",
            entry->name);
        return 0;
    }
    if (entry->size == 0 || entry->size > LD_MAX_PLIST_BYTES) {
        ld_logf(list->log, LD_LOG_NOTE, "%s: file size %llu out of range; skipped",
            entry->name, (unsigned long long)entry->size);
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

static struct ld_service *load_one(const struct ld_platform *platform,
    struct ld_log *log, struct ld_domain *domain, const char *dir,
    const char *name, uint64_t now_ms)
{
    const struct ld_alloc mem = ld_platform_alloc(platform);
    char path[LD_PATH_MAX];
    unsigned char *bytes = NULL;
    size_t length = 0;
    const char *why = NULL;
    struct ld_plist *plist;
    struct ld_definition def;
    struct ld_service *svc;
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    int error;

    if (dlen + 1 + nlen + 1 > sizeof(path)) {
        ld_logf(log, LD_LOG_NOTE, "%s: path too long; skipped", name);
        return NULL;
    }
    memcpy(path, dir, dlen);
    path[dlen] = '/';
    memcpy(path + dlen + 1, name, nlen + 1);

    error = platform->plist_read(platform->ctx, path, LD_MAX_PLIST_BYTES,
        &bytes, &length);
    if (error != 0) {
        ld_logf(log, LD_LOG_NOTE, "%s: cannot read (errno %d); skipped", name,
            error);
        return NULL;
    }
    plist = ld_plist_parse(&mem, bytes, length, &why);
    mem.free(mem.ctx, bytes);
    if (plist == NULL) {
        ld_logf(log, LD_LOG_NOTE, "%s: bad plist: %s; skipped", name,
            why != NULL ? why : "invalid");
        return NULL;
    }
    error = ld_definition_from_plist(platform, log, plist, &def);
    ld_plist_free(&mem, plist);
    if (error != 0) {
        ld_logf(log, LD_LOG_NOTE, "%s: definition rejected; skipped", name);
        return NULL;
    }
    if (ld_domain_find(domain, def.label) != NULL) {
        ld_logf(log, LD_LOG_NOTE, "%s: label already loaded; skipped", def.label);
        ld_definition_free(&mem, &def);
        return NULL;
    }
    svc = mem.alloc(mem.ctx, sizeof(*svc));
    if (svc == NULL) {
        ld_logf(log, LD_LOG_ERROR, "%s: out of memory; skipped", def.label);
        ld_definition_free(&mem, &def);
        return NULL;
    }
    ld_service_init(svc, &def);
    svc->next = NULL;
    if (domain->services == NULL) {
        domain->services = svc;
    }
    else {
        struct ld_service *tail = domain->services;

        while (tail->next != NULL) {
            tail = tail->next;
        }
        tail->next = svc;
    }
    domain->count++;
    {
        struct ld_event_arg arg = { .now_ms = now_ms };

        (void)ld_service_event(svc, LD_EV_LOAD, &arg, log);
    }
    return svc;
}

int ld_domain_load_dir(const struct ld_platform *platform, struct ld_log *log,
    struct ld_domain *domain, const char *path, uint64_t now_ms)
{
    const struct ld_alloc mem = ld_platform_alloc(platform);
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
        if (load_one(platform, log, domain, path, list.names[i], now_ms) != NULL) {
            loaded++;
        }
    }
    listing_free(&list);
    if (loaded > 0) {
        domain->generation++;
    }
    return loaded;
}
