/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "shutdown.h"

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

#define UNMOUNT_PROGRAM "launchd_unmount"
/* Processes that are no children of launchd do not say that they ended. */
#define REST_POLL_MS 50u
/* With less time than that, a disk that is only slow would count as one that hangs. */
#define DISKS_LEAST_MS 5000u
#define KERNEL_TRIES 3u
#define PIDS_FEW 1024u  /* that are seen without memory */
#define PIDS_MAX 32768u /* in one turn */
#define PIDS_NAMED 16u
#define NAME_BYTES 33u /* 2 * MAXCOMLEN + 1 */
#define RECEIVE_BUDGET 64u

static const char *const names[] = {
    [SHUTDOWN_NONE] = "none",     [SHUTDOWN_USERS] = "users", [SHUTDOWN_SERVICES] = "services",
    [SHUTDOWN_REST] = "rest",     [SHUTDOWN_DISKS] = "disks", [SHUTDOWN_KERNEL] = "kernel",
    [SHUTDOWN_STAYED] = "stayed",
};

const char *shutdown_state_name(enum shutdown_state state)
{
    return (size_t)state < sizeof(names) / sizeof(names[0]) ? names[state] : "unknown";
}

/* ---- time ---- */

/* No deadline of 0: the loop takes that for none. */
static void wake_at(struct runtime *rt, uint64_t at_ms)
{
    timer_arm(&rt->timers, &rt->shutdown.timer, at_ms != 0 ? at_ms : 1);
}

static bool due(const struct shutdown *s, uint64_t now_ms)
{
    return !s->timer.armed || now_ms >= s->timer.deadline_ms;
}

static uint64_t left_ms(const struct shutdown *s, uint64_t now_ms)
{
    uint64_t end_ms = s->begin_ms + SHUTDOWN_TOTAL_MS;

    return now_ms < end_ms ? end_ms - now_ms : 0;
}

static void enter(struct runtime *rt, enum shutdown_state state, uint64_t limit_ms, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;
    uint64_t left = left_ms(s, now_ms);

    s->state = state;
    s->deadline_ms = now_ms + (limit_ms < left ? limit_ms : left);
    wake_at(rt, s->deadline_ms);
    log_message(&rt->log, LOG_NOTE, "shutdown: %s", shutdown_state_name(state));
}

static void stay(struct runtime *rt, const char *why)
{
    rt->shutdown.state = SHUTDOWN_STAYED;
    timer_disarm(&rt->timers, &rt->shutdown.timer);
    log_message(&rt->log, LOG_NOTE, "shutdown: over, %s", why);
}

/* ---- the kernel ---- */

static void enter_kernel(struct runtime *rt, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;

    s->state = SHUTDOWN_KERNEL;
    s->deadline_ms = now_ms;
    wake_at(rt, now_ms);
    log_message(&rt->log, LOG_NOTE, "shutdown: kernel%s",
                s->disks_hang ? ", without writing: data may be lost" : "");
}

static bool step_kernel(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    struct shutdown *s = &rt->shutdown;
    int error;

    if (!due(s, now_ms)) {
        return false;
    }
    if (p->machine_end == NULL) {
        stay(rt, "this machine cannot be ended");
        return true;
    }
    s->kernel_tries++;
    error = p->machine_end(p->ctx, s->mode == SHUTDOWN_HALT,
                           s->disks_hang || s->kernel_tries == KERNEL_TRIES);
    /* The call may have taken long. */
    now_ms = p->clock_monotonic_ms(p->ctx);
    if (error == EBUSY && s->busy_until_ms == 0) {
        s->busy_until_ms = now_ms + SHUTDOWN_KERNEL_BUSY_MS;
        log_message(&rt->log, LOG_NOTE, "shutdown: the kernel goes down for somebody else");
    }
    if (error == EBUSY && now_ms < s->busy_until_ms) {
        /* It writes the disks. A try without writing would cut that off. */
        s->kernel_tries--;
        s->deadline_ms = now_ms + SHUTDOWN_KERNEL_RETRY_MS;
        wake_at(rt, s->deadline_ms);
        return false;
    }
    log_message(&rt->log, LOG_ERROR, "shutdown: the kernel refused, try %u: %d", s->kernel_tries,
                error);
    if (s->kernel_tries == KERNEL_TRIES) {
        stay(rt, "the kernel does not end the machine");
        return true;
    }
    s->deadline_ms = now_ms + SHUTDOWN_KERNEL_RETRY_MS;
    wake_at(rt, s->deadline_ms);
    return false;
}

/* ---- the disks ---- */

static void close_channel(struct runtime *rt)
{
    struct shutdown *s = &rt->shutdown;

    if (s->channel >= 0) {
        rt->platform->helper_close(rt->platform->ctx, s->channel);
        s->channel = -1;
    }
}

/* False when no program of ours sends that. */
static bool take_record(struct runtime *rt)
{
    struct shutdown *s = &rt->shutdown;
    char path[UNMOUNT_PATH_BYTES];
    int32_t numbers[2];

    memcpy(numbers, s->input, sizeof(numbers));
    memcpy(path, s->input + sizeof(numbers), sizeof(path));
    if (memchr(path, '\0', sizeof(path)) == NULL) {
        return false;
    }
    switch (numbers[0]) {
    case UNMOUNT_AT:
        /* It stays in the buffer, for a program that never comes back from there. */
        return true;
    case UNMOUNT_FAILED:
        log_message(&rt->log, LOG_ERROR, "shutdown: %s stays mounted: %d", path, (int)numbers[1]);
        return true;
    case UNMOUNT_FORCED:
        log_message(&rt->log, LOG_NOTE, "shutdown: %s was unmounted by force: %d", path,
                    (int)numbers[1]);
        return true;
    case UNMOUNT_LIST:
        log_message(&rt->log, LOG_ERROR, "shutdown: not all mounts are known: %d", (int)numbers[1]);
        return true;
    default:
        return false;
    }
}

static void read_channel(struct runtime *rt)
{
    const struct platform *p = rt->platform;
    struct shutdown *s = &rt->shutdown;

    for (unsigned n = 0; s->channel >= 0 && n < RECEIVE_BUDGET; n++) {
        size_t room = sizeof(s->input) - s->ninput;
        size_t length = 0;
        size_t count = 0;
        int error = p->helper_receive(p->ctx, s->channel, s->input + s->ninput, room, &length, NULL,
                                      &count);

        if (error == EAGAIN) {
            return;
        }
        if (error == 0 && length <= room) {
            s->ninput += length;
            if (s->ninput < sizeof(s->input)) {
                continue;
            }
            s->ninput = 0;
            if (take_record(rt)) {
                continue;
            }
            error = EPROTO;
        }
        if (error != EPIPE) {
            log_message(&rt->log, LOG_ERROR, "shutdown: " UNMOUNT_PROGRAM " sent nonsense: %d",
                        error);
            memset(s->input, 0, sizeof(s->input));
        }
        /* Its exit is what counts. */
        close_channel(rt);
    }
}

/* Where the program is, as far as it said. */
static void log_place(struct runtime *rt)
{
    struct shutdown *s = &rt->shutdown;
    const char *path = (const char *)s->input + 2 * sizeof(int32_t);
    int32_t what;

    memcpy(&what, s->input, sizeof(what));
    if (s->ninput != 0 || what != UNMOUNT_AT || memchr(path, '\0', UNMOUNT_PATH_BYTES) == NULL) {
        log_message(&rt->log, LOG_ERROR, "shutdown: a disk hangs");
    }
    else if (path[0] == '\0') {
        log_message(&rt->log, LOG_ERROR, "shutdown: a disk hangs in sync");
    }
    else {
        log_message(&rt->log, LOG_ERROR, "shutdown: a disk hangs, at %s", path);
    }
}

static void enter_disks(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    struct shutdown *s = &rt->shutdown;
    int channel = -1;
    pid_t pid = 0;
    int error = ENOTSUP;

    if (left_ms(s, now_ms) < DISKS_LEAST_MS) {
        log_message(&rt->log, LOG_ERROR, "shutdown: no time for the disks, the kernel has to");
        enter_kernel(rt, now_ms);
        return;
    }
    if (p->helper_start != NULL && p->helper_receive != NULL && p->helper_close != NULL) {
        error = p->helper_start(p->ctx, UNMOUNT_PROGRAM, 0, &channel, &pid);
    }
    if (error == 0 && pid <= 1) {
        p->helper_close(p->ctx, channel);
        error = EINVAL;
    }
    if (error != 0) {
        /* That says nothing of the disks: reboot(2) writes and unmounts, too. */
        log_message(&rt->log, LOG_ERROR, "shutdown: cannot start " UNMOUNT_PROGRAM ": %d", error);
        enter_kernel(rt, now_ms);
        return;
    }
    s->helper = pid;
    s->channel = channel;
    s->ninput = 0;
    enter(rt, SHUTDOWN_DISKS, SHUTDOWN_DISKS_MS, now_ms);
}

static bool step_disks(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    struct shutdown *s = &rt->shutdown;

    if (s->helper != 0) {
        if (now_ms < s->deadline_ms) {
            wake_at(rt, s->deadline_ms);
            return false;
        }
        read_channel(rt);
        close_channel(rt);
        log_place(rt);
        /* It may stay in the kernel, so nobody waits for its end. */
        if (p->kill_pid != NULL) {
            (void)p->kill_pid(p->ctx, s->helper, SIGKILL);
        }
        s->disks_hang = true;
    }
    enter_kernel(rt, now_ms);
    return true;
}

bool shutdown_helper_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;

    (void)now_ms;
    if (s->state != SHUTDOWN_DISKS || s->channel < 0 || channel != s->channel) {
        return false;
    }
    read_channel(rt);
    return true;
}

bool shutdown_reaped(struct runtime *rt, pid_t pid, int status, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;

    if (s->state == SHUTDOWN_NONE || s->helper == 0 || pid != s->helper) {
        return false;
    }
    s->helper = 0;
    if (s->state != SHUTDOWN_DISKS) {
        return true;
    }
    read_channel(rt);
    close_channel(rt);
    if (WIFSIGNALED(status)) {
        log_message(&rt->log, LOG_ERROR, "shutdown: " UNMOUNT_PROGRAM " ended by signal %d",
                    WTERMSIG(status));
    }
    else if (WEXITSTATUS(status) != 0) {
        log_message(&rt->log, LOG_ERROR, "shutdown: not all disks are unmounted: %d",
                    WEXITSTATUS(status));
    }
    /* The next turn goes on: the kernel is not called from here. */
    wake_at(rt, now_ms);
    return true;
}

/* ---- processes that are no job's ---- */

static void log_pids(struct runtime *rt, const pid_t *pids, size_t count)
{
    const struct platform *p = rt->platform;
    char text[PIDS_NAMED * (12 + NAME_BYTES) + 1] = "";
    size_t length = 0;
    size_t n;

    for (n = 0; n < count && n < PIDS_NAMED; n++) {
        char name[NAME_BYTES] = "";

        if (p->process_name == NULL || p->process_name(p->ctx, pids[n], name, sizeof(name)) != 0) {
            name[0] = '\0';
        }
        length += (size_t)snprintf(text + length, sizeof(text) - length, " %d%s%s", (int)pids[n],
                                   name[0] != '\0' ? " " : "", name);
    }
    log_message(&rt->log, LOG_ERROR, "shutdown: processes that do not end:%s%s", text,
                n < count ? " and more" : "");
}

/*
 * Sends the signal, if there is one, to each process that is not launchd or its own program,
 * and says how many there are. With little memory only the first are seen: when they are
 * gone the others are.
 */
static int signal_rest(struct runtime *rt, int sig, bool name, size_t *left)
{
    const struct platform *p = rt->platform;
    pid_t few[PIDS_FEW];
    pid_t *many = NULL;
    pid_t *pids = few;
    size_t room = PIDS_FEW;
    size_t count = 0;
    int error;

    *left = 0;
    if (p->process_list == NULL) {
        return ENOTSUP;
    }
    error = p->process_list(p->ctx, few, room, &count);
    if (error == 0 && count > room) {
        size_t more = count < PIDS_MAX - PIDS_FEW ? count + PIDS_FEW : PIDS_MAX;

        many = rt->mem.alloc(rt->mem.ctx, more * sizeof(*many));
        if (many != NULL) {
            size_t all = 0;

            /* When this fails, the first ones are still good. */
            if (p->process_list(p->ctx, many, more, &all) == 0) {
                pids = many;
                room = more;
                count = all;
            }
        }
    }
    if (error == 0) {
        count = count < room ? count : room;
        for (size_t i = 0; i < count; i++) {
            /* 0 and -1 are groups and everybody for kill(2), and 1 is launchd. */
            if (pids[i] <= 1 || pids[i] == rt->shutdown.helper) {
                continue;
            }
            pids[(*left)++] = pids[i];
            if (sig != 0 && p->kill_pid != NULL) {
                (void)p->kill_pid(p->ctx, pids[i], sig);
            }
        }
        if (name && *left != 0) {
            log_pids(rt, pids, *left);
        }
    }
    if (many != NULL) {
        rt->mem.free(rt->mem.ctx, many);
    }
    return error;
}

static bool look_at_rest(struct runtime *rt, bool first, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;
    bool over = now_ms >= s->deadline_ms;
    uint64_t next_ms;
    size_t left;
    int error;

    /* Less time than usual is taken from that for SIGTERM. */
    s->killed = now_ms + SHUTDOWN_REST_KILL_MS >= s->deadline_ms;
    error = signal_rest(rt, s->killed ? SIGKILL : s->asked ? 0 : SIGTERM, over, &left);
    s->asked = s->asked || error == 0;
    if (error != 0 && (first || over || error == ENOTSUP)) {
        log_message(&rt->log, LOG_ERROR, "shutdown: cannot list the processes: %d", error);
    }
    if (over || error == ENOTSUP || (error == 0 && left == 0)) {
        enter_disks(rt, now_ms);
        return true;
    }
    next_ms = now_ms + REST_POLL_MS;
    wake_at(rt, next_ms < s->deadline_ms ? next_ms : s->deadline_ms);
    return false;
}

static bool enter_rest(struct runtime *rt, uint64_t now_ms)
{
    enter(rt, SHUTDOWN_REST, SHUTDOWN_REST_TERM_MS + SHUTDOWN_REST_KILL_MS, now_ms);
    return look_at_rest(rt, true, now_ms);
}

/* ---- jobs ---- */

static void enter_jobs(struct runtime *rt, enum shutdown_state state, uint64_t now_ms)
{
    bool users = state == SHUTDOWN_USERS;

    enter(rt, state, users ? SHUTDOWN_USERS_MS : SHUTDOWN_SERVICES_MS, now_ms);
    /* Also when none runs: a job that waits must not start. */
    runtime_stop_jobs(rt, users ? STOP_USERS : STOP_SYSTEM, rt->shutdown.deadline_ms, now_ms);
}

static bool step_jobs(struct runtime *rt, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;
    enum stop_scope scope = s->state == SHUTDOWN_USERS ? STOP_USERS : STOP_SYSTEM;

    if (runtime_running_jobs(rt, scope) != 0) {
        if (now_ms < s->deadline_ms) {
            wake_at(rt, s->deadline_ms);
            return false;
        }
        runtime_kill_jobs(rt, scope, now_ms);
    }
    if (scope == STOP_USERS) {
        enter_jobs(rt, SHUTDOWN_SERVICES, now_ms);
        return true;
    }
    if (s->mode == SHUTDOWN_JOBS_ONLY) {
        stay(rt, "the jobs are stopped");
        return false;
    }
    return enter_rest(rt, now_ms);
}

/* ---- all of it ---- */

int shutdown_begin(struct runtime *rt, enum shutdown_mode mode, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;

    if ((s->state == SHUTDOWN_USERS || s->state == SHUTDOWN_SERVICES) &&
        s->mode == SHUTDOWN_JOBS_ONLY && (mode == SHUTDOWN_RESTART || mode == SHUTDOWN_HALT)) {
        /* That one would leave the machine without jobs. The caller wants it to go down. */
        s->mode = mode;
        return 0;
    }
    if (s->state != SHUTDOWN_NONE) {
        return EALREADY;
    }
    if (mode != SHUTDOWN_RESTART && mode != SHUTDOWN_HALT && mode != SHUTDOWN_JOBS_ONLY) {
        return EINVAL;
    }
    memset(s, 0, sizeof(*s));
    s->state = SHUTDOWN_USERS;
    s->mode = mode;
    s->begin_ms = now_ms;
    s->channel = -1;
    s->timer.event = TIMER_SHUTDOWN;
    rt->shutting_down = true;
    /* The jobs are asked in the next turn, when the answer is on its way: deadline_ms is 0. */
    wake_at(rt, now_ms);
    return 0;
}

void shutdown_turn(struct runtime *rt, uint64_t now_ms)
{
    struct shutdown *s = &rt->shutdown;
    bool more = true;

    if (s->state == SHUTDOWN_USERS && s->deadline_ms == 0) {
        runtime_stop_helpers(rt, now_ms);
        enter_jobs(rt, SHUTDOWN_USERS, now_ms);
    }
    /* Each state comes once, so this ends. */
    while (more) {
        switch (s->state) {
        case SHUTDOWN_USERS:
        case SHUTDOWN_SERVICES:
            more = step_jobs(rt, now_ms);
            break;
        case SHUTDOWN_REST:
            /* Not in every turn: a list of all processes for each one that ends is too much. */
            more = due(s, now_ms) && look_at_rest(rt, false, now_ms);
            break;
        case SHUTDOWN_DISKS:
            more = step_disks(rt, now_ms);
            break;
        case SHUTDOWN_KERNEL:
            more = step_kernel(rt, now_ms);
            break;
        case SHUTDOWN_NONE:
        case SHUTDOWN_STAYED:
        default:
            more = false;
            break;
        }
    }
}

void shutdown_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)timer;
    shutdown_turn(rt, now_ms);
}
