/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * demand.c with no key but Sockets, so that these tests see the sockets alone.
 */

#include "demand.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

int demand_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def)
{
    const struct alloc mem = platform_alloc(platform);
    const struct plist *sockets = plist_dict_get(plist, "Sockets");
    const struct plist *keep_alive = plist_dict_get(plist, "KeepAlive");

    if (keep_alive != NULL && keep_alive->type == PLIST_BOOL) {
        def->keep_alive = keep_alive->u.boolean;
    }
    if (sockets == NULL) {
        return 0;
    }
    def->demand = mem.alloc(mem.ctx, sizeof(*def->demand));
    if (def->demand == NULL) {
        return ENOMEM;
    }
    memset(def->demand, 0, sizeof(*def->demand));
    return sockets_parse(&mem, log, def->label, kind == DOMAIN_SYSTEM, sockets,
                         &def->demand->sockets, &def->demand->nsockets);
}

void demand_def_free(const struct alloc *mem, struct demand_def *def)
{
    if (def != NULL) {
        sockets_defs_free(mem, def->sockets, def->nsockets);
        mem->free(mem->ctx, def);
    }
}

size_t demand_def_bytes(const struct demand_def *def)
{
    return def != NULL ? sizeof(*def) + def->nsockets * sizeof(*def->sockets) : 0;
}

int demand_load(struct runtime *rt, struct service *svc, const char **why)
{
    int error = sockets_open(rt, svc);

    if (error != 0) {
        *why = "out of memory";
    }
    return error;
}

void demand_unload(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

void demand_service_changed(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

bool demand_ready(const struct service *svc)
{
    (void)svc;
    return true;
}

void demand_free(struct runtime *rt)
{
    (void)rt;
}

bool demand_turn(struct runtime *rt, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
    return false;
}

void demand_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

void demand_clock_changed(struct runtime *rt, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
}

void demand_mounted(struct runtime *rt, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
}
