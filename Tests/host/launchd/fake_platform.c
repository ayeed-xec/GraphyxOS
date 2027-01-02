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
    if (f->fail_at > 0 &&
        (f->alloc_calls == f->fail_at || (f->fail_sticky && f->alloc_calls > f->fail_at))) {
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
    if (f->fail_at > 0 &&
        (f->alloc_calls == f->fail_at || (f->fail_sticky && f->alloc_calls > f->fail_at))) {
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

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static void fake_descriptor_close(void *ctx, int descriptor);

static uint64_t fake_realtime(void *ctx)
{
    const struct fake_platform *f = ctx;

    return f->realtime_ms + f->now_ms + f->asleep_ms;
}

static uint64_t fake_continuous(void *ctx)
{
    const struct fake_platform *f = ctx;

    return f->now_ms + f->asleep_ms;
}

/* ---- helpers, sockets, clocks and mounts ---- */

static struct fake_helper *helper_at(struct fake_platform *f, int channel)
{
    if (channel < 1 || (size_t)channel > f->nhelpers || !f->helpers[channel - 1].open) {
        abort();
    }
    return &f->helpers[channel - 1];
}

/* Not through fake_alloc: this memory is not launchd's. */
static void append(unsigned char **to, size_t *length, const void *bytes, size_t count)
{
    unsigned char *grown = realloc(*to, *length + count + 1);

    if (grown == NULL) {
        abort();
    }
    if (count != 0) {
        memcpy(grown + *length, bytes, count);
    }
    *to = grown;
    *length += count;
}

static int fake_helper_start(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    struct fake_platform *f = ctx;
    struct fake_helper *h;
    struct fake_child *c;
    int error = f->helper_error;

    f->helper_error = 0;
    if (error != 0) {
        return error;
    }
    if (f->nhelpers == FAKE_MAX_HELPERS || f->nchildren == FAKE_MAX_CHILDREN) {
        return EAGAIN;
    }
    h = &f->helpers[f->nhelpers++];
    memset(h, 0, sizeof(*h));
    copy_str(h->name, sizeof(h->name), name);
    h->uid = uid;
    h->pid = f->next_pid++;
    h->open = true;
    h->takes = SIZE_MAX;
    c = &f->children[f->nchildren++];
    memset(c, 0, sizeof(*c));
    c->pid = h->pid;
    *channel = (int)f->nhelpers;
    *pid = h->pid;
    return 0;
}

static int fake_helper_send(void *ctx, int channel, const void *bytes, size_t length, size_t *sent)
{
    struct fake_helper *h = helper_at(ctx, channel);

    *sent = 0;
    if (h->ended) {
        return EPIPE;
    }
    *sent = length < h->takes ? length : h->takes;
    append(&h->sent, &h->nsent, bytes, *sent);
    if (h->takes != SIZE_MAX) {
        h->takes -= *sent;
    }
    return 0;
}

static int fake_helper_receive(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                               int *descriptors, size_t *count)
{
    struct fake_helper *h = helper_at(ctx, channel);
    size_t n = h->nsaid < cap ? h->nsaid : cap;
    size_t room = count != NULL ? *count : 0;

    *length = 0;
    if (count != NULL) {
        *count = 0;
    }
    if (n == 0) {
        return h->ended ? EPIPE : EAGAIN;
    }
    memcpy(bytes, h->said, n);
    memmove(h->said, h->said + n, h->nsaid - n);
    h->nsaid -= n;
    *length = n;
    for (size_t i = 0; i < h->ndescriptors; i++) {
        if (i < room) {
            descriptors[(*count)++] = h->descriptors[i];
        }
        else {
            /* The kernel drops what finds no room. */
            fake_descriptor_close(ctx, h->descriptors[i]);
        }
    }
    h->ndescriptors = 0;
    return 0;
}

static void fake_helper_close(void *ctx, int channel)
{
    struct fake_helper *h = helper_at(ctx, channel);

    for (size_t i = 0; i < h->ndescriptors; i++) {
        fake_descriptor_close(ctx, h->descriptors[i]);
    }
    h->ndescriptors = 0;
    h->nsaid = 0;
    h->open = false;
}

static int fake_next_helper_ready(void *ctx, int *channel)
{
    struct fake_platform *f = ctx;

    /* In turns, so that a test does not depend on one order. */
    for (size_t i = 0; i < f->nhelpers; i++) {
        size_t at = (f->next_ready + i) % f->nhelpers;
        const struct fake_helper *h = &f->helpers[at];

        if (h->open && (h->nsaid != 0 || h->ended)) {
            f->next_ready = at + 1;
            *channel = (int)at + 1;
            return 1;
        }
    }
    return 0;
}

struct fake_helper *fake_helper_of(struct fake_platform *f, const char *name)
{
    for (size_t i = f->nhelpers; i-- > 0;) {
        if (strcmp(f->helpers[i].name, name) == 0) {
            return &f->helpers[i];
        }
    }
    return NULL;
}

void fake_helper_says(struct fake_platform *f, struct fake_helper *h, const void *bytes,
                      size_t length, size_t ndescriptors)
{
    append(&h->said, &h->nsaid, bytes, length);
    for (size_t i = 0; i < ndescriptors; i++) {
        size_t at = 0;

        while (at < FAKE_MAX_DESCRIPTORS && f->descriptors[at]) {
            at++;
        }
        if (at == FAKE_MAX_DESCRIPTORS || h->ndescriptors == 64) {
            abort();
        }
        f->descriptors[at] = true;
        f->ndescriptors++;
        h->descriptors[h->ndescriptors++] = FAKE_FIRST_DESCRIPTOR + (int)at;
    }
}

void fake_helper_ends(struct fake_platform *f, struct fake_helper *h, int status)
{
    h->ended = true;
    fake_exit_child(f, h->pid, status);
}

static size_t descriptor_at(const struct fake_platform *f, int descriptor)
{
    size_t at = (size_t)(descriptor - FAKE_FIRST_DESCRIPTOR);

    if (at >= FAKE_MAX_DESCRIPTORS || !f->descriptors[at]) {
        abort(); /* not open: launchd closed it twice, or it never was one */
    }
    return at;
}

static void fake_descriptor_close(void *ctx, int descriptor)
{
    struct fake_platform *f = ctx;
    size_t at = descriptor_at(f, descriptor);

    f->descriptors[at] = false;
    f->socket_watches[at] = 0;
    f->socket_readable[at] = false;
    f->ndescriptors--;
}

static int fake_socket_watch(void *ctx, int descriptor, uint64_t id)
{
    struct fake_platform *f = ctx;

    f->socket_watches[descriptor_at(f, descriptor)] = id;
    return 0;
}

static void fake_socket_unwatch(void *ctx, int descriptor)
{
    struct fake_platform *f = ctx;

    f->socket_watches[descriptor_at(f, descriptor)] = 0;
}

static int fake_next_socket_ready(void *ctx, uint64_t *id)
{
    struct fake_platform *f = ctx;

    if (f->ndescriptors == 0) {
        return 0;
    }
    for (size_t i = 0; i < FAKE_MAX_DESCRIPTORS; i++) {
        if (f->socket_watches[i] != 0 && f->socket_readable[i]) {
            *id = f->socket_watches[i];
            f->socket_watches[i] = 0; /* one report */
            return 1;
        }
    }
    return 0;
}

static int fake_socket_port(void *ctx, int descriptor, bootstrap_port_t *port)
{
    struct fake_platform *f = ctx;
    char name[32];

    snprintf(name, sizeof(name), "fileport.%zu", descriptor_at(f, descriptor));
    *port = fake_new_registered(f, name);
    return *port != 0 ? 0 : ENOMEM;
}

void fake_socket_readable(struct fake_platform *f, int descriptor, bool readable)
{
    f->socket_readable[descriptor_at(f, descriptor)] = readable;
}

static bool fake_clock_changed(void *ctx)
{
    struct fake_platform *f = ctx;
    bool changed = f->clock_was_set;

    f->clock_was_set = false;
    return changed;
}

void fake_sleep(struct fake_platform *f, uint64_t ms)
{
    f->asleep_ms += ms;
    f->clock_was_set = true;
}

void fake_set_clock(struct fake_platform *f, uint64_t realtime_ms)
{
    f->realtime_ms = realtime_ms - f->now_ms - f->asleep_ms;
    f->clock_was_set = true;
}

static void fake_mounts_watch(void *ctx, bool on)
{
    struct fake_platform *f = ctx;

    f->mounts_watched = on;
    /* As posix.c: a new watch begins with nothing. */
    f->was_mounted = false;
}

static bool fake_mounted(void *ctx)
{
    struct fake_platform *f = ctx;
    bool mounted = f->was_mounted;

    f->was_mounted = false;
    return mounted;
}

void fake_mount(struct fake_platform *f)
{
    f->was_mounted = f->mounts_watched;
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

static int fake_state_read(void *ctx, const char *name, size_t cap, unsigned char **bytes,
                           size_t *length)
{
    char path[256];
    int error;

    snprintf(path, sizeof(path), "/private/var/db/com.apple.xpc.launchd/%s", name);
    error = fake_plist_read(ctx, path, cap, bytes, length);
    if (error == ENOENT) {
        /* As state_file_read: without the file its previous copy is read. */
        snprintf(path, sizeof(path), "/private/var/db/com.apple.xpc.launchd/%s.previous", name);
        error = fake_plist_read(ctx, path, cap, bytes, length);
    }
    return error;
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
    if (f->nclient_ends > 0) {
        *woken = f->wake_mask | WAKE_CLIENT;
        f->wake_mask = 0;
        return;
    }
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

/* As process_dirty gives them, Kernel/xnu/bsd/sys/proc_info.h. */
#ifndef PROC_DIRTY_TRACKED
#define PROC_DIRTY_TRACKED 0x1
#define PROC_DIRTY_ALLOWS_IDLE_EXIT 0x2
#define PROC_DIRTY_IS_DIRTY 0x4
#endif

static int fake_spawn(void *ctx, const struct spawn_request *req, pid_t *pid)
{
    struct fake_platform *f = ctx;
    struct fake_child *c;

    f->spawn_calls++;
    if (f->spawn_error != 0) {
        return f->spawn_error;
    }
    for (size_t i = 0; i < f->nspawn_refused; i++) {
        if (req->argv[0] != NULL && req->argv[1] != NULL &&
            strcmp(f->spawn_refused[i], req->argv[1]) == 0) {
            return EACCES;
        }
    }
    if (f->channel_limit > 0 && f->channels_open >= f->channel_limit) {
        return EMFILE;
    }
    if (req->new_session && req->new_pgroup) {
        return EPERM;
    }
    c = NULL;
    for (size_t i = 0; i < f->nchildren && c == NULL; i++) {
        c = f->children[i].reaped ? &f->children[i] : NULL;
    }
    if (c == NULL) {
        if (f->nchildren >= FAKE_MAX_CHILDREN) {
            return EAGAIN;
        }
        c = &f->children[f->nchildren++];
    }
    memset(c, 0, sizeof(*c));
    c->pid = f->next_pid++;
    f->last_pid = c->pid;
    c->set_up_due = true;
    c->dirty = req->track_flags & (PROC_DIRTY_TRACKED | PROC_DIRTY_ALLOWS_IDLE_EXIT);
    c->coalition = req->coalition;
    f->last_low_priority_io = req->low_priority_io;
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
    f->last_for_user = req->for_user;
    f->last_bootstrap_port = req->bootstrap_port;
    memcpy(f->last_limits, req->limits, sizeof(f->last_limits));
    f->last_client_changed_ids = req->client_changed_ids;
    f->last_gid = req->gid;
    f->last_init_groups = req->init_groups;
    f->last_proc_type = req->process_type;
    copy_str(f->last_bundle_path, sizeof(f->last_bundle_path), req->bundle_path);
    copy_str(f->last_service_name, sizeof(f->last_service_name), req->service_name);
    memset(f->last_client_token, 0, sizeof(f->last_client_token));
    if (req->client_token != NULL) {
        memcpy(f->last_client_token, req->client_token, sizeof(f->last_client_token));
    }
    f->last_groups_set = req->groups_set;
    f->last_ngroups = req->ngroups;
    if (req->ngroups > 0) {
        memcpy(f->last_groups, req->groups, req->ngroups * sizeof(gid_t));
    }
    return 0;
}

struct fake_child *fake_child_of(struct fake_platform *f, pid_t pid)
{
    for (size_t i = 0; i < f->nchildren; i++) {
        if (f->children[i].pid == pid && !f->children[i].reaped) {
            return &f->children[i];
        }
    }
    return NULL;
}

/* ---- the end of processes and of the machine ---- */

static int fake_kill_pid(void *ctx, pid_t pid, int sig);

static int fake_process_end(void *ctx, pid_t pid, int *sig)
{
    struct fake_child *c = fake_child_of(ctx, pid);

    if (c == NULL || c->exited) {
        return ESRCH;
    }
    *sig = (c->dirty & PROC_DIRTY_TRACKED) != 0 && (c->dirty & PROC_DIRTY_IS_DIRTY) == 0 ? SIGKILL
                                                                                         : SIGTERM;
    return fake_kill_pid(ctx, pid, *sig);
}

static int fake_process_dirty(void *ctx, pid_t pid, uint32_t *flags)
{
    const struct fake_child *c = fake_child_of(ctx, pid);

    if (c == NULL) {
        return ESRCH;
    }
    *flags = c->dirty;
    return 0;
}

static int fake_exit_reason(void *ctx, pid_t pid, struct exit_reason *reason)
{
    struct fake_platform *f = ctx;

    for (size_t i = 0; i < f->nchildren; i++) {
        if (f->children[i].pid == pid) {
            *reason = f->children[i].reason;
            return 0;
        }
    }
    return ESRCH;
}

static int fake_process_list(void *ctx, pid_t *pids, size_t cap, size_t *count)
{
    struct fake_platform *f = ctx;
    size_t n = 0;

    for (size_t i = 0; i < f->nchildren; i++) {
        if (!f->children[i].reaped && !f->children[i].exited) {
            if (n < cap) {
                pids[n] = f->children[i].pid;
            }
            n++;
        }
    }
    for (size_t i = 0; i < f->nstrangers; i++) {
        if (n < cap) {
            pids[n] = f->strangers[i];
        }
        n++;
    }
    *count = n;
    return 0;
}

static struct fake_coalition *coalition_of(struct fake_platform *f, uint64_t id)
{
    for (size_t i = 0; i < FAKE_MAX_COALITIONS; i++) {
        if (f->coalitions[i].id == id) {
            return &f->coalitions[i];
        }
    }
    return NULL;
}

static int fake_coalition_create(void *ctx, uint64_t *id)
{
    struct fake_platform *f = ctx;
    struct fake_coalition *c = coalition_of(f, 0);

    if (f->coalition_error != 0 || c == NULL) {
        return f->coalition_error != 0 ? f->coalition_error : ENOMEM;
    }
    memset(c, 0, sizeof(*c));
    c->id = ++f->next_coalition;
    *id = c->id;
    return 0;
}

static int fake_coalition_close(void *ctx, uint64_t id)
{
    struct fake_coalition *c = id != 0 ? coalition_of(ctx, id) : NULL;

    if (c == NULL) {
        return ESRCH;
    }
    if (c->closed) {
        return EALREADY;
    }
    c->closed = true;
    return 0;
}

static int fake_coalition_reap(void *ctx, uint64_t id)
{
    struct fake_platform *f = ctx;
    struct fake_coalition *c = id != 0 ? coalition_of(f, id) : NULL;

    if (c == NULL) {
        return ESRCH;
    }
    for (size_t i = 0; i < f->nchildren; i++) {
        if (!f->children[i].reaped && f->children[i].coalition == id) {
            return EBUSY;
        }
    }
    if (!c->closed || c->members != 0) {
        return EBUSY;
    }
    memset(c, 0, sizeof(*c));
    return 0;
}

long fake_live(const struct fake_platform *f, const struct runtime *rt)
{
    return f->live - (rt->coalitions.all != NULL);
}

size_t fake_coalition_count(const struct fake_platform *f)
{
    size_t n = 0;

    for (size_t i = 0; i < FAKE_MAX_COALITIONS; i++) {
        n += f->coalitions[i].id != 0;
    }
    return n;
}

static int fake_machine_end(void *ctx, bool halt, bool quick)
{
    struct fake_platform *f = ctx;

    f->machine_ends++;
    f->machine_halt = halt;
    f->machine_quick = quick;
    return f->machine_error;
}

static int fake_kill_pid(void *ctx, pid_t pid, int sig)
{
    struct fake_platform *f = ctx;
    struct fake_child *c = fake_child_of(f, pid);

    for (size_t i = 0; i < f->nstrangers && !f->strangers_stay; i++) {
        if (f->strangers[i] == pid && (sig == SIGKILL || sig == SIGTERM)) {
            f->strangers[i] = f->strangers[--f->nstrangers];
            break;
        }
    }

    if (c != NULL) {
        c->terminated = c->terminated || sig == SIGTERM;
        c->killed = c->killed || sig == SIGKILL;
    }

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

    for (size_t i = 0; i < f->nchildren; i++) {
        if (f->children[i].pid == pgid && f->children[i].reaped) {
            f->late_group_kills++;
        }
    }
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

        if (c->exited && !c->reaped && (f->found_ended == 0 || f->found_ended == c->pid)) {
            f->found_ended = 0;
            c->reaped = true;
            *pid = c->pid;
            *status = c->status;
            return 1;
        }
    }
    return 0;
}

static int fake_ended(void *ctx, pid_t *pid)
{
    struct fake_platform *f = ctx;

    if (f->sigchld_ignored) {
        return 0;
    }
    for (size_t i = 0; i < f->nchildren; i++) {
        const struct fake_child *c = &f->children[i];

        if (c->exited && !c->reaped && (f->found_ended == 0 || f->found_ended == c->pid)) {
            f->found_ended = c->pid;
            *pid = c->pid;
            return 1;
        }
    }
    return 0;
}

static int fake_next_set_up(void *ctx, pid_t *pid)
{
    struct fake_platform *f = ctx;

    for (size_t i = 0; i < f->nchildren && !f->hold_set_up; i++) {
        struct fake_child *c = &f->children[i];

        if (c->set_up_due && !c->reaped && c->setup_step == NULL) {
            c->set_up_due = false;
            *pid = c->pid;
            return 1;
        }
    }
    return 0;
}

static int fake_state_start(void *ctx, const struct state_request *request)
{
    struct fake_platform *f = ctx;
    int error = f->state_error;

    f->state_error = 0;
    if (error != 0) {
        return error;
    }
    if (f->state_running || f->state_ended) {
        abort(); /* one at a time */
    }
    f->state_runs++;
    f->state_running = true;
    f->state_killed = false;
    f->state_write = request->write;
    f->state_aside = request->set_aside;
    f->state_previous = request->previous;
    if (request->previous && (request->write || request->set_aside)) {
        abort(); /* only a read has a previous copy to ask for */
    }
    snprintf(f->state_name, sizeof(f->state_name), "%s", request->name);
    snprintf(f->state_bytes, sizeof(f->state_bytes), "%.*s", (int)request->length,
             request->bytes != NULL ? (const char *)request->bytes : "");
    return 0;
}

void fake_state_end(struct fake_platform *f, int error, const char *text)
{
    if (!f->state_running) {
        abort();
    }
    f->state_running = false;
    f->state_ended = true;
    memset(&f->state_result, 0, sizeof(f->state_result));
    f->state_result.error = error;
    if (text != NULL) {
        /* Not through fake_alloc: this memory is not launchd's request. */
        long at = f->fail_at;

        f->fail_at = 0;
        f->state_result.length = strlen(text);
        f->state_result.bytes = f->p.alloc(f, strlen(text) + 1);
        f->fail_at = at;
        strcpy((char *)f->state_result.bytes, text);
    }
}

static int fake_next_state_result(void *ctx, struct state_result *result)
{
    struct fake_platform *f = ctx;

    if (!f->state_ended) {
        return 0;
    }
    f->state_ended = false;
    *result = f->state_result;
    return 1;
}

static void fake_state_cancel(void *ctx)
{
    struct fake_platform *f = ctx;

    f->state_killed = true;
}

static int fake_limit_get(void *ctx, enum rlimit_key key, struct limit *limit)
{
    struct fake_platform *f = ctx;

    (void)key;
    *limit = f->launchd_limit;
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

static int fake_spawn_failure(void *ctx, pid_t pid, struct spawn_failure *failure)
{
    struct fake_platform *f = ctx;

    for (size_t i = 0; i < f->nchildren; i++) {
        struct fake_child *c = &f->children[i];

        if (c->pid == pid && c->setup_step != NULL) {
            failure->step = c->setup_step;
            failure->error = c->setup_error;
            snprintf(failure->reason, sizeof(failure->reason), "%s", f->setup_reason);
            c->setup_step = NULL;
            return 1;
        }
    }
    if (!f->setup_fail_pending) {
        return 0;
    }
    f->setup_fail_pending = false;
    failure->step = f->setup_step != NULL ? f->setup_step : "request";
    failure->error = f->setup_error;
    snprintf(failure->reason, sizeof(failure->reason), "%s", f->setup_reason);
    return 1;
}

static struct fake_port *port_lookup(struct fake_platform *f, bootstrap_port_t token)
{
    size_t idx;
    struct fake_port *p;

    if (token == 0) {
        return NULL;
    }
    idx = (size_t)(token & 0xffffu) - 1;
    if (idx >= f->nports) {
        return NULL;
    }
    p = &f->ports[idx];
    if (!p->used || p->gen != (token >> 16)) {
        return NULL;
    }
    return p;
}

static bootstrap_port_t port_token(struct fake_platform *f, const struct fake_port *p)
{
    size_t idx = (size_t)(p - f->ports);

    return (p->gen << 16) | (uint32_t)(idx + 1);
}

static struct fake_port *port_alloc(struct fake_platform *f, enum fake_port_kind kind)
{
    struct fake_port *p;
    uint32_t gen;

    if (f->free_ports != 0) {
        p = &f->ports[f->free_ports - 1];
        f->free_ports = p->next_free;
    }
    else if (f->nports < f->ports_cap) {
        p = &f->ports[f->nports++];
    }
    else {
        return NULL;
    }
    gen = (p->gen + 1) & 0xffffu;
    memset(p, 0, sizeof(*p));
    p->used = true;
    p->kind = kind;
    p->gen = gen != 0 ? gen : 1;
    return p;
}

static void port_free(struct fake_platform *f, struct fake_port *p)
{
    p->used = false;
    p->next_free = f->free_ports;
    f->free_ports = (uint32_t)(p - f->ports) + 1;
}

static struct fake_port *port_root(struct fake_platform *f, const struct fake_port *p)
{
    if (p->kind == FAKE_PORT_SEND) {
        return port_lookup(f, p->root);
    }
    return (struct fake_port *)p;
}

static struct fake_port *notify_of(struct fake_platform *f, const struct fake_port *root)
{
    return port_lookup(f, root->notify);
}

void fake_push_event(struct fake_platform *f, enum bootstrap_event_kind kind, bootstrap_port_t port,
                     bool kernel)
{
    if (f->nevents >= FAKE_MAX_EVENTS) {
        return;
    }
    f->events[f->nevents].kind = kind;
    f->events[f->nevents].port = port;
    f->events[f->nevents].kernel = kernel;
    f->nevents++;
}

static void notify_root(struct fake_platform *f, struct fake_port *root,
                        enum bootstrap_event_kind kind)
{
    struct fake_port *notify = notify_of(f, root);

    if (notify != NULL && notify->kind == FAKE_PORT_NOTIFY) {
        fake_push_event(f, kind, port_token(f, notify), true);
    }
}

static void drop_send(struct fake_platform *f, struct fake_port *root)
{
    if (root == NULL) {
        return;
    }
    if (root->ext_sends > 0) {
        root->ext_sends--;
    }
    if (root->ext_sends != 0) {
        return;
    }
    if (root->kind == FAKE_PORT_REGISTERED) {
        if (root->armed_dead_name) {
            root->armed_dead_name = false;
            notify_root(f, root, BOOTSTRAP_EVENT_DEAD_NAME);
        }
        if (notify_of(f, root) != NULL) {
            port_free(f, notify_of(f, root));
            root->notify = 0;
        }
        port_free(f, root);
    }
    else if (root->kind == FAKE_PORT_SERVICE) {
        if (root->armed_no_senders && root->moved) {
            root->armed_no_senders = false;
            notify_root(f, root, BOOTSTRAP_EVENT_NO_SENDERS);
        }
    }
}

static int fake_port_create(void *ctx, const char *name, uint64_t guard,
                            bootstrap_port_t *service_port, bootstrap_port_t *notify_port)
{
    struct fake_platform *f = ctx;
    struct fake_port *svc;
    struct fake_port *notify;

    if (f->fail_port_at > 0 && --f->fail_port_at == 0) {
        return ENOMEM;
    }
    svc = port_alloc(f, FAKE_PORT_SERVICE);

    if (svc == NULL) {
        return ENOMEM;
    }
    notify = port_alloc(f, FAKE_PORT_NOTIFY);
    if (notify == NULL) {
        port_free(f, svc);
        return ENOMEM;
    }
    copy_str(svc->name, sizeof(svc->name), name);
    svc->guard = guard;
    svc->notify = port_token(f, notify);
    notify->guard = guard;
    notify->root = port_token(f, svc);
    *service_port = port_token(f, svc);
    *notify_port = port_token(f, notify);
    return 0;
}

static int fake_domain_port_create(void *ctx, const char *name, uint64_t scope,
                                   bootstrap_port_t *port)
{
    struct fake_platform *f = ctx;
    struct fake_port *domain;

    if (f->fail_port_at > 0 && --f->fail_port_at == 0) {
        return ENOMEM;
    }
    domain = port_alloc(f, FAKE_PORT_SERVICE);
    if (domain == NULL) {
        return ENOMEM;
    }
    copy_str(domain->name, sizeof(domain->name), name);
    domain->guard = scope;
    *port = port_token(f, domain);
    return 0;
}

static int fake_port_notify_create(void *ctx, uint64_t guard, bootstrap_port_t *notify_port)
{
    struct fake_platform *f = ctx;
    struct fake_port *notify = port_alloc(f, FAKE_PORT_NOTIFY);

    if (notify == NULL) {
        return ENOMEM;
    }
    notify->guard = guard;
    *notify_port = port_token(f, notify);
    return 0;
}

static int fake_port_arm_check_in(void *ctx, bootstrap_port_t port, bool no_senders)
{
    struct fake_platform *f = ctx;
    struct fake_port *svc = port_lookup(f, port);

    if (svc == NULL || svc->kind != FAKE_PORT_SERVICE || svc->destroyed) {
        return EINVAL;
    }
    svc->armed_destroyed = true;
    svc->armed_no_senders = no_senders;
    return 0;
}

static int fake_port_arm_dead_name(void *ctx, bootstrap_port_t send, bootstrap_port_t notify_port)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, send);
    struct fake_port *notify = port_lookup(f, notify_port);
    struct fake_port *root;

    if (p == NULL || notify == NULL || notify->kind != FAKE_PORT_NOTIFY) {
        return EINVAL;
    }
    root = port_root(f, p);
    if (root == NULL || root->kind != FAKE_PORT_REGISTERED) {
        return EINVAL;
    }
    root->armed_dead_name = true;
    root->notify = notify_port;
    notify->root = p->kind == FAKE_PORT_SEND ? p->root : send;
    return 0;
}

static int fake_port_copy_send(void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root;
    struct fake_port *send;

    if (p == NULL) {
        return EINVAL;
    }
    root = port_root(f, p);
    if (root == NULL || root->destroyed) {
        return EINVAL;
    }
    send = port_alloc(f, FAKE_PORT_SEND);
    if (send == NULL) {
        return ENOMEM;
    }
    send->root = port_token(f, root);
    root->ext_sends++;
    *out_send = port_token(f, send);
    return 0;
}

static void fake_port_release_send(void *ctx, bootstrap_port_t send)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, send);
    struct fake_port *root;

    if (p == NULL || p->kind != FAKE_PORT_SEND) {
        if (send != 0) {
            f->bad_releases++;
        }
        return;
    }
    root = port_root(f, p);
    if (root == NULL || root->ext_sends == 0) {
        f->bad_releases++;
    }
    port_free(f, p);
    drop_send(f, root);
}

static void fake_port_release(void *ctx, bootstrap_port_t port)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root;
    struct fake_port *notify;

    if (p == NULL) {
        return;
    }
    if (p->kind == FAKE_PORT_SEND) {
        fake_port_release_send(ctx, port);
        return;
    }
    if (p->kind == FAKE_PORT_NOTIFY) {
        root = port_lookup(f, p->root);
        if (root != NULL && root->notify == port) {
            root->notify = 0;
        }
        port_free(f, p);
        return;
    }
    if (p->kind == FAKE_PORT_REGISTERED) {
        drop_send(f, p);
        return;
    }
    if (p->kind == FAKE_PORT_SERVICE) {
        notify = notify_of(f, p);
        if (notify != NULL) {
            port_free(f, notify);
        }
        port_free(f, p);
    }
}

static void fake_port_notify_release(void *ctx, bootstrap_port_t notify_port)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, notify_port);
    struct fake_port *root;

    if (p == NULL || p->kind != FAKE_PORT_NOTIFY) {
        return;
    }
    root = port_lookup(f, p->root);
    if (root != NULL && root->notify == notify_port) {
        root->notify = 0;
        root->armed_dead_name = false;
    }
    port_free(f, p);
}

static int fake_port_has_messages(void *ctx, bootstrap_port_t port)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root = p != NULL ? port_root(f, p) : NULL;

    if (root == NULL || root->kind != FAKE_PORT_SERVICE) {
        return 0;
    }
    return (int)root->messages;
}

static uint32_t fake_port_send_count(void *ctx, bootstrap_port_t port)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root = p != NULL ? port_root(f, p) : NULL;

    return root != NULL ? root->ext_sends : 0;
}

static int fake_port_service_name(void *ctx, bootstrap_port_t port, char *name, size_t cap)
{
    struct fake_platform *f = ctx;
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root = p != NULL ? port_root(f, p) : NULL;

    if (root == NULL || root->name[0] == '\0' || cap == 0) {
        return ENOENT;
    }
    copy_str(name, cap, root->name);
    return 0;
}

static int fake_next_bootstrap_event(void *ctx, struct bootstrap_event *event)
{
    struct fake_platform *f = ctx;

    if (f->nevents == 0) {
        return 0;
    }
    event->kind = f->events[0].kind;
    event->port = f->events[0].port;
    event->kernel = f->events[0].kernel;
    memmove(&f->events[0], &f->events[1], (f->nevents - 1) * sizeof(f->events[0]));
    f->nevents--;
    return 1;
}

bootstrap_port_t fake_port_find(const struct fake_platform *f, const char *name)
{
    for (size_t i = 0; i < f->nports; i++) {
        const struct fake_port *p = &f->ports[i];

        if (p->used && p->kind == FAKE_PORT_SERVICE && !p->destroyed &&
            strcmp(p->name, name) == 0) {
            return (p->gen << 16) | (uint32_t)(i + 1);
        }
    }
    return 0;
}

bootstrap_port_t fake_send_message(struct fake_platform *f, bootstrap_port_t port)
{
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root = p != NULL ? port_root(f, p) : NULL;

    if (root == NULL || root->kind != FAKE_PORT_SERVICE || root->destroyed) {
        return 0;
    }
    root->messages++;
    if (!root->moved) {
        fake_push_event(f, BOOTSTRAP_EVENT_MESSAGE, port_token(f, root), true);
    }
    return port;
}

void fake_kill_process(struct fake_platform *f, pid_t pid)
{
    for (size_t i = 0; i < f->nports; i++) {
        struct fake_port *p = &f->ports[i];

        if (!p->used || p->kind != FAKE_PORT_SERVICE || !p->moved || p->holder_pid != pid) {
            continue;
        }
        p->moved = false;
        p->holder_pid = 0;
        if (p->armed_destroyed) {
            p->armed_destroyed = false;
            p->armed_no_senders = false;
            notify_root(f, p, BOOTSTRAP_EVENT_DESTROYED);
        }
    }
}

bootstrap_port_t fake_hold_send(struct fake_platform *f, bootstrap_port_t port)
{
    bootstrap_port_t send = 0;

    if (fake_port_copy_send(f, port, &send) != 0) {
        return 0;
    }
    return send;
}

void fake_release_send(struct fake_platform *f, bootstrap_port_t send)
{
    fake_port_release_send(f, send);
}

bootstrap_port_t fake_new_registered(struct fake_platform *f, const char *name)
{
    struct fake_port *p = port_alloc(f, FAKE_PORT_REGISTERED);

    if (p == NULL) {
        return 0;
    }
    copy_str(p->name, sizeof(p->name), name);
    p->ext_sends = 1;
    return port_token(f, p);
}

int fake_deliver_reply(struct fake_platform *f, struct endpoint_domain *d,
                       const struct endpoint_reply *rep, pid_t pid, bool ok)
{
    if (rep->kind == ENDPOINT_REPLY_MOVE_RECEIVE) {
        struct fake_port *svc = port_lookup(f, rep->port);

        if (svc == NULL || svc->kind != FAKE_PORT_SERVICE) {
            return EINVAL;
        }
        if (!ok) {
            return endpoint_reply_failed(d, rep->port);
        }
        svc->moved = true;
        svc->holder_pid = pid;
        endpoint_reply_sent(d, rep->port);
        return 0;
    }
    if (rep->kind == ENDPOINT_REPLY_SEND && !ok) {
        fake_port_release_send(f, rep->port);
    }
    return 0;
}

void fake_forge_notification(struct fake_platform *f, bootstrap_port_t notify,
                             enum bootstrap_event_kind kind)
{
    fake_push_event(f, kind, notify, false);
}

size_t fake_live_ports(const struct fake_platform *f)
{
    size_t n = 0;

    for (size_t i = 0; i < f->nports; i++) {
        if (f->ports[i].used) {
            n++;
        }
    }
    return n;
}

unsigned long fake_bad_releases(const struct fake_platform *f)
{
    return f->bad_releases;
}

uint32_t fake_port_messages(const struct fake_platform *f, bootstrap_port_t port)
{
    struct fake_port *p = port_lookup((struct fake_platform *)f, port);
    struct fake_port *root = p != NULL ? port_root((struct fake_platform *)f, p) : NULL;

    return root != NULL ? root->messages : 0;
}

size_t fake_event_count(const struct fake_platform *f)
{
    return f->nevents;
}

uint32_t fake_port_ext_sends(const struct fake_platform *f, bootstrap_port_t port)
{
    struct fake_port *p = port_lookup((struct fake_platform *)f, port);
    struct fake_port *root = p != NULL ? port_root((struct fake_platform *)f, p) : NULL;

    return root != NULL ? root->ext_sends : 0;
}

bool fake_port_is_moved(const struct fake_platform *f, bootstrap_port_t port)
{
    struct fake_port *p = port_lookup((struct fake_platform *)f, port);

    return p != NULL && p->kind == FAKE_PORT_SERVICE && p->moved;
}

void fake_clear_events(struct fake_platform *f)
{
    f->nevents = 0;
}

void fake_take_messages(struct fake_platform *f, bootstrap_port_t port, uint32_t count)
{
    struct fake_port *p = port_lookup(f, port);
    struct fake_port *root = p != NULL ? port_root(f, p) : NULL;

    if (root == NULL || root->kind != FAKE_PORT_SERVICE) {
        return;
    }
    if (count > root->messages) {
        count = root->messages;
    }
    root->messages -= count;
}

static struct fake_client *client_slot(struct fake_platform *f, pid_t pid)
{
    return &f->clients[(size_t)pid % FAKE_MAX_CLIENTS];
}

/*
 * As EVFILT_PROC: the watch is on the process, not on the pid, and setting one
 * where one is does not move it to the process that has the pid now.
 */
static int fake_client_watch(void *ctx, struct client *client)
{
    struct fake_platform *f = ctx;
    struct fake_client *c = client_slot(f, client->pid);

    if (f->watch_error != 0) {
        int error = f->watch_error;

        f->watch_error = 0;
        if (error == ESRCH && c->watched) {
            c->watched = false;
            f->nwatches--;
        }
        return error;
    }
    if (!c->watched && c->pid == client->pid) {
        c->watched = true;
        c->watched_version = c->version;
        f->nwatches++;
    }
    if (c->pid != client->pid || c->version != client->pid_version) {
        f->nwatches -= c->watched ? 1 : 0;
        c->watched = false;
        return ESRCH;
    }
    memcpy(client->groups, c->groups, sizeof(c->groups));
    client->ngroups = c->ngroups;
    client->changed_ids = f->client_changed_ids;
    return 0;
}

static unsigned fake_user_process_limit(void *ctx)
{
    const struct fake_platform *f = ctx;

    return f->process_limit;
}

static void fake_client_unwatch(void *ctx, pid_t pid)
{
    struct fake_platform *f = ctx;
    struct fake_client *c = client_slot(f, pid);

    if (c->watched) {
        c->watched = false;
        f->nwatches--;
    }
    /* An event that was not taken goes with its watch. */
    for (size_t i = 0; i < f->nclient_ends; i++) {
        size_t at = (f->client_ends_head + i) % FAKE_MAX_CLIENTS;

        if (f->client_ends[at] == pid) {
            f->client_ends[at] = f->client_ends[f->client_ends_head];
            f->client_ends_head = (f->client_ends_head + 1) % FAKE_MAX_CLIENTS;
            f->nclient_ends--;
            return;
        }
    }
}

static int fake_next_client_end(void *ctx, pid_t *pid)
{
    struct fake_platform *f = ctx;
    struct fake_client *c;

    if (f->nclient_ends == 0) {
        return 0;
    }
    *pid = f->client_ends[f->client_ends_head];
    f->client_ends_head = (f->client_ends_head + 1) % FAKE_MAX_CLIENTS;
    f->nclient_ends--;
    c = client_slot(f, *pid);
    if (c->watched) {
        c->watched = false;
        f->nwatches--;
    }
    return 1;
}

void fake_client_start(struct fake_platform *f, pid_t pid, uint32_t version)
{
    struct fake_client *c = client_slot(f, pid);

    c->pid = pid;
    c->version = version;
    c->ngroups = 1;
    c->groups[0] = 20;
}

static void end_watched(struct fake_platform *f, struct fake_client *c)
{
    if (c->watched && c->watched_version == c->version) {
        f->client_ends[(f->client_ends_head + f->nclient_ends) % FAKE_MAX_CLIENTS] = c->pid;
        f->nclient_ends++;
    }
}

void fake_client_exec(struct fake_platform *f, pid_t pid, uint32_t version)
{
    struct fake_client *c = client_slot(f, pid);

    end_watched(f, c);
    c->version = version;
}

void fake_client_exit(struct fake_platform *f, pid_t pid)
{
    struct fake_client *c = client_slot(f, pid);

    end_watched(f, c);
    c->pid = 0;
}

void fake_more_ports(struct fake_platform *f, size_t count)
{
    f->ports = calloc(count, sizeof(*f->ports));
    f->ports_cap = count;
}

void fake_platform_init(struct fake_platform *f)
{
    memset(f, 0, sizeof(*f));
    f->ports = f->few_ports;
    f->ports_cap = FAKE_MAX_PORTS;
    f->p.ctx = f;
    f->p.alloc = fake_alloc;
    f->p.realloc = fake_realloc;
    f->p.free = fake_free;
    f->p.clock_monotonic_ms = fake_clock;
    f->p.clock_realtime_ms = fake_realtime;
    f->p.clock_continuous_ms = fake_continuous;
    f->p.helper_start = fake_helper_start;
    f->p.helper_send = fake_helper_send;
    f->p.helper_receive = fake_helper_receive;
    f->p.helper_close = fake_helper_close;
    f->p.next_helper_ready = fake_next_helper_ready;
    f->p.socket_watch = fake_socket_watch;
    f->p.socket_unwatch = fake_socket_unwatch;
    f->p.next_socket_ready = fake_next_socket_ready;
    f->p.socket_port = fake_socket_port;
    f->p.descriptor_close = fake_descriptor_close;
    f->p.clock_changed = fake_clock_changed;
    f->p.mounts_watch = fake_mounts_watch;
    f->p.mounted = fake_mounted;
    f->p.console_write = fake_console;
    f->p.log_write = fake_log_write;
    f->p.plist_read = fake_plist_read;
    f->p.state_read = fake_state_read;
    f->p.jobs_read_dir = fake_jobs_dir;
    f->p.user_lookup = fake_user_lookup;
    f->p.group_lookup = fake_group_lookup;
    f->p.wait_events = fake_wait_events;
    f->p.next_signal = fake_next_signal;
    f->p.ignore_signal = fake_ignore_signal;
    f->p.spawn_job = fake_spawn;
    f->p.spawn_failure = fake_spawn_failure;
    f->p.kill_pid = fake_kill_pid;
    f->p.process_end = fake_process_end;
    f->p.process_dirty = fake_process_dirty;
    f->p.exit_reason = fake_exit_reason;
    f->p.process_list = fake_process_list;
    f->p.coalition_create = fake_coalition_create;
    f->p.coalition_close = fake_coalition_close;
    f->p.coalition_reap = fake_coalition_reap;
    f->p.machine_end = fake_machine_end;
    f->p.next_set_up = fake_next_set_up;
    f->p.state_start = fake_state_start;
    f->p.next_state_result = fake_next_state_result;
    f->p.state_cancel = fake_state_cancel;
    f->p.limit_get = fake_limit_get;
    f->p.kill_group = fake_kill_group;
    f->p.ended = fake_ended;
    f->p.reap = fake_reap;
    f->p.set_pgid = fake_set_pgid;
    f->p.sysctl_initproc_spawned = fake_sysctl_initproc;
    f->p.exit = fake_exit;
    f->p.environ = fake_environ;
    f->p.bootstrap_port_create = fake_port_create;
    f->p.domain_port_create = fake_domain_port_create;
    f->p.bootstrap_port_notify_create = fake_port_notify_create;
    f->p.bootstrap_port_arm_check_in = fake_port_arm_check_in;
    f->p.bootstrap_port_arm_dead_name = fake_port_arm_dead_name;
    f->p.bootstrap_port_copy_send = fake_port_copy_send;
    f->p.bootstrap_port_release_send = fake_port_release_send;
    f->p.bootstrap_port_release = fake_port_release;
    f->p.bootstrap_port_notify_release = fake_port_notify_release;
    f->p.bootstrap_port_has_messages = fake_port_has_messages;
    f->p.bootstrap_port_send_count = fake_port_send_count;
    f->p.bootstrap_port_service_name = fake_port_service_name;
    f->p.next_bootstrap_event = fake_next_bootstrap_event;
    f->p.client_watch = fake_client_watch;
    f->p.user_process_limit = fake_user_process_limit;
    f->p.client_unwatch = fake_client_unwatch;
    f->p.next_client_end = fake_next_client_end;
    f->next_pid = 100;
}

void fake_platform_free(struct fake_platform *f)
{
    for (size_t i = 0; i < f->nhelpers; i++) {
        free(f->helpers[i].sent);
        free(f->helpers[i].said);
    }
    f->nhelpers = 0;
    f->p = (struct platform){0};
    if (f->ports != f->few_ports) {
        free(f->ports);
        f->ports = NULL;
    }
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
        if (f->children[i].pid == pid && !f->children[i].reaped) {
            f->children[i].status = status;
            f->children[i].exited = true;
            if (f->sigchld_ignored) {
                f->children[i].reaped = true;
            }
            return;
        }
    }
}

void fake_fail_child(struct fake_platform *f, pid_t pid, const char *step, int error)
{
    struct fake_child *c = fake_child_of(f, pid);

    if (c != NULL) {
        c->setup_step = step;
        c->setup_error = error;
        fake_exit_child(f, pid, 127 << 8);
    }
}

pid_t fake_last_child(struct fake_platform *f)
{
    return f->last_pid;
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
