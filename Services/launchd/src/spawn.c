/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Builds the spawn request for one job from its definition: the inherited
 * environment taken from the platform, with the job's EnvironmentVariables
 * replacing entries of the same name, PATH defaulting to DEFAULT_PATH when
 * neither sets it, and XPC_SERVICE_NAME, which nothing replaces: xpc_main in
 * the job relies on it.
 */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define ENV_MAX (MAX_ENV * 2)
#define SERVICE_NAME_VARIABLE "XPC_SERVICE_NAME="

static char *env_dup(const struct alloc *mem, const char *s)
{
    size_t len = strlen(s);
    char *out;

    if (len + 1 > MAX_STRING) {
        return NULL;
    }
    out = mem->alloc(mem->ctx, len + 1);
    if (out != NULL) {
        memcpy(out, s, len + 1);
    }
    return out;
}

static bool overrides(const struct definition *def, const char *entry)
{
    size_t n = strcspn(entry, "=");
    size_t i;

    for (i = 0; i < def->nenvp; i++) {
        if (strncmp(def->envp[i], entry, n) == 0 && def->envp[i][n] == '=') {
            return true;
        }
    }
    return false;
}

static bool is_service_name(const char *entry)
{
    return strncmp(entry, SERVICE_NAME_VARIABLE, sizeof(SERVICE_NAME_VARIABLE) - 1) == 0;
}

static bool has_path(char *const *envp, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        if (strncmp(envp[i], "PATH=", 5) == 0) {
            return true;
        }
    }
    return false;
}

void spawn_request_free(const struct alloc *mem, struct spawn_request *req)
{
    size_t i;

    if (req->envp != NULL) {
        for (i = 0; req->envp[i] != NULL; i++) {
            mem->free(mem->ctx, req->envp[i]);
        }
        mem->free(mem->ctx, req->envp);
    }
    memset(req, 0, sizeof(*req));
}

int spawn_request_build(const struct platform *platform, const struct definition *def,
                        struct spawn_request *req)
{
    const struct alloc mem = platform_alloc(platform);
    const char *const *base = platform->environ != NULL ? platform->environ(platform->ctx) : NULL;
    size_t nbase = 0, count = 0, i;
    char **envp;
    int error = 0;

    memset(req, 0, sizeof(*req));
    if (base != NULL) {
        while (base[nbase] != NULL && nbase < ENV_MAX) {
            nbase++;
        }
    }
    envp = mem.alloc(mem.ctx, (ENV_MAX + 2) * sizeof(char *));
    if (envp == NULL) {
        return ENOMEM;
    }
    envp[0] = NULL;
    req->envp = envp;
    for (i = 0; i < nbase; i++) {
        if (overrides(def, base[i]) || is_service_name(base[i])) {
            continue;
        }
        if (count >= ENV_MAX) {
            error = E2BIG;
            goto fail;
        }
        envp[count] = env_dup(&mem, base[i]);
        if (envp[count] == NULL) {
            error = ENOMEM;
            goto fail;
        }
        count++;
        envp[count] = NULL;
    }
    for (i = 0; i < def->nenvp; i++) {
        if (is_service_name(def->envp[i])) {
            continue;
        }
        if (count >= ENV_MAX) {
            error = E2BIG;
            goto fail;
        }
        envp[count] = env_dup(&mem, def->envp[i]);
        if (envp[count] == NULL) {
            error = ENOMEM;
            goto fail;
        }
        count++;
        envp[count] = NULL;
    }
    if (!has_path(envp, count)) {
        if (count >= ENV_MAX) {
            error = E2BIG;
            goto fail;
        }
        envp[count] = env_dup(&mem, "PATH=" DEFAULT_PATH);
        if (envp[count] == NULL) {
            error = ENOMEM;
            goto fail;
        }
        count++;
        envp[count] = NULL;
    }
    {
        char entry[sizeof(SERVICE_NAME_VARIABLE) + LABEL_MAX];

        if (count >= ENV_MAX) {
            error = E2BIG;
            goto fail;
        }
        memcpy(entry, SERVICE_NAME_VARIABLE, sizeof(SERVICE_NAME_VARIABLE));
        strcat(entry, def->label);
        envp[count] = env_dup(&mem, entry);
        if (envp[count] == NULL) {
            error = ENOMEM;
            goto fail;
        }
        count++;
        envp[count] = NULL;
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
    return 0;

fail:
    spawn_request_free(&mem, req);
    return error;
}
