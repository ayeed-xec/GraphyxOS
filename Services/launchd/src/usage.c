/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "usage.h"

#include "platform.h"

struct usage *usage_find(const struct runtime *rt, uid_t uid)
{
    return MAP_ENTRY(map_first(&rt->usages, uid), struct usage, by_uid);
}

void usage_add(struct runtime *rt, struct usage *usage, struct service *svc, uid_t uid)
{
    if (usage->services++ == 0) {
        usage->uid = uid;
        map_insert(&rt->usages, &rt->mem, &usage->by_uid, uid);
    }
    svc->usage = usage;
}

void usage_update(struct service *svc)
{
    bool set_up = svc->pid > 0 && !svc->set_up;

    if (set_up != svc->counted_set_up) {
        svc->usage->set_ups += set_up ? 1 : (size_t)-1;
        svc->counted_set_up = set_up;
    }
}

void usage_remove(struct runtime *rt, struct service *svc)
{
    struct usage *usage = svc->usage;

    if (svc->counted_set_up) {
        usage->set_ups--;
    }
    svc->usage = NULL;
    if (--usage->services == 0) {
        map_remove(&rt->usages, &usage->by_uid);
        rt->mem.free(rt->mem.ctx, usage);
    }
}

bool usage_may_start(const struct usage *usage)
{
    return usage->uid == 0 || usage->set_ups < USER_SET_UPS_MAX;
}

bool usage_turn(const struct service *svc)
{
    const struct usage *usage = svc->usage;

    if (usage->next != svc && (usage->next != NULL || usage->waiting.first != NULL)) {
        return false;
    }
    return usage_may_start(usage);
}
