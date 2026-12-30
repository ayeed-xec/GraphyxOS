/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "fake_platform.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *fake_alloc(void *ctx, size_t size)
{
    struct fake_platform *f = ctx;
    void *p;

    f->alloc_calls++;
    if (f->fail_at > 0 && f->alloc_calls == f->fail_at) {
        f->failed_allocs++;
        return NULL;
    }
    p = malloc(size == 0 ? 1 : size);
    if (p != NULL) {
        f->live++;
    }
    return p;
}

static void *fake_realloc(void *ctx, void *ptr, size_t size)
{
    struct fake_platform *f = ctx;
    void *p;

    f->alloc_calls++;
    if (f->fail_at > 0 && f->alloc_calls == f->fail_at) {
        f->failed_allocs++;
        return NULL;
    }
    p = realloc(ptr, size == 0 ? 1 : size);
    if (p != NULL && ptr == NULL) {
        f->live++;
    }
    return p;
}

static void fake_free(void *ctx, void *ptr)
{
    struct fake_platform *f = ctx;

    if (ptr != NULL) {
        f->live--;
        free(ptr);
    }
}

static uint64_t fake_clock(void *ctx)
{
    struct fake_platform *f = ctx;

    return f->now_ms;
}

static uint64_t fake_realtime(void *ctx)
{
    struct fake_platform *f = ctx;

    return 1700000000000ull + f->now_ms;
}

static void fake_console(void *ctx, const char *line, size_t length)
{
    struct fake_platform *f = ctx;

    if (f->nlogs < FAKE_MAX_LOGS) {
        struct fake_log *entry = &f->logs[f->nlogs++];

        entry->level = LOG_INFO;
        if (length >= sizeof(entry->line)) {
            length = sizeof(entry->line) - 1;
        }
        memcpy(entry->line, line, length);
        entry->line[length] = '\0';
    }
}

static void fake_log_write(void *ctx, enum log_level level, const char *line, size_t length)
{
    struct fake_platform *f = ctx;

    if (f->nlogs >= FAKE_MAX_LOGS) {
        f->dropped_logs++;
        return;
    }
    if (length >= sizeof(f->logs[0].line)) {
        length = sizeof(f->logs[0].line) - 1;
    }
    f->logs[f->nlogs].level = level;
    memcpy(f->logs[f->nlogs].line, line, length);
    f->logs[f->nlogs].line[length] = '\0';
    f->nlogs++;
}

static int fake_plist_read(void *ctx, const char *path, size_t cap, unsigned char **bytes,
                           size_t *length)
{
    struct fake_platform *f = ctx;
    size_t i;

    for (i = 0; i < f->nfiles; i++) {
        struct fake_file *file = &f->files[i];

        if (strcmp(file->path, path) != 0) {
            continue;
        }
        if (!file->present) {
            return ENOENT;
        }
        if (file->read_error != 0) {
            return file->read_error;
        }
        if (file->size > cap) {
            return EFBIG;
        }
        *bytes = fake_alloc(f, file->size == 0 ? 1 : file->size);
        if (*bytes == NULL) {
            return ENOMEM;
        }
        memcpy(*bytes, file->data, file->size);
        *length = file->size;
        return 0;
    }
    return ENOENT;
}

static int fake_jobs_dir(void *ctx, int (*callback)(void *cb_ctx, const struct dir_entry *entry),
                         void *cb_ctx, const char *path)
{
    struct fake_platform *f = ctx;
    size_t i;
    int r = 0;

    for (i = 0; i < f->nentries; i++) {
        struct fake_entry *e = &f->entries[i];
        struct dir_entry out;

        if (strcmp(e->dir, path) != 0) {
            continue;
        }
        out.name = e->name;
        out.type = e->type;
        out.uid = e->uid;
        out.gid = e->gid;
        out.mode = e->mode;
        out.size = e->size;
        r = callback(cb_ctx, &out);
        if (r != 0) {
            return r;
        }
    }
    return r;
}

static int fake_user_lookup(void *ctx, const char *name, uid_t *uid, gid_t *gid)
{
    struct fake_platform *f = ctx;
    size_t i;

    for (i = 0; i < f->nusers; i++) {
        if (strcmp(f->users[i].name, name) == 0) {
            *uid = f->users[i].uid;
            *gid = f->users[i].gid;
            return 0;
        }
    }
    return ENOENT;
}

static int fake_group_lookup(void *ctx, const char *name, gid_t *gid)
{
    struct fake_platform *f = ctx;
    size_t i;

    for (i = 0; i < f->ngroups; i++) {
        if (strcmp(f->groups[i].name, name) == 0) {
            *gid = f->groups[i].gid;
            return 0;
        }
    }
    return ENOENT;
}

static void fake_wait_events(void *ctx, uint32_t events, int timeout_ms, uint32_t *woken)
{
    struct fake_platform *f = ctx;

    (void)events;
    f->last_wait_ms = timeout_ms;
    if (f->release_channels_on_wait && f->channels_open > 0) {
        f->channels_open = 0;
        *woken = WAKE_SOCKET;
        return;
    }
    if (f->wake_mask != 0) {
        *woken = f->wake_mask;
        f->wake_mask = 0;
        f->now_ms += f->advance_on_wake_ms;
    }
    else {
        *woken = 0;
        if (timeout_ms > 0) {
            f->now_ms += (uint64_t)timeout_ms;
        }
    }
}

static int fake_next_signal(void *ctx)
{
    struct fake_platform *f = ctx;
    int sig;

    if (f->signal_pos >= f->nsignals) {
        return 0;
    }
    sig = f->signals[f->signal_pos++];
    return sig;
}

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static int fake_spawn(void *ctx, const struct spawn_request *req, pid_t *pid)
{
    struct fake_platform *f = ctx;
    struct fake_child *c;

    f->spawn_calls++;
    if (f->spawn_error != 0) {
        return f->spawn_error;
    }
    if (f->channel_limit > 0 && f->channels_open >= f->channel_limit) {
        return EMFILE;
    }
    if (req->new_session && req->new_pgroup) {
        return EPERM;
    }
    if (f->nchildren >= FAKE_MAX_CHILDREN) {
        return EAGAIN;
    }
    c = &f->children[f->nchildren++];
    c->pid = f->next_pid++;
    c->status = 0;
    c->exited = false;
    c->reaped = false;
    *pid = c->pid;
    f->channels_open++;
    copy_str(f->last_program, sizeof(f->last_program), req->program);
    f->last_new_session = req->new_session;
    f->last_new_pgroup = req->new_pgroup;
    f->last_argc = 0;
    if (req->argv != NULL) {
        while (req->argv[f->last_argc] != NULL && f->last_argc < 4) {
            copy_str(f->last_argv[f->last_argc], sizeof(f->last_argv[0]), req->argv[f->last_argc]);
            f->last_argc++;
        }
    }
    f->last_envc = 0;
    if (req->envp != NULL) {
        while (req->envp[f->last_envc] != NULL && f->last_envc < FAKE_MAX_ENV) {
            copy_str(f->last_env[f->last_envc], sizeof(f->last_env[0]), req->envp[f->last_envc]);
            f->last_envc++;
        }
    }
    f->last_umask_set = req->umask_set;
    f->last_umask = req->umask_value;
    f->last_nice_set = req->nice_set;
    f->last_nice = req->nice_value;
    copy_str(f->last_workdir, sizeof(f->last_workdir), req->working_directory);
    copy_str(f->last_stdout, sizeof(f->last_stdout), req->stdout_path);
    f->last_user_set = req->user_set;
    f->last_uid = req->uid;
    f->last_gid = req->gid;
    f->last_init_groups = req->init_groups;
    f->last_proc_type = req->process_type;
    return 0;
}

static int fake_kill_pid(void *ctx, pid_t pid, int sig)
{
    struct fake_platform *f = ctx;

    if (f->nkills < FAKE_MAX_KILLS) {
        f->kills[f->nkills].group = false;
        f->kills[f->nkills].id = pid;
        f->kills[f->nkills].sig = sig;
        f->nkills++;
    }
    return 0;
}

static int fake_kill_group(void *ctx, pid_t pgid, int sig)
{
    struct fake_platform *f = ctx;

    if (f->nkills < FAKE_MAX_KILLS) {
        f->kills[f->nkills].group = true;
        f->kills[f->nkills].id = pgid;
        f->kills[f->nkills].sig = sig;
        f->nkills++;
    }
    return 0;
}

static int fake_ignore_signal(void *ctx, int sig)
{
    struct fake_platform *f = ctx;

    if (f->ignore_error_sig == sig) {
        return EPERM;
    }
    if (f->nignored_signals < sizeof(f->ignored_signals) / sizeof(f->ignored_signals[0])) {
        f->ignored_signals[f->nignored_signals++] = sig;
    }
    if (sig == SIGCHLD) {
        /* xnu sets P_NOCLDWAIT and reaps children itself. */
        f->sigchld_ignored = true;
    }
    return 0;
}

static int fake_reap(void *ctx, pid_t *pid, int *status)
{
    struct fake_platform *f = ctx;
    size_t i;

    if (f->sigchld_ignored) {
        return 0;
    }
    for (i = 0; i < f->nchildren; i++) {
        struct fake_child *c = &f->children[i];

        if (c->exited && !c->reaped) {
            c->reaped = true;
            *pid = c->pid;
            *status = c->status;
            return 1;
        }
    }
    return 0;
}

static int fake_set_pgid(void *ctx, pid_t pid, pid_t pgid)
{
    (void)ctx;
    (void)pid;
    (void)pgid;
    return 0;
}

static int fake_sysctl_initproc(void *ctx)
{
    struct fake_platform *f = ctx;

    f->initproc_spawned_calls++;
    return 0;
}

static void fake_exit(void *ctx, int status)
{
    struct fake_platform *f = ctx;

    f->exit_calls++;
    f->exit_status = status;
}

static const char *const *fake_environ(void *ctx)
{
    struct fake_platform *f = ctx;

    return f->env_base[0] == NULL ? NULL : f->env_base;
}

static int fake_spawn_failure(void *ctx, pid_t pid, const char **step, int *error)
{
    struct fake_platform *f = ctx;

    (void)pid;
    if (!f->setup_fail_pending) {
        return 0;
    }
    f->setup_fail_pending = false;
    if (step != NULL) {
        *step = f->setup_step != NULL ? f->setup_step : "request";
    }
    if (error != NULL) {
        *error = f->setup_error;
    }
    return 1;
}

void fake_platform_init(struct fake_platform *f)
{
    memset(f, 0, sizeof(*f));
    f->p.ctx = f;
    f->p.alloc = fake_alloc;
    f->p.realloc = fake_realloc;
    f->p.free = fake_free;
    f->p.clock_monotonic_ms = fake_clock;
    f->p.clock_realtime_ms = fake_realtime;
    f->p.console_write = fake_console;
    f->p.log_write = fake_log_write;
    f->p.plist_read = fake_plist_read;
    f->p.jobs_read_dir = fake_jobs_dir;
    f->p.user_lookup = fake_user_lookup;
    f->p.group_lookup = fake_group_lookup;
    f->p.wait_events = fake_wait_events;
    f->p.next_signal = fake_next_signal;
    f->p.ignore_signal = fake_ignore_signal;
    f->p.spawn_job = fake_spawn;
    f->p.spawn_failure = fake_spawn_failure;
    f->p.kill_pid = fake_kill_pid;
    f->p.kill_group = fake_kill_group;
    f->p.reap = fake_reap;
    f->p.set_pgid = fake_set_pgid;
    f->p.sysctl_initproc_spawned = fake_sysctl_initproc;
    f->p.exit = fake_exit;
    f->p.environ = fake_environ;
    f->next_pid = 100;
}

void fake_platform_free(struct fake_platform *f)
{
    f->p = (struct platform){0};
}

void fake_add_raw_file(struct fake_platform *f, const char *path, const unsigned char *data,
                       size_t size)
{
    struct fake_file *file;

    if (f->nfiles >= FAKE_MAX_FILES) {
        return;
    }
    file = &f->files[f->nfiles++];
    memset(file, 0, sizeof(*file));
    copy_str(file->path, sizeof(file->path), path);
    if (size > sizeof(file->data)) {
        size = sizeof(file->data);
    }
    memcpy(file->data, data, size);
    file->size = size;
    file->present = true;
}

void fake_add_file(struct fake_platform *f, const char *path, const char *text)
{
    fake_add_raw_file(f, path, (const unsigned char *)text, strlen(text));
}

void fake_add_entry(struct fake_platform *f, const char *dir, const char *name,
                    enum dir_entry_type type, uid_t uid, gid_t gid, uint32_t mode, uint64_t size)
{
    struct fake_entry *e;

    if (f->nentries >= FAKE_MAX_ENTRIES) {
        return;
    }
    e = &f->entries[f->nentries++];
    memset(e, 0, sizeof(*e));
    copy_str(e->dir, sizeof(e->dir), dir);
    copy_str(e->name, sizeof(e->name), name);
    e->type = type;
    e->uid = uid;
    e->gid = gid;
    e->mode = mode;
    e->size = size;
}

void fake_add_root_entry(struct fake_platform *f, const char *dir, const char *name,
                         enum dir_entry_type type, uint32_t mode, uint64_t size)
{
    fake_add_entry(f, dir, name, type, 0, 0, mode, size);
}

void fake_add_signal(struct fake_platform *f, int sig)
{
    if (f->nsignals < FAKE_MAX_SIGNALS) {
        f->signals[f->nsignals++] = sig;
    }
}

void fake_add_user(struct fake_platform *f, const char *name, uid_t uid, gid_t gid)
{
    if (f->nusers < sizeof(f->users) / sizeof(f->users[0])) {
        copy_str(f->users[f->nusers].name, sizeof(f->users[0].name), name);
        f->users[f->nusers].uid = uid;
        f->users[f->nusers].gid = gid;
        f->nusers++;
    }
}

void fake_add_group(struct fake_platform *f, const char *name, gid_t gid)
{
    if (f->ngroups < sizeof(f->groups) / sizeof(f->groups[0])) {
        copy_str(f->groups[f->ngroups].name, sizeof(f->groups[0].name), name);
        f->groups[f->ngroups].gid = gid;
        f->ngroups++;
    }
}

void fake_exit_child(struct fake_platform *f, pid_t pid, int status)
{
    size_t i;

    for (i = 0; i < f->nchildren; i++) {
        if (f->children[i].pid == pid) {
            f->children[i].status = status;
            f->children[i].exited = true;
            if (f->sigchld_ignored) {
                f->children[i].reaped = true;
            }
            return;
        }
    }
}

pid_t fake_last_child(struct fake_platform *f)
{
    if (f->nchildren == 0) {
        return 0;
    }
    return f->children[f->nchildren - 1].pid;
}

size_t fake_log_count_with(const struct fake_platform *f, const char *needle)
{
    size_t i, n = 0;

    for (i = 0; i < f->nlogs; i++) {
        if (strstr(f->logs[i].line, needle) != NULL) {
            n++;
        }
    }
    return n;
}

size_t fake_kill_count(const struct fake_platform *f, int sig, bool group)
{
    size_t i, n = 0;

    for (i = 0; i < f->nkills; i++) {
        if (f->kills[i].sig == sig && f->kills[i].group == group) {
            n++;
        }
    }
    return n;
}
