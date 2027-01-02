/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "samples.h"

#include "control_check.h"

#include <string.h>

void sample_world(struct world *w)
{
    static char *argv[] = {(char *)"/sbin/a", (char *)"--key=SECRET", NULL};
    static char *envp[] = {(char *)"PATH=/bin", (char *)"TOKEN=SECRET", NULL};
    struct domain *all[] = {&w->system, &w->user, &w->gui, &w->other};
    struct service *a;

    world_begin(w);
    a = world_service(w, &w->system, "a");
    a->def.program = (char *)"/sbin/a";
    a->def.argv = argv;
    a->def.nargv = 2;
    a->def.envp = envp;
    a->def.nenvp = 2;
    a->def.throttle_ms = 10000;
    a->def.exit_timeout_ms = 20000;
    a->state = STATE_RUNNING;
    a->pid = 10;
    a->runs = 3;
    a->crashes = 1;
    a->last_exit_ms = 5;
    a->last_status = 2;
    a->last_signal = 9;
    world_name(w, a, "org.example.a");
    (void)world_service(w, &w->system, "b");
    (void)world_service(w, &w->user, "u");
    world_name(w, world_service(w, &w->gui, "g"), "org.example.g");
    (void)world_service(w, &w->other, "o");
    (void)world_service(w, &w->client, "x");
    for (size_t i = 0; i < 4; i++) {
        CHECK_INT(environment_set(manage_environment(all[i]), &w->rt.mem, "NAME", "SECRET"), 0);
    }
    overrides_fill(w->sets[0], "a", true);
    overrides_fill(w->sets[0], "z", false);
}

#define REQUEST(...)                                                                               \
    if (n-- == 0) {                                                                                \
        message_add(m, "version", "u", (uint64_t)1, __VA_ARGS__, NULL);                            \
        return true;                                                                               \
    }

bool sample_request(size_t n, struct message *m, uint64_t id)
{
    message_begin(m, id);
    REQUEST("op", "s", "bootstrap", "target", "s", "user/700")
    REQUEST("op", "s", "bootstrap", "target", "s", "system", "plist", "d", "new", (size_t)3)
    REQUEST("op", "s", "bootout", "target", "s", "gui/501")
    REQUEST("op", "s", "bootout", "target", "s", "system/a")
    REQUEST("op", "s", "enable", "target", "s", "system/a")
    REQUEST("op", "s", "disable", "target", "s", "user/501/none")
    REQUEST("op", "s", "kickstart", "target", "s", "system/b")
    REQUEST("op", "s", "wait-exit", "target", "s", "system/b")
    REQUEST("op", "s", "kickstart", "target", "s", "gui/501/g", "kill", "b", 1)
    REQUEST("op", "s", "kill", "target", "s", "system/a", "signal", "i", (int64_t)15)
    REQUEST("op", "s", "print", "target", "s", "system")
    REQUEST("op", "s", "print", "target", "s", "system/a")
    REQUEST("op", "s", "print-disabled", "target", "s", "system")
    REQUEST("op", "s", "blame", "target", "s", "system/a")
    REQUEST("op", "s", "list")
    REQUEST("op", "s", "list", "label", "s", "a")
    REQUEST("op", "s", "setenv", "name", "s", "LANG", "value", "s", "C")
    REQUEST("op", "s", "getenv", "name", "s", "NAME")
    REQUEST("op", "s", "unsetenv", "name", "s", "NAME")
    REQUEST("op", "s", "limit")
    REQUEST("op", "s", "limit", "name", "s", "maxfiles", "soft", "u", (uint64_t)256)
    REQUEST("op", "s", "submit", "plist", "d", "new", (size_t)3)
    REQUEST("op", "s", "remove", "label", "s", "a")
    REQUEST("op", "s", "start", "label", "s", "b")
    REQUEST("op", "s", "stop", "label", "s", "a")
    REQUEST("op", "s", "activity-set", "identifier", "s", "due", "delay", "u", (uint64_t)5,
            "grace_period", "u", (uint64_t)6, "interval", "u", (uint64_t)7, "repeating", "b", 1,
            "unsupported", "u", (uint64_t)3)
    REQUEST("op", "s", "activity-unset", "identifier", "s", "due")
    REQUEST("op", "s", "activity-state", "identifier", "s", "due", "state", "u", (uint64_t)5)
    REQUEST("op", "s", "activity-next")
    return false;
}
