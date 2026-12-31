/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "demand.h"

#include "platform.h"

#include <errno.h>
#include <string.h>

/* ---- the property list ---- */

static bool bool_of(struct log *log, const struct plist *value, const char *label, const char *key,
                    bool *out)
{
    if (value->type != PLIST_BOOL) {
        log_message(log, LOG_NOTE, "%s: %s: key is not a boolean; ignored", label, key);
        return false;
    }
    *out = value->u.boolean;
    return true;
}

static void keep_alive_parse(struct log *log, const struct plist *value, struct definition *def)
{
    if (value->type != PLIST_DICT) {
        (void)bool_of(log, value, def->label, "KeepAlive", &def->keep_alive);
        return;
    }
    for (size_t i = 0; i < value->u.dict.count; i++) {
        const char *key = value->u.dict.keys[i];
        const struct plist *item = value->u.dict.values[i];

        if (strcmp(key, "SuccessfulExit") == 0) {
            if (bool_of(log, item, def->label, key, &def->keep_alive_after_success)) {
                def->keep_alive_after_exit = true;
                /* There is no exit to look at before it ran once. */
                def->run_at_load = true;
            }
        }
        else if (strcmp(key, "Crashed") == 0) {
            def->keep_alive_crash_set = bool_of(log, item, def->label, key, &def->keep_alive_crash);
        }
        else {
            log_message(log, LOG_NOTE, "%s: KeepAlive %s: not supported; ignored", def->label, key);
        }
    }
}

int demand_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def)
{
    const struct plist *keep_alive = plist_dict_get(plist, "KeepAlive");

    (void)platform;
    (void)kind;
    if (keep_alive != NULL) {
        keep_alive_parse(log, keep_alive, def);
    }
    return 0;
}

void demand_def_free(const struct alloc *mem, struct demand_def *def)
{
    mem->free(mem->ctx, def);
}

size_t demand_def_bytes(const struct demand_def *def)
{
    return def != NULL ? sizeof(*def) : 0;
}

/* ---- the engine ---- */

int demand_load(struct runtime *rt, struct service *svc, const char **why)
{
    (void)rt;
    (void)svc;
    (void)why;
    return 0;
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
