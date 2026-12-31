/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "usage.h"

#include "demand.h"

#include "platform.h"

#include <errno.h>
#include <string.h>

uid_t usage_owner(const struct service *svc)
{
    return svc->usage != NULL ? svc->usage->uid : 0;
}

struct usage *usage_find(const struct runtime *rt, uid_t uid)
{
    return MAP_ENTRY(map_first(&rt->usages, uid), struct usage, by_uid);
}

static size_t text_bytes(const char *text)
{
    return text != NULL ? strlen(text) + 1 : 0;
}

static size_t list_bytes(char *const *list, size_t count)
{
    size_t bytes = 0;

    for (size_t i = 0; i < count; i++) {
        bytes += sizeof(*list) + text_bytes(list[i]);
    }
    return bytes;
}

static size_t service_bytes(const struct service *svc)
{
    const struct definition *def = &svc->def;

    return sizeof(*svc) + text_bytes(def->program) + list_bytes(def->argv, def->nargv) +
           list_bytes(def->envp, def->nenvp) + text_bytes(def->working_directory) +
           text_bytes(def->root_directory) + text_bytes(def->user_name) +
           text_bytes(def->stdin_path) + text_bytes(def->stdout_path) +
           text_bytes(def->stderr_path) + text_bytes(def->bundle_path) +
           def->nmach_services * sizeof(*def->mach_services) + demand_def_bytes(def->demand);
}

int usage_add(struct runtime *rt, struct service *svc, uid_t uid, const char **why)
{
    struct usage *usage = usage_find(rt, uid);
    size_t bytes = service_bytes(svc);
    size_t names = svc->def.nmach_services;

    if (uid != 0) {
        /* What launchd keeps for itself is not in the request to xpcproxy. */
        if (bytes - names * sizeof(*svc->def.mach_services) - demand_def_bytes(svc->def.demand) >
            JOB_DEFINITION_BYTES_MAX) {
            *why = "the job is too large to start";
            return ENOSPC;
        }
        if (bytes > USER_DEFINITION_BYTES_MAX - (usage != NULL ? usage->bytes : 0)) {
            *why = "the jobs of the user take too much memory";
            return ENOSPC;
        }
        if (names > USER_NAMES_MAX - (usage != NULL ? usage->names : 0)) {
            *why = "the jobs of the user have too many Mach services";
            return ENOSPC;
        }
    }
    if (usage == NULL) {
        usage = rt->mem.alloc(rt->mem.ctx, sizeof(*usage));
        if (usage == NULL) {
            *why = "out of memory";
            return ENOMEM;
        }
        memset(usage, 0, sizeof(*usage));
        usage->uid = uid;
        map_insert(&rt->usages, &rt->mem, &usage->by_uid, uid);
    }
    if (svc->def.bundle_path != NULL) {
        usage->private_services++;
    }
    svc->usage = usage;
    svc->usage_bytes = bytes;
    svc->usage_names = names;
    usage->services++;
    usage->bytes += bytes;
    usage->names += names;
    usage_update(svc);
    return 0;
}

void usage_update(struct service *svc)
{
    struct usage *usage = svc->usage;
    bool process = svc->pid > 0;
    bool set_up = process && !svc->set_up;

    if (usage == NULL) {
        return;
    }
    if (process != svc->counted_process) {
        usage->processes += process ? 1 : (size_t)-1;
        svc->counted_process = process;
    }
    if (set_up != svc->counted_set_up) {
        usage->set_ups += set_up ? 1 : (size_t)-1;
        svc->counted_set_up = set_up;
    }
}

void usage_remove(struct runtime *rt, struct service *svc)
{
    struct usage *usage = svc->usage;

    if (usage == NULL) {
        return;
    }
    if (svc->def.bundle_path != NULL) {
        usage->private_services--;
    }
    if (svc->counted_process) {
        usage->processes--;
    }
    if (svc->counted_set_up) {
        usage->set_ups--;
    }
    usage->bytes -= svc->usage_bytes;
    usage->names -= svc->usage_names;
    svc->usage = NULL;
    if (--usage->services == 0) {
        map_remove(&rt->usages, &usage->by_uid);
        rt->mem.free(rt->mem.ctx, usage);
    }
}

/*
 * launchd starts processes as root, so the kernel's limit on those of a user does not
 * stop it. Half of that limit leaves the user a shell to end the jobs with, and the
 * system processes for its own.
 */
static size_t process_limit(const struct runtime *rt)
{
    const struct platform *p = rt->platform;
    unsigned kernel = p->user_process_limit != NULL ? p->user_process_limit(p->ctx) : 0;

    if (kernel == 0 || kernel / 2 > USER_PROCESSES_MAX) {
        return USER_PROCESSES_MAX;
    }
    return kernel < 2 ? 1 : kernel / 2;
}

bool usage_may_start(struct runtime *rt, struct usage *usage)
{
    size_t limit;

    if (usage->uid == 0) {
        return true;
    }
    if (usage->set_ups >= USER_SET_UPS_MAX) {
        return false;
    }
    limit = process_limit(rt);
    if (usage->processes < limit) {
        return true;
    }
    if (!usage->processes_logged) {
        usage->processes_logged = true;
        log_message_for(&rt->log, usage->uid, LOG_ERROR,
                        "user %u: has %zu processes of launchd; the next waits for one to end",
                        (unsigned)usage->uid, limit);
    }
    return false;
}

bool usage_turn(struct runtime *rt, const struct service *svc)
{
    struct usage *usage = svc->usage;

    if (usage->next != svc && (usage->next != NULL || usage->waiting.first != NULL)) {
        return false;
    }
    return usage_may_start(rt, usage);
}
