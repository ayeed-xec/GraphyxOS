/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Builds the spawn request for one job from its definition: the inherited
 * environment taken from the platform, the variables of the job's domain over it
 * and the job's EnvironmentVariables over both, PATH defaulting to DEFAULT_PATH
 * when nothing sets it, and XPC_SERVICE_NAME, which nothing replaces: xpc_main in
 * the job relies on it.
 */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define SERVICE_NAME_VARIABLE "XPC_SERVICE_NAME="

static bool names(const char *entry, const char *variable)
{
    size_t n = strlen(variable);

    return strncmp(entry, variable, n) == 0 && entry[n] == '=';
}

/* What xpcproxy sets from the account of a user's job, unless the job says it. */
static bool is_of_account(const char *entry)
{
    return names(entry, "HOME") || names(entry, "USER") || names(entry, "LOGNAME") ||
           names(entry, "SHELL");
}

static size_t count_entries(const char *const *entries)
{
    size_t count = 0;

    while (entries != NULL && entries[count] != NULL) {
        count++;
    }
    return count;
}

void spawn_request_free(const struct alloc *mem, struct spawn_request *req)
{
    mem->free(mem->ctx, req->envp);
    memset(req, 0, sizeof(*req));
}

static int build_environment(const struct platform *platform, const struct service *service,
                             bool for_user, char ***envp)
{
    const struct alloc mem = platform_alloc(platform);
    const struct definition *def = &service->def;
    const struct environment *domain =
        service->domain != NULL ? &service->domain->environment : NULL;
    const char *const *inherited =
        platform->environ != NULL ? platform->environ(platform->ctx) : NULL;
    size_t ninherited = count_entries(inherited);
    char name[sizeof(SERVICE_NAME_VARIABLE) + LABEL_MAX] = SERVICE_NAME_VARIABLE;
    const char **layers;
    const char **own;
    size_t n = 0;
    int error;

    /* Two lists in one block: base and the job's own, each with one entry more and NULL. */
    layers = mem.alloc(mem.ctx, (ninherited + 2 + def->nenvp + 2) * sizeof(*layers));
    if (layers == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < ninherited; i++) {
        if (!for_user || !is_of_account(inherited[i])) {
            layers[n++] = inherited[i];
        }
    }
    /* In the base the first entry with a name counts, in the others the last one. */
    layers[n++] = "PATH=" DEFAULT_PATH;
    layers[n++] = NULL;
    own = layers + n;
    n = 0;
    for (size_t i = 0; i < def->nenvp; i++) {
        own[n++] = def->envp[i];
    }
    strcat(name, def->label);
    own[n++] = name;
    own[n] = NULL;
    error = environment_merge(&mem, layers, &domain, domain != NULL ? 1 : 0, own, envp);
    mem.free(mem.ctx, layers);
    return error;
}

int spawn_request_build(const struct platform *platform, const struct service *service,
                        struct spawn_request *req)
{
    const struct definition *def = &service->def;
    const struct domain *domain = service->domain;
    int error;

    memset(req, 0, sizeof(*req));
    req->for_user = domain != NULL && (domain->kind == DOMAIN_USER || domain->kind == DOMAIN_GUI);
    error = build_environment(platform, service, req->for_user, &req->envp);
    if (error != 0) {
        return error;
    }

    req->new_session = true;
    req->new_pgroup = false;
    req->argv = def->argv;
    req->program = def->program;
    req->working_directory = def->working_directory;
    req->root_directory = def->root_directory;
    req->umask_set = def->umask_set;
    req->umask_value = def->umask_value;
    req->user_set = def->user_set;
    req->uid = def->uid;
    req->group_set = def->group_set;
    req->gid = def->gid;
    req->init_groups = def->init_groups;
    req->user_name = def->user_name;
    req->stdin_path = def->stdin_path;
    req->stdout_path = def->stdout_path;
    req->stderr_path = def->stderr_path;
    memcpy(req->limits, def->limits, sizeof(req->limits));
    req->nice_set = def->nice_set;
    req->nice_value = def->nice_value;
    req->process_type = def->process_type;
    req->track_flags = transaction_track_flags(&def->transactions);
    req->idle_s = def->transactions.idle_s;
    req->low_priority_io = def->low_priority_io;
    req->low_priority_background_io = def->low_priority_background_io;
    req->coalition = service->coalition;
    if (req->for_user) {
        req->user_set = true;
        req->uid = domain->owner.uid;
        req->bootstrap_port = domain->port;
    }
    return 0;
}
