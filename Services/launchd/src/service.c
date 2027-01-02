/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Plist to definition validation and the service state machine of
 * Docs/spec/launchd.md. Nothing here spawns, kills or reads a clock: the
 * state machine only changes service fields and returns the ACT_* actions
 * the runtime must carry out. That keeps every transition table-testable.
 */

#include "demand.h"
#include "events.h"
#include "launchd.h"
#include "platform.h"
#include "target.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <string.h>

static const char *state_names[] = {
    [STATE_LOADED] = "loaded",     [STATE_WAITING] = "waiting", [STATE_SPAWNING] = "spawning",
    [STATE_RUNNING] = "running",   [STATE_EXITING] = "exiting", [STATE_THROTTLED] = "throttled",
    [STATE_DISABLED] = "disabled", [STATE_REMOVED] = "removed",
};

static const char *event_names[] = {
    [EV_LOAD] = "load",
    [EV_START] = "start",
    [EV_SPAWN_OK] = "spawn_ok",
    [EV_SPAWN_FAIL] = "spawn_fail",
    [EV_EXIT] = "exit",
    [EV_STOP] = "stop",
    [EV_SIGTERM_TIMEOUT] = "sigterm_timeout",
    [EV_THROTTLE_EXPIRED] = "throttle_expired",
    [EV_CHECK_IN] = "check_in",
    [EV_MESSAGE] = "message",
    [EV_SOCKET] = "socket",
    [EV_TIMER] = "timer",
    [EV_PATH] = "path",
    [EV_STREAM] = "stream",
    [EV_KEEPALIVE] = "keepalive",
    [EV_JOB_ENABLE] = "enable",
    [EV_JOB_DISABLE] = "disable",
    [EV_REMOVE] = "remove",
    [EV_SHUTDOWN] = "shutdown",
    [EV_UNKNOWN] = "unknown",
};

const char *state_name(enum state state)
{
    if ((unsigned)state >= sizeof(state_names) / sizeof(state_names[0])) {
        return "?";
    }
    return state_names[state];
}

const char *event_name(enum event event)
{
    if ((unsigned)event >= sizeof(event_names) / sizeof(event_names[0])) {
        return "?";
    }
    return event_names[event];
}

static struct alloc plat_mem(const struct platform *platform)
{
    struct alloc mem = {platform->ctx, platform->alloc, platform->realloc, platform->free};

    return mem;
}

static char *dup_string(const struct alloc *mem, const char *s, size_t len)
{
    char *out;

    if (len + 1 > MAX_STRING) {
        return NULL;
    }
    out = mem->alloc(mem->ctx, len + 1);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

void definition_free(const struct alloc *mem, struct definition *def)
{
    size_t i;

    if (def == NULL) {
        return;
    }
    mem->free(mem->ctx, def->program);
    for (i = 0; i < def->nargv; i++) {
        mem->free(mem->ctx, def->argv[i]);
    }
    mem->free(mem->ctx, def->argv);
    for (i = 0; i < def->nenvp; i++) {
        mem->free(mem->ctx, def->envp[i]);
    }
    mem->free(mem->ctx, def->envp);
    mem->free(mem->ctx, def->working_directory);
    mem->free(mem->ctx, def->root_directory);
    mem->free(mem->ctx, def->user_name);
    mem->free(mem->ctx, def->stdin_path);
    mem->free(mem->ctx, def->stdout_path);
    mem->free(mem->ctx, def->stderr_path);
    mem->free(mem->ctx, def->mach_services);
    mem->free(mem->ctx, def->bundle_path);
    demand_def_free(mem, def->demand);
    events_definition_free(mem, def);
    memset(def, 0, sizeof(*def));
}

/* ---- key validation ---- */

struct key_phase {
    const char *key;
    int phase;
};

/* Keys this specification knows; a known key of a later phase is ignored
 * with a log that says so. Unknown keys are ignored with a different log. */
static const struct key_phase known_keys[] = {
    {"Label", 1},
    {"Program", 1},
    {"ProgramArguments", 1},
    {"RunAtLoad", 1},
    {"KeepAlive", 1},
    {"Disabled", 1},
    {"EnvironmentVariables", 1},
    {"WorkingDirectory", 1},
    {"RootDirectory", 1},
    {"Umask", 1},
    {"UserName", 1},
    {"GroupName", 1},
    {"InitGroups", 1},
    {"StandardInPath", 1},
    {"StandardOutPath", 1},
    {"StandardErrorPath", 1},
    {"SoftResourceLimits", 1},
    {"HardResourceLimits", 1},
    {"Nice", 1},
    {"ProcessType", 1},
    {"ThrottleInterval", 1},
    {"ExitTimeOut", 1},
    {"AbandonProcessGroup", 1},
    {"LaunchOnlyOnce", 1},
    {"RemoveAfterExit", 1},
    {"MachServices", 1},
    {"Sockets", 1},
    {"WatchPaths", 1},
    {"QueueDirectories", 1},
    {"StartOnMount", 1},
    {"StartInterval", 1},
    {"StartCalendarInterval", 1},
    {"EnableTransactions", 1},
    {"EnablePressuredExit", 1},
    {"TimeOut", 1},
    {"LowPriorityIO", 1},
    {"LowPriorityBackgroundIO", 1},
    {"LaunchEvents", 1},
    {"PublishesEvents", 1},
    /* Not supported, which demand.c says in the log. */
    {"inetdCompatibility", 1},
};

static bool plist_path_ok(const char *s)
{
    return s != NULL && s[0] == '/';
}

static char *string_key(const struct platform *platform, struct log *log, const struct plist *dict,
                        const char *key, bool *present, bool *oom);

static char *path_key(const struct platform *platform, struct log *log, const struct plist *dict,
                      const char *key, bool *oom)
{
    char *s = string_key(platform, log, dict, key, NULL, oom);

    if (s != NULL && !plist_path_ok(s)) {
        log_message(log, LOG_NOTE, "%s: not an absolute path; ignored", key);
        platform->free(platform->ctx, s);
        return NULL;
    }
    return s;
}

static char *string_key(const struct platform *platform, struct log *log, const struct plist *dict,
                        const char *key, bool *present, bool *oom)
{
    const struct plist *v = plist_dict_get(dict, key);
    const struct alloc mem = plat_mem(platform);
    char *out;

    if (present != NULL) {
        *present = false;
    }
    if (v == NULL) {
        return NULL;
    }
    if (present != NULL) {
        *present = true;
    }
    if (v->type != PLIST_STRING) {
        log_message(log, LOG_NOTE, "%s: key is not a string; ignored", key);
        if (present != NULL) {
            *present = false;
        }
        return NULL;
    }
    out = dup_string(&mem, v->u.string.bytes, v->u.string.len);
    if (out == NULL) {
        if (v->u.string.len + 1 <= MAX_STRING) {
            *oom = true;
        }
        log_message(log, LOG_NOTE, "%s: string too long or out of memory; ignored", key);
        if (present != NULL) {
            *present = false;
        }
    }
    return out;
}

static bool bool_key(struct log *log, const struct plist *dict, const char *key, bool *out)
{
    const struct plist *v = plist_dict_get(dict, key);

    if (v == NULL) {
        return false;
    }
    if (v->type != PLIST_BOOL) {
        log_message(log, LOG_NOTE, "%s: key is not a boolean; ignored", key);
        return false;
    }
    *out = v->u.boolean;
    return true;
}

static bool int_key(struct log *log, const struct plist *dict, const char *key, int64_t min,
                    int64_t max, int64_t *out)
{
    const struct plist *v = plist_dict_get(dict, key);

    if (v == NULL) {
        return false;
    }
    if (v->type != PLIST_INTEGER) {
        log_message(log, LOG_NOTE, "%s: key is not an integer; ignored", key);
        return false;
    }
    if (v->u.integer < min || v->u.integer > max) {
        log_message(log, LOG_NOTE, "%s: value out of range; ignored", key);
        return false;
    }
    *out = v->u.integer;
    return true;
}

static int limit_index(const char *key)
{
    static const struct {
        const char *name;
        int index;
    } limits[] = {
        {"Core", LIMIT_CORE},
        {"CPU", LIMIT_CPU},
        {"Data", LIMIT_DATA},
        {"FileSize", LIMIT_FSIZE},
        {"MemoryLock", LIMIT_MEMLOCK},
        {"NumberOfFiles", LIMIT_NOFILE},
        {"NumberOfProcesses", LIMIT_NPROC},
        {"ResidentSetSize", LIMIT_RSS},
        {"Stack", LIMIT_STACK},
    };
    size_t i;

    for (i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        if (strcmp(limits[i].name, key) == 0) {
            return limits[i].index;
        }
    }
    return -1;
}

static void limits_key(struct log *log, const struct plist *dict, const char *key, bool hard,
                       struct limit *limits)
{
    const struct plist *v = plist_dict_get(dict, key);
    size_t i;

    if (v == NULL) {
        return;
    }
    if (v->type != PLIST_DICT) {
        log_message(log, LOG_NOTE, "%s: key is not a dictionary; ignored", key);
        return;
    }
    for (i = 0; i < v->u.dict.count; i++) {
        const struct plist *entry = v->u.dict.values[i];
        int idx = limit_index(v->u.dict.keys[i]);

        if (idx < 0) {
            log_message(log, LOG_NOTE, "%s: unknown limit; ignored", v->u.dict.keys[i]);
            continue;
        }
        if (entry->type != PLIST_INTEGER || entry->u.integer < 0) {
            log_message(log, LOG_NOTE, "%s: limit is not a non-negative integer; ignored",
                        v->u.dict.keys[i]);
            continue;
        }
        if (hard) {
            limits[idx].have_hard = true;
            limits[idx].hard = entry->u.integer;
        }
        else {
            limits[idx].have_soft = true;
            limits[idx].soft = entry->u.integer;
        }
    }
}

static void env_key(const struct platform *platform, struct log *log, const struct alloc *mem,
                    const struct plist *dict, struct definition *def, bool *oom)
{
    const struct plist *v = plist_dict_get(dict, "EnvironmentVariables");
    size_t i;

    if (v == NULL) {
        return;
    }
    if (v->type != PLIST_DICT) {
        log_message(log, LOG_NOTE, "EnvironmentVariables: key is not a dictionary; ignored");
        return;
    }
    def->envp = mem->alloc(mem->ctx, (v->u.dict.count + 1) * sizeof(char *));
    if (def->envp == NULL) {
        *oom = true;
        log_message(log, LOG_NOTE, "EnvironmentVariables: out of memory; ignored");
        return;
    }
    def->envp[0] = NULL;
    for (i = 0; i < v->u.dict.count; i++) {
        const char *name = v->u.dict.keys[i];
        const struct plist *val = v->u.dict.values[i];
        size_t nlen = strlen(name);
        char *entry;

        if (nlen == 0 || strchr(name, '=') != NULL || val->type != PLIST_STRING) {
            log_message(log, LOG_NOTE, "EnvironmentVariables: entry ignored");
            continue;
        }
        if (def->nenvp >= MAX_ENV) {
            log_message(log, LOG_NOTE, "EnvironmentVariables: too many entries; rest ignored");
            break;
        }
        if (nlen + 1 + val->u.string.len + 1 > MAX_STRING) {
            log_message(log, LOG_NOTE, "EnvironmentVariables: entry too long; ignored");
            continue;
        }
        entry = mem->alloc(mem->ctx, nlen + 1 + val->u.string.len + 1);
        if (entry == NULL) {
            *oom = true;
            log_message(log, LOG_NOTE, "EnvironmentVariables: out of memory; ignored");
            continue;
        }
        memcpy(entry, name, nlen);
        entry[nlen] = '=';
        memcpy(entry + nlen + 1, val->u.string.bytes, val->u.string.len);
        entry[nlen + 1 + val->u.string.len] = '\0';
        def->envp[def->nenvp++] = entry;
        def->envp[def->nenvp] = NULL;
    }
    (void)platform;
}

static void mach_services_key(struct log *log, const struct alloc *mem, const struct plist *dict,
                              struct definition *def, bool *oom)
{
    const struct plist *v = plist_dict_get(dict, "MachServices");
    size_t i;

    if (v == NULL) {
        return;
    }
    if (v->type != PLIST_DICT) {
        log_message(log, LOG_NOTE, "%s: MachServices: not a dictionary; ignored", def->label);
        return;
    }
    def->mach_services = mem->alloc(mem->ctx, (v->u.dict.count + 1) * sizeof(*def->mach_services));
    if (def->mach_services == NULL) {
        *oom = true;
        log_message(log, LOG_NOTE, "%s: MachServices: out of memory; ignored", def->label);
        return;
    }
    for (i = 0; i < v->u.dict.count; i++) {
        const char *name = v->u.dict.keys[i];
        const struct plist *val = v->u.dict.values[i];
        size_t nlen = strlen(name);
        struct mach_service_def *ms;

        if (nlen == 0 || nlen >= sizeof(ms->name)) {
            log_message(log, LOG_NOTE, "%s: MachServices: bad service name; ignored", def->label);
            continue;
        }
        if (val->type != PLIST_BOOL && val->type != PLIST_DICT) {
            log_message(log, LOG_NOTE, "%s: MachServices %s: not a boolean or dictionary; ignored",
                        def->label, name);
            continue;
        }
        if (val->type == PLIST_BOOL && !val->u.boolean) {
            continue;
        }
        ms = &def->mach_services[def->nmach_services];
        memset(ms, 0, sizeof(*ms));
        memcpy(ms->name, name, nlen + 1);
        if (val->type == PLIST_DICT) {
            for (size_t k = 0; k < val->u.dict.count; k++) {
                const char *key = val->u.dict.keys[k];
                const struct plist *sub = val->u.dict.values[k];

                if (strcmp(key, "HideUntilCheckIn") != 0 && strcmp(key, "ResetAtClose") != 0) {
                    log_message(log, LOG_NOTE, "%s: MachServices %s: unknown key; ignored",
                                def->label, key);
                }
                else if (sub->type != PLIST_BOOL) {
                    log_message(log, LOG_NOTE, "%s: MachServices %s: %s is not a boolean; ignored",
                                def->label, name, key);
                }
                else if (strcmp(key, "HideUntilCheckIn") == 0) {
                    ms->hide_until_check_in = sub->u.boolean;
                }
                else {
                    ms->reset_at_close = sub->u.boolean;
                }
            }
        }
        def->nmach_services++;
    }
}

static bool process_type_parse(const char *s, enum process_type *out)
{
    if (strcmp(s, "Standard") == 0)
        *out = PROC_STANDARD;
    else if (strcmp(s, "Background") == 0)
        *out = PROC_BACKGROUND;
    else if (strcmp(s, "Adaptive") == 0)
        *out = PROC_ADAPTIVE;
    else if (strcmp(s, "Interactive") == 0)
        *out = PROC_INTERACTIVE;
    else
        return false;
    return true;
}

/* What a user may not decide in a property list of their own. */
static void note_root_keys(struct log *log, const struct plist *plist, const char *label)
{
    static const char *const keys[] = {"UserName", "GroupName", "RootDirectory",
                                       "HardResourceLimits"};

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (plist_dict_get(plist, keys[i]) != NULL) {
            log_message(log, LOG_NOTE, "%s: %s is for system jobs; ignored", label, keys[i]);
        }
    }
}

int definition_from_plist(const struct platform *platform, struct log *log, enum domain_kind kind,
                          const struct plist *plist, struct definition *def)
{
    const struct alloc mem = plat_mem(platform);
    const struct plist *v;
    const struct plist *pargs;
    size_t i;
    int64_t value;
    bool oom = false;
    int events_error;

    memset(def, 0, sizeof(*def));
    def->throttle_ms = DEFAULT_THROTTLE_MS;
    def->exit_timeout_ms = DEFAULT_EXIT_TIMEOUT_MS;
    def->process_type = PROC_STANDARD;
    def->init_groups = true;

    if (plist == NULL || plist->type != PLIST_DICT) {
        log_message(log, LOG_ERROR, "plist root is not a dictionary");
        return EINVAL;
    }
    v = plist_dict_get(plist, "Label");
    if (v == NULL || v->type != PLIST_STRING || v->u.string.len == 0 ||
        v->u.string.len >= LABEL_MAX) {
        log_message(log, LOG_ERROR, "plist has no valid Label");
        return EINVAL;
    }
    memcpy(def->label, v->u.string.bytes, v->u.string.len);
    def->label[v->u.string.len] = '\0';
    if (strlen(def->label) != v->u.string.len || !target_label_valid(def->label)) {
        log_message(log, LOG_ERROR, "a Label has a character that no target can have");
        def->label[0] = '\0';
        return EINVAL;
    }

    /* Program and ProgramArguments are checked together below. */
    v = plist_dict_get(plist, "Program");
    pargs = plist_dict_get(plist, "ProgramArguments");
    if (v != NULL && (v->type != PLIST_STRING || !plist_path_ok(v->u.string.bytes))) {
        log_message(log, LOG_ERROR, "%s: Program is not an absolute path", def->label);
        definition_free(&mem, def);
        return EINVAL;
    }
    if (pargs != NULL) {
        if (pargs->type != PLIST_ARRAY || pargs->u.array.count == 0) {
            log_message(log, LOG_ERROR, "%s: ProgramArguments is not a non-empty array",
                        def->label);
            definition_free(&mem, def);
            return EINVAL;
        }
        if (pargs->u.array.count > MAX_ARGV - 1) {
            log_message(log, LOG_ERROR, "%s: ProgramArguments has too many entries", def->label);
            definition_free(&mem, def);
            return EINVAL;
        }
        for (i = 0; i < pargs->u.array.count; i++) {
            if (pargs->u.array.items[i]->type != PLIST_STRING) {
                log_message(log, LOG_ERROR, "%s: ProgramArguments entry is not a string",
                            def->label);
                definition_free(&mem, def);
                return EINVAL;
            }
        }
    }
    if (v == NULL && pargs == NULL) {
        log_message(log, LOG_ERROR, "%s: no Program or ProgramArguments", def->label);
        definition_free(&mem, def);
        return EINVAL;
    }
    if (v == NULL && !plist_path_ok(pargs->u.array.items[0]->u.string.bytes)) {
        log_message(log, LOG_ERROR, "%s: ProgramArguments[0] is not an absolute path", def->label);
        definition_free(&mem, def);
        return EINVAL;
    }
    {
        const char *prog = v != NULL ? v->u.string.bytes : pargs->u.array.items[0]->u.string.bytes;
        size_t argc = 0;
        size_t start = 0;

        if (v != NULL) {
            start = pargs != NULL ? 1 : 0;
            argc = 1 + (pargs != NULL ? pargs->u.array.count - 1 : 0);
        }
        else {
            argc = pargs->u.array.count;
        }
        def->program = dup_string(&mem, prog, strlen(prog));
        def->argv = mem.alloc(mem.ctx, (argc + 1) * sizeof(char *));
        if (def->program == NULL || def->argv == NULL) {
            log_message(log, LOG_ERROR, "%s: out of memory", def->label);
            definition_free(&mem, def);
            return ENOMEM;
        }
        memset(def->argv, 0, (argc + 1) * sizeof(char *));
        def->nargv = 0;
        if (v != NULL) {
            def->argv[def->nargv] = dup_string(&mem, prog, strlen(prog));
            if (def->argv[def->nargv] == NULL)
                goto oom;
            def->nargv++;
        }
        for (i = start; i < (pargs != NULL ? pargs->u.array.count : 0); i++) {
            const struct plist *s = pargs->u.array.items[i];

            def->argv[def->nargv] = dup_string(&mem, s->u.string.bytes, s->u.string.len);
            if (def->argv[def->nargv] == NULL)
                goto oom;
            def->nargv++;
        }
    }

    def->working_directory = path_key(platform, log, plist, "WorkingDirectory", &oom);
    if (kind == DOMAIN_SYSTEM) {
        def->root_directory = path_key(platform, log, plist, "RootDirectory", &oom);
    }
    else {
        note_root_keys(log, plist, def->label);
    }
    def->stdin_path = path_key(platform, log, plist, "StandardInPath", &oom);
    def->stdout_path = path_key(platform, log, plist, "StandardOutPath", &oom);
    def->stderr_path = path_key(platform, log, plist, "StandardErrorPath", &oom);

    bool_key(log, plist, "RunAtLoad", &def->run_at_load);
    bool_key(log, plist, "Disabled", &def->disabled);
    bool_key(log, plist, "AbandonProcessGroup", &def->abandon_process_group);
    bool_key(log, plist, "LaunchOnlyOnce", &def->launch_only_once);
    bool_key(log, plist, "RemoveAfterExit", &def->remove_after_exit);

    if (int_key(log, plist, "Umask", 0, 0777, &value)) {
        def->umask_set = true;
        def->umask_value = (unsigned)value;
    }
    if (int_key(log, plist, "Nice", -20, 20, &value)) {
        if (value < 0 && kind != DOMAIN_SYSTEM) {
            log_message(log, LOG_NOTE, "%s: Nice below 0 is for system jobs; ignored", def->label);
        }
        else {
            def->nice_set = true;
            def->nice_value = (int)value;
        }
    }
    if (int_key(log, plist, "ThrottleInterval", -INT64_MAX, INT64_MAX, &value)) {
        if (value < 0 || (uint64_t)value > MAX_SECONDS) {
            log_message(log, LOG_NOTE, "ThrottleInterval: value out of range; default kept");
        }
        else if ((uint64_t)value * 1000u < MIN_THROTTLE_MS) {
            /* Each start is work of process 1: no job may have it more often than this. */
            log_message(log, LOG_NOTE, "ThrottleInterval: less than 1 second; 1 second taken");
            def->throttle_ms = MIN_THROTTLE_MS;
        }
        else {
            def->throttle_ms = (uint64_t)value * 1000u;
        }
    }
    if (int_key(log, plist, "ExitTimeOut", -INT64_MAX, INT64_MAX, &value)) {
        if (value < 0 || (uint64_t)value > MAX_SECONDS) {
            log_message(log, LOG_NOTE, "ExitTimeOut: value out of range; default kept");
        }
        else {
            def->exit_timeout_ms = (uint64_t)value * 1000u;
        }
    }
    {
        char *s = string_key(platform, log, plist, "ProcessType", NULL, &oom);

        if (s != NULL) {
            if (!process_type_parse(s, &def->process_type)) {
                log_message(log, LOG_NOTE, "ProcessType: unknown type; ignored");
                def->process_type = PROC_STANDARD;
            }
            mem.free(mem.ctx, s);
        }
    }
    if (kind == DOMAIN_SYSTEM) {
        char *user = string_key(platform, log, plist, "UserName", NULL, &oom);
        char *group = string_key(platform, log, plist, "GroupName", NULL, &oom);
        bool init_groups = true;
        uid_t uid = 0;
        gid_t gid = 0;

        if (user != NULL) {
            if (platform->user_lookup != NULL &&
                platform->user_lookup(platform->ctx, user, &uid, &gid) == 0) {
                def->user_set = true;
                def->uid = uid;
                def->group_set = true;
                def->gid = gid;
                def->user_name = user;
            }
            else {
                log_message(log, LOG_ERROR, "%s: UserName %s: unknown user", def->label, user);
                mem.free(mem.ctx, user);
                if (group != NULL) {
                    mem.free(mem.ctx, group);
                }
                definition_free(&mem, def);
                return ENOENT;
            }
        }
        if (group != NULL) {
            gid_t g = 0;

            if (platform->group_lookup != NULL &&
                platform->group_lookup(platform->ctx, group, &g) == 0) {
                def->group_set = true;
                def->gid = g;
            }
            else {
                log_message(log, LOG_ERROR, "%s: GroupName %s: unknown group", def->label, group);
                mem.free(mem.ctx, group);
                definition_free(&mem, def);
                return ENOENT;
            }
            mem.free(mem.ctx, group);
        }
        if (bool_key(log, plist, "InitGroups", &init_groups) && init_groups && !def->user_set) {
            log_message(log, LOG_NOTE, "InitGroups: ignored without a user");
        }
        def->init_groups = def->user_set && init_groups;
    }
    else {
        def->init_groups = false;
    }
    limits_key(log, plist, "SoftResourceLimits", false, def->limits);
    if (kind == DOMAIN_SYSTEM) {
        limits_key(log, plist, "HardResourceLimits", true, def->limits);
    }
    env_key(platform, log, &mem, plist, def, &oom);
    if (demand_parse(platform, log, kind, plist, def) != 0) {
        oom = true;
    }
    events_error = events_parse(platform, log, kind, plist, def);
    if (events_error == ENOMEM) {
        oom = true;
    }
    mach_services_key(log, &mem, plist, def, &oom);
    transaction_parse(log, def->label, plist, &def->transactions);
    (void)bool_key(log, plist, "LowPriorityIO", &def->low_priority_io);
    (void)bool_key(log, plist, "LowPriorityBackgroundIO", &def->low_priority_background_io);

    /* Keys known to the specification but not handled in this phase. */
    for (i = 0; i < sizeof(known_keys) / sizeof(known_keys[0]); i++) {
        if (known_keys[i].phase > 1 && plist_dict_get(plist, known_keys[i].key) != NULL) {
            log_message(log, LOG_NOTE, "%s: phase %d key; ignored in this phase", known_keys[i].key,
                        known_keys[i].phase);
        }
    }
    /* Unknown keys are logged and ignored. */
    for (i = 0; i < plist->u.dict.count; i++) {
        size_t k;
        bool known = false;

        for (k = 0; k < sizeof(known_keys) / sizeof(known_keys[0]); k++) {
            if (strcmp(known_keys[k].key, plist->u.dict.keys[i]) == 0) {
                known = true;
                break;
            }
        }
        if (!known) {
            log_message(log, LOG_NOTE, "%s: unknown key; ignored", plist->u.dict.keys[i]);
        }
    }
    if (oom) {
        log_message(log, LOG_ERROR, "%s: out of memory", def->label);
        definition_free(&mem, def);
        return ENOMEM;
    }
    if (events_error != 0) {
        /* events.c has said why. */
        definition_free(&mem, def);
        return events_error;
    }
    return 0;

oom:
    log_message(log, LOG_ERROR, "%s: out of memory", def->label);
    definition_free(&mem, def);
    return ENOMEM;
}

/* ---- state machine helpers ---- */

static void set_ignored(struct service *svc, enum event event, struct log *log)
{
    if (!svc->ignore_logged || svc->ignore_event != event || svc->ignore_state != svc->state) {
        log_message(log, LOG_NOTE, "%s: %s ignored in state %s", svc->def.label, event_name(event),
                    state_name(svc->state));
        svc->ignore_event = event;
        svc->ignore_state = svc->state;
        svc->ignore_logged = true;
    }
}

static void clear_pending(struct service *svc)
{
    svc->pending_start = false;
    svc->start_now = false;
    svc->spawn_deferred = false;
    svc->wanted_by = REASON_NONE;
}

void service_init(struct service *service, struct definition *def)
{
    memset(service, 0, sizeof(*service));
    service->def = *def;
    memset(def, 0, sizeof(*def));
    service->state = service->def.disabled ? STATE_DISABLED : STATE_LOADED;
    service->disabled_flag = service->def.disabled;
}

bool service_disabled(const struct service *svc)
{
    return svc->def.disabled || svc->disabled_flag || svc->disabled_by_override || svc->refused;
}

static bool wanted(const struct service *svc)
{
    return !svc->halted && (svc->pending_start || svc->demand || svc->def.keep_alive ||
                            svc->keep_alive_demand || svc->condition_holds);
}

static uint32_t enter_waiting(struct service *svc, struct log *log)
{
    if (svc->wanted_by != REASON_NONE) {
        svc->because = svc->wanted_by;
    }
    else {
        svc->because = svc->demand ? svc->demand_by : REASON_KEEP_ALIVE;
    }
    log_message(log, LOG_INFO, "%s: starting", svc->def.label);
    svc->state = STATE_WAITING;
    clear_pending(svc);
    svc->ignore_logged = false;
    return ACT_SPAWN | ACT_CANCEL_TIMERS;
}

static void set_demand(struct service *svc, enum start_reason reason)
{
    if (!svc->demand || reason == REASON_EVENT) {
        svc->demand_by = reason;
    }
    svc->demand = true;
}

static uint32_t settle_idle(struct service *svc)
{
    svc->state = service_disabled(svc) ? STATE_DISABLED : STATE_LOADED;
    clear_pending(svc);
    svc->demand = false;
    svc->killed_by_us = false;
    svc->stop_requested = false;
    svc->ignore_logged = false;
    return ACT_CANCEL_TIMERS;
}

/*
 * When the job may start again. One with a burst counts its starts since the
 * first of them: they are free until the burst is used up, and the next one
 * waits until ThrottleInterval has passed since that first one.
 */
static uint64_t next_start_ms(const struct service *svc)
{
    if (svc->def.start_burst <= 1) {
        return svc->last_start_ms + svc->def.throttle_ms;
    }
    return svc->burst_starts < svc->def.start_burst ? 0
                                                    : svc->burst_start_ms + svc->def.throttle_ms;
}

static void count_start(struct service *svc, uint64_t now_ms)
{
    if (!svc->started || now_ms >= svc->burst_start_ms + svc->def.throttle_ms) {
        svc->burst_start_ms = now_ms;
        svc->burst_starts = 0;
    }
    if (svc->burst_starts < UINT_MAX) {
        svc->burst_starts++;
    }
}

static uint32_t start_or_throttle(struct service *svc, uint64_t now_ms, struct log *log)
{
    uint64_t deadline;

    if (service_disabled(svc)) {
        return settle_idle(svc);
    }
    if (!wanted(svc)) {
        return settle_idle(svc);
    }
    deadline = svc->started ? next_start_ms(svc) : 0;
    if (deadline < svc->pause_until_ms) {
        deadline = svc->pause_until_ms;
    }
    if (now_ms >= deadline) {
        return enter_waiting(svc, log);
    }
    svc->state = STATE_THROTTLED;
    svc->throttle_deadline_ms = deadline;
    svc->ignore_logged = false;
    log_message(log, LOG_NOTE, "%s: throttled for %llu ms", svc->def.label,
                (unsigned long long)(deadline - now_ms));
    return ACT_ARM_THROTTLE;
}

/*
 * The process of a job that was stopped is gone. A start that was asked for
 * meanwhile does not wait for the throttle; KeepAlive and a message do.
 */
static uint32_t after_stop(struct service *svc, uint64_t now_ms, struct log *log)
{
    svc->stop_requested = false;
    svc->killed_by_us = false;
    if (svc->start_now && !svc->halted && !service_disabled(svc)) {
        return enter_waiting(svc, log);
    }
    return start_or_throttle(svc, now_ms, log);
}

static uint32_t record_spawn(struct service *svc, pid_t pid, uint64_t now_ms, bool remove_after,
                             struct log *log)
{
    count_start(svc, now_ms);
    svc->pid = pid;
    svc->pgid = pid;
    svc->group_ended = false;
    svc->starts++;
    svc->set_up = false;
    svc->started = true;
    svc->demand_at_spawn = svc->demand && svc->demand_by == REASON_EVENT;
    svc->set_up_failed = false;
    svc->demand = false;
    svc->last_start_ms = now_ms;
    svc->run_started_ms = now_ms;
    svc->killed_by_us = false;
    svc->ignore_logged = false;
    if (svc->runs < UINT32_MAX) {
        svc->runs++;
    }
    if (remove_after) {
        svc->state = STATE_EXITING;
        svc->stop_requested = true;
        svc->remove_requested = true;
        svc->exit_deadline_ms =
            svc->def.exit_timeout_ms > 0 ? now_ms + svc->def.exit_timeout_ms : 0;
        log_message(log, LOG_NOTE, "%s: removing job pid %d", svc->def.label, (int)pid);
        return ACT_SIGKILL | (svc->exit_deadline_ms > 0 ? ACT_ARM_EXIT_TIMEOUT : 0);
    }
    svc->state = STATE_RUNNING;
    log_message(log, LOG_INFO, "%s: started pid %d", svc->def.label, (int)pid);
    return ACT_CANCEL_TIMERS;
}

static uint32_t handle_spawn_ok(struct service *svc, const struct event_arg *arg, struct log *log)
{
    if (svc->state == STATE_WAITING || svc->state == STATE_SPAWNING) {
        bool remove_after = svc->state == STATE_SPAWNING && svc->remove_requested;

        return record_spawn(svc, arg->pid, arg->now_ms, remove_after, log);
    }
    set_ignored(svc, EV_SPAWN_OK, log);
    return ACT_NONE;
}

/*
 * What may be there again the next time; every other error of a bundle is an
 * answer. EPIPE: something ended xpcproxy before it looked at the bundle.
 */
static bool is_shortage(int error)
{
    return error == ENOMEM || error == EAGAIN || error == EMFILE || error == ENFILE ||
           error == EPIPE;
}

#define SPAWN_FAIL_PAUSE_MS 1000u

/* Without a pause a job that can never start would take all of launchd's time. */
static uint64_t failure_pause_ms(const struct service *svc)
{
    return svc->def.throttle_ms < SPAWN_FAIL_PAUSE_MS ? SPAWN_FAIL_PAUSE_MS : svc->def.throttle_ms;
}

static uint32_t handle_spawn_fail(struct service *svc, const struct event_arg *arg, struct log *log)
{
    bool async = svc->state == STATE_RUNNING || svc->state == STATE_EXITING;
    bool was_exiting = svc->state == STATE_EXITING;

    if (!async && svc->state != STATE_WAITING && svc->state != STATE_SPAWNING) {
        set_ignored(svc, EV_SPAWN_FAIL, log);
        return ACT_NONE;
    }
    if (arg->spawn_step != NULL) {
        bool explained = arg->spawn_reason != NULL && arg->spawn_reason[0] != '\0';
        /* Nobody wants the job any more, or the client of the service has ended. */
        bool late = (was_exiting && svc->remove_requested) ||
                    (svc->def.bundle_path != NULL && arg->error == ESRCH);

        log_message(log, late ? LOG_INFO : LOG_ERROR, "%s: setup failed at %s: %d%s%s%s",
                    svc->def.label, arg->spawn_step, arg->error, explained ? " (" : "",
                    explained ? arg->spawn_reason : "", explained ? ")" : "");
    }
    else {
        log_message(log, LOG_ERROR, "%s: spawn failed: %d", svc->def.label, arg->error);
    }
    if (svc->def.bundle_path != NULL && arg->spawn_step != NULL && !is_shortage(arg->error)) {
        svc->refused = true;
    }
    svc->pause_until_ms = arg->now_ms + failure_pause_ms(svc);
    if (async) {
        bool remove = was_exiting && svc->remove_requested;

        svc->pid = 0;
        svc->pgid = 0;
        svc->set_up_failed = true;
        svc->ignore_logged = false;
        if (svc->runs > 0) {
            svc->runs--;
        }
        if (was_exiting) {
            svc->stop_requested = false;
            svc->remove_requested = false;
            svc->killed_by_us = false;
            if (remove) {
                svc->state = STATE_REMOVED;
                return ACT_FREE | ACT_CANCEL_TIMERS;
            }
            return after_stop(svc, arg->now_ms, log);
        }
    }
    if (service_disabled(svc)) {
        return settle_idle(svc);
    }
    if ((svc->def.keep_alive_after_exit && !svc->def.keep_alive_after_success) ||
        (svc->def.keep_alive_crash_set && !svc->def.keep_alive_crash)) {
        svc->keep_alive_demand = true;
    }
    /* The job has not seen it, and it does not come again as the word of a port does. */
    if (svc->because == REASON_EVENT || (async && svc->demand_at_spawn)) {
        set_demand(svc, REASON_EVENT);
    }
    if (!wanted(svc) && !svc->halted && is_shortage(arg->error) && svc->because != REASON_REQUEST) {
        /* Nobody else would ask again; who asks by hand hears of the shortage. */
        svc->pending_start = true;
        svc->wanted_by = svc->because;
    }
    if (wanted(svc)) {
        svc->state = STATE_THROTTLED;
        svc->throttle_deadline_ms = svc->pause_until_ms;
        svc->started = true;
        svc->last_start_ms = arg->now_ms;
        svc->burst_start_ms = arg->now_ms;
        svc->burst_starts = svc->def.start_burst;
        svc->ignore_logged = false;
        return ACT_ARM_THROTTLE | ACT_CANCEL_TIMERS;
    }
    return settle_idle(svc);
}

/*
 * For KeepAlive. A job that says when it is busy ends well by SIGKILL when it was not: launchd
 * asked for that, or the kernel did it for want of memory. Else the job would come back at once
 * and take the memory again.
 */
static bool is_success(const struct service *svc, const struct exit_record *record)
{
    if (record->signal == SIGKILL && svc->def.transactions.enabled) {
        return (record->by_launchd && !record->timed_out) ||
               (record->reason.space == EXIT_SPACE_JETSAM &&
                record->reason.code == EXIT_JETSAM_IDLE);
    }
    return record->signal == 0 && record->status == 0;
}

static void keep_exit(struct service *svc, const struct event_arg *arg)
{
    struct exit_record record;

    memset(&record, 0, sizeof(record));
    record.pid = svc->pid;
    record.status = arg->signal != 0 ? -1 : arg->status;
    record.signal = arg->signal;
    record.reason = arg->exit;
    record.ran_ms = arg->now_ms - svc->run_started_ms;
    record.at_ms = arg->now_ms;
    record.by_launchd = svc->stop_requested || svc->remove_requested || svc->killed_by_us;
    record.timed_out = svc->killed_by_us;
    exits_add(&svc->exits, &record);
    svc->keep_alive_demand =
        (svc->def.keep_alive_after_exit &&
         is_success(svc, &record) == svc->def.keep_alive_after_success) ||
        (svc->def.keep_alive_crash_set && exits_is_crash(&record) == svc->def.keep_alive_crash);
    if (exits_is_crash(&record) && svc->crashes < UINT32_MAX) {
        svc->crashes++;
    }
}

static uint32_t handle_exit(struct service *svc, const struct event_arg *arg, struct log *log)
{
    bool was_exiting = svc->state == STATE_EXITING;
    uint32_t actions = ACT_NONE;

    if (svc->state != STATE_RUNNING && svc->state != STATE_EXITING) {
        set_ignored(svc, EV_EXIT, log);
        return ACT_NONE;
    }
    if (svc->condition_asked) {
        /* What is known of its paths is from before it ended (demand.c asks again). */
        svc->condition_holds = false;
    }
    if (arg->signal != 0) {
        log_message(log, LOG_NOTE, "%s: exited on signal %d", svc->def.label, arg->signal);
    }
    else {
        log_message(log, LOG_NOTE, "%s: exited with status %d", svc->def.label, arg->status);
    }
    svc->last_exit_ms = arg->now_ms;
    svc->last_status = arg->status;
    svc->last_signal = arg->signal;
    keep_exit(svc, arg);
    if (svc->pgid > 0 && !svc->def.abandon_process_group) {
        svc->dead_pgid = svc->pgid;
        actions |= ACT_KILL_GROUP;
    }
    svc->pid = 0;
    svc->pgid = 0;
    svc->ignore_logged = false;

    /* RemoveAfterExit is stronger than KeepAlive and a start that waits: one process, no more. */
    if (svc->remove_requested || svc->def.remove_after_exit) {
        svc->state = STATE_REMOVED;
        return actions | ACT_FREE | ACT_CANCEL_TIMERS;
    }
    if (svc->def.launch_only_once && svc->runs > 0) {
        svc->spent = true;
        return actions | settle_idle(svc);
    }
    if (was_exiting) {
        return actions | after_stop(svc, arg->now_ms, log);
    }
    return actions | start_or_throttle(svc, arg->now_ms, log);
}

static uint32_t handle_stop(struct service *svc, const struct event_arg *arg, struct log *log)
{
    switch (svc->state) {
    case STATE_LOADED:
        return ACT_NONE;
    case STATE_WAITING:
    case STATE_SPAWNING:
    case STATE_THROTTLED:
        svc->remove_requested = false;
        clear_pending(svc);
        svc->ignore_logged = false;
        if (svc->state == STATE_THROTTLED && wanted(svc)) {
            return ACT_NONE;
        }
        return start_or_throttle(svc, arg->now_ms, log) | ACT_CANCEL_TIMERS;
    case STATE_RUNNING:
        svc->state = STATE_EXITING;
        svc->stop_requested = true;
        svc->remove_requested = false;
        clear_pending(svc);
        svc->ignore_logged = false;
        svc->exit_deadline_ms =
            svc->def.exit_timeout_ms > 0 ? arg->now_ms + svc->def.exit_timeout_ms : 0;
        return ACT_SIGTERM | (svc->exit_deadline_ms > 0 ? ACT_ARM_EXIT_TIMEOUT : ACT_CANCEL_TIMERS);
    case STATE_EXITING:
        clear_pending(svc);
        return ACT_NONE;
    case STATE_DISABLED:
    case STATE_REMOVED:
        set_ignored(svc, EV_STOP, log);
        return ACT_NONE;
    }
    return ACT_NONE;
}

static uint32_t handle_remove(struct service *svc, const struct event_arg *arg, struct log *log)
{
    (void)arg;
    switch (svc->state) {
    case STATE_LOADED:
    case STATE_WAITING:
    case STATE_THROTTLED:
    case STATE_DISABLED:
        svc->remove_requested = true;
        svc->state = STATE_REMOVED;
        svc->ignore_logged = false;
        return ACT_FREE | ACT_CANCEL_TIMERS;
    case STATE_SPAWNING:
        svc->remove_requested = true;
        return ACT_NONE;
    case STATE_RUNNING:
        svc->state = STATE_EXITING;
        svc->stop_requested = true;
        svc->remove_requested = true;
        clear_pending(svc);
        svc->ignore_logged = false;
        svc->exit_deadline_ms =
            svc->def.exit_timeout_ms > 0 ? arg->now_ms + svc->def.exit_timeout_ms : 0;
        return ACT_SIGTERM | (svc->exit_deadline_ms > 0 ? ACT_ARM_EXIT_TIMEOUT : ACT_CANCEL_TIMERS);
    case STATE_EXITING:
        svc->remove_requested = true;
        return ACT_NONE;
    case STATE_REMOVED:
        set_ignored(svc, EV_REMOVE, log);
        return ACT_NONE;
    }
    return ACT_NONE;
}

/*
 * Something waits for the job: a message on one of its ports, a connection, a
 * changed path, a due timer. The first start is immediate; a later one obeys
 * ThrottleInterval, so a job that dies before it takes the message cannot make
 * launchd spin. What stays true until the job runs is remembered as demand, so
 * that a failed spawn or a disabled job does not lose it.
 */
static uint32_t handle_demand(struct service *svc, enum event event, const struct event_arg *arg,
                              struct log *log)
{
    enum start_reason reason = event == EV_MESSAGE ? REASON_MESSAGE : REASON_EVENT;
    bool lasting = event != EV_TIMER;

    if (svc->spent || svc->halted) {
        set_ignored(svc, event, log);
        return ACT_NONE;
    }
    switch (svc->state) {
    case STATE_LOADED:
        svc->wanted_by = reason;
        svc->pending_start = true;
        if (lasting) {
            set_demand(svc, reason);
        }
        return start_or_throttle(svc, arg->now_ms, log);
    case STATE_WAITING:
        /* The start that it waits for is the one for this, too. */
        if (svc->because == REASON_KEEP_ALIVE) {
            svc->because = reason;
        }
        if (lasting) {
            set_demand(svc, reason);
        }
        return ACT_NONE;
    case STATE_SPAWNING:
    case STATE_THROTTLED:
        if (lasting) {
            set_demand(svc, reason);
        }
        svc->wanted_by = reason;
        svc->pending_start = true;
        return ACT_NONE;
    case STATE_RUNNING:
    case STATE_EXITING:
        svc->wanted_by = reason;
        svc->pending_start = true;
        return ACT_NONE;
    case STATE_DISABLED:
        if (lasting) {
            set_demand(svc, reason);
        }
        set_ignored(svc, event, log);
        return ACT_NONE;
    case STATE_REMOVED:
        set_ignored(svc, event, log);
        return ACT_NONE;
    }
    return ACT_NONE;
}

uint32_t service_event(struct service *svc, enum event event, const struct event_arg *arg,
                       struct log *log)
{
    static const struct event_arg zero_arg;

    if (arg == NULL) {
        arg = &zero_arg;
    }
    switch (event) {
    case EV_LOAD:
        set_ignored(svc, event, log);
        return ACT_NONE;
    case EV_START:
        if (svc->halted) {
            set_ignored(svc, event, log);
            return ACT_NONE;
        }
        if (svc->state != STATE_DISABLED && svc->state != STATE_REMOVED) {
            svc->wanted_by = arg->reason != REASON_NONE ? arg->reason : REASON_REQUEST;
        }
        switch (svc->state) {
        case STATE_LOADED:
            if (svc->spent) {
                clear_pending(svc);
                set_ignored(svc, event, log);
                return ACT_NONE;
            }
            return enter_waiting(svc, log);
        case STATE_WAITING:
            return ACT_NONE;
        case STATE_SPAWNING:
            svc->state = STATE_WAITING;
            svc->pending_start = true;
            svc->ignore_logged = false;
            return ACT_CANCEL_TIMERS;
        case STATE_RUNNING:
            svc->pending_start = true;
            return ACT_NONE;
        case STATE_EXITING:
            svc->start_now = true;
            return ACT_NONE;
        case STATE_THROTTLED:
            return enter_waiting(svc, log);
        case STATE_DISABLED:
        case STATE_REMOVED:
            set_ignored(svc, event, log);
            return ACT_NONE;
        }
        return ACT_NONE;
    case EV_SPAWN_OK:
        return handle_spawn_ok(svc, arg, log);
    case EV_SPAWN_FAIL:
        return handle_spawn_fail(svc, arg, log);
    case EV_EXIT:
        return handle_exit(svc, arg, log);
    case EV_STOP:
        return handle_stop(svc, arg, log);
    case EV_SIGTERM_TIMEOUT:
        if (svc->state == STATE_EXITING) {
            if (!svc->killed_by_us) {
                log_message(log, LOG_NOTE, "%s: did not exit on SIGTERM; sending SIGKILL",
                            svc->def.label);
                svc->killed_by_us = true;
            }
            /* The kill is final; what is left to do comes with the exit. */
            svc->exit_deadline_ms = 0;
            svc->ignore_logged = false;
            return ACT_SIGKILL;
        }
        set_ignored(svc, event, log);
        return ACT_NONE;
    case EV_THROTTLE_EXPIRED:
        if (svc->state == STATE_THROTTLED) {
            if (!service_disabled(svc) && wanted(svc)) {
                return enter_waiting(svc, log);
            }
            return settle_idle(svc);
        }
        set_ignored(svc, event, log);
        return ACT_NONE;
    case EV_CHECK_IN:
        if (svc->state == STATE_RUNNING) {
            svc->ignore_logged = false;
            return ACT_NONE;
        }
        set_ignored(svc, event, log);
        return ACT_NONE;
    case EV_MESSAGE:
    case EV_SOCKET:
    case EV_TIMER:
    case EV_PATH:
    case EV_STREAM:
        return handle_demand(svc, event, arg, log);
    case EV_KEEPALIVE:
        svc->condition_holds = arg->holds;
        if (svc->spent) {
            return ACT_NONE;
        }
        switch (svc->state) {
        case STATE_LOADED:
            return arg->holds && !svc->halted ? start_or_throttle(svc, arg->now_ms, log) : ACT_NONE;
        case STATE_WAITING:
            /* Another reason for the start is still one. */
            return svc->because != REASON_KEEP_ALIVE || wanted(svc) ? ACT_NONE : settle_idle(svc);
        case STATE_THROTTLED:
            return wanted(svc) ? ACT_NONE : settle_idle(svc);
        case STATE_SPAWNING:
        case STATE_RUNNING:
        case STATE_EXITING:
        case STATE_DISABLED:
        case STATE_REMOVED:
            return ACT_NONE; /* it is looked at when the job could start */
        }
        return ACT_NONE;
    case EV_JOB_ENABLE:
        if (svc->state == STATE_DISABLED && !svc->refused) {
            svc->disabled_flag = false;
            svc->disabled_by_override = false;
            svc->def.disabled = false;
            svc->ignore_logged = false;
            svc->state = STATE_LOADED;
            if (svc->spent) {
                return ACT_NONE;
            }
            if (svc->def.run_at_load || wanted(svc)) {
                /* A condition that holds is a reason only as long as it holds. */
                if (svc->def.run_at_load) {
                    svc->wanted_by = REASON_LOAD;
                    svc->pending_start = true;
                }
                return start_or_throttle(svc, arg->now_ms, log);
            }
            return ACT_NONE;
        }
        if (svc->state == STATE_REMOVED || svc->refused) {
            set_ignored(svc, event, log);
            return ACT_NONE;
        }
        /* It may have been disabled while its process ran. */
        svc->disabled_flag = false;
        svc->disabled_by_override = false;
        svc->def.disabled = false;
        svc->ignore_logged = false;
        return ACT_NONE;
    case EV_JOB_DISABLE:
        switch (svc->state) {
        case STATE_LOADED:
            svc->disabled_flag = true;
            clear_pending(svc);
            svc->state = STATE_DISABLED;
            svc->ignore_logged = false;
            return ACT_CANCEL_TIMERS;
        case STATE_WAITING:
            svc->disabled_flag = true;
            clear_pending(svc);
            svc->state = STATE_DISABLED;
            svc->ignore_logged = false;
            return ACT_CANCEL_TIMERS;
        case STATE_SPAWNING:
        case STATE_RUNNING:
        case STATE_EXITING:
            svc->disabled_flag = true;
            svc->ignore_logged = false;
            return ACT_NONE;
        case STATE_THROTTLED:
            svc->disabled_flag = true;
            clear_pending(svc);
            svc->state = STATE_DISABLED;
            svc->ignore_logged = false;
            return ACT_CANCEL_TIMERS;
        case STATE_DISABLED:
            svc->disabled_flag = true;
            svc->ignore_logged = false;
            return ACT_NONE;
        case STATE_REMOVED:
            set_ignored(svc, event, log);
            return ACT_NONE;
        }
        return ACT_NONE;
    case EV_REMOVE:
        return handle_remove(svc, arg, log);
    case EV_SHUTDOWN:
        svc->halted = true;
        return handle_stop(svc, arg, log);
    case EV_UNKNOWN:
    case EV_COUNT:
        set_ignored(svc, EV_UNKNOWN, log);
        return ACT_NONE;
    }
    return ACT_NONE;
}

uint64_t service_next_deadline(const struct service *svc)
{
    if (svc->state == STATE_THROTTLED) {
        return svc->throttle_deadline_ms;
    }
    if (svc->state == STATE_EXITING && svc->exit_deadline_ms > 0) {
        return svc->exit_deadline_ms;
    }
    return 0;
}
