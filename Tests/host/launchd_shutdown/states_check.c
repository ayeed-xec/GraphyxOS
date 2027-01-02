/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * shutdown.c in a small world: two sets of jobs, processes that are no job's, the program for
 * the disks, a kernel that can refuse, and a clock that jumps to what comes next. The world
 * checks each call it gets.
 */

#include "check.h"

#include "launchd.h"
#include "platform.h"
#include "unmount_plan.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NEVER UINT64_MAX
#define EXITED(code) (((code) & 0xff) << 8)
#define HELPER_PID 77
#define HELPER_CHANNEL 9
#define JOBS_MAX 8
#define TRIES_MAX 8

struct job {
    bool runs;
    uint64_t takes_ms;      /* after it was asked; NEVER: only SIGKILL ends it */
    uint64_t kill_takes_ms; /* after SIGKILL; NEVER: it hangs in the kernel */
    uint64_t ends_ms;
};

struct process {
    pid_t pid;
    bool terminated;
    bool killed;
    uint64_t takes_ms;
    uint64_t kill_takes_ms;
    uint64_t ends_ms;
};

struct
try {
    uint64_t at_ms;
    bool halt;
    bool quick;
};

static struct world {
    struct platform p;
    struct runtime rt;
    uint64_t now_ms;
    uint64_t began_ms;

    struct job jobs[2][JOBS_MAX];
    int stopped[2];
    int killed_jobs[2];
    int helpers_stopped;
    uint64_t scope_deadline_ms[2];

    struct process *processes;
    size_t nprocesses;
    size_t room;
    pid_t next_pid;
    bool fork_bomb; /* each process that is killed has left a new one */
    int list_error;
    int list_fails;   /* that many times */
    size_t list_lies; /* added to the count */
    unsigned turn_lists;
    size_t turn_kills;
    size_t max_turn_kills;
    unsigned lists;
    uint64_t rest_began_ms;
    pid_t bad_pids[4]; /* are in each list, too */
    size_t nbad;

    int start_error;
    pid_t helper_pid;
    int starts;
    bool helper_runs;
    bool helper_killed;
    bool helper_reaped;
    bool channel_open;
    uint64_t helper_takes_ms;
    uint64_t helper_kill_takes_ms;
    uint64_t helper_ends_ms;
    uint64_t disks_began_ms;
    int helper_status;
    unsigned char *said;
    size_t nsaid;
    size_t said_at;
    size_t chunk;
    bool said_without_end;
    int receive_error;
    unsigned receives;

    int end_error;
    uint64_t end_takes_ms;
    struct try tries[TRIES_MAX];
    size_t ntries;

    bool no_memory;
    long live;
    enum shutdown_state last;
    uint64_t over_ms;
    bool hung; /* the program ran when the state of the disks was over */
    char log[1 << 15];
    size_t nlog;
} w;

/* ---- the platform ---- */

static void *world_alloc(void *ctx, size_t size)
{
    (void)ctx;
    if (w.no_memory) {
        return NULL;
    }
    w.live++;
    return malloc(size);
}

static void *world_realloc(void *ctx, void *memory, size_t size)
{
    (void)ctx;
    return realloc(memory, size);
}

static void world_free(void *ctx, void *memory)
{
    (void)ctx;
    w.live -= memory != NULL;
    free(memory);
}

static uint64_t world_clock(void *ctx)
{
    (void)ctx;
    return w.now_ms;
}

static void world_log(void *ctx, enum log_level level, const char *line, size_t length)
{
    (void)ctx;
    (void)level;
    for (size_t i = 0; i < length; i++) {
        CHECK((unsigned char)line[i] >= 0x20 && line[i] != 0x7f);
    }
    if (w.nlog + length + 2 < sizeof(w.log)) {
        memcpy(w.log + w.nlog, line, length);
        w.nlog += length;
        w.log[w.nlog++] = '\n';
        w.log[w.nlog] = '\0';
    }
}

static bool logged(const char *text)
{
    return strstr(w.log, text) != NULL;
}

static uint64_t after(uint64_t ms)
{
    return ms == NEVER ? NEVER : w.now_ms + ms;
}

static uint64_t sooner(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

static void add_process(uint64_t takes_ms, uint64_t kill_takes_ms)
{
    struct process *one;

    if (w.nprocesses == w.room) {
        w.room = w.room != 0 ? w.room * 2 : 64;
        w.processes = realloc(w.processes, w.room * sizeof(*w.processes));
        if (w.processes == NULL) {
            abort();
        }
    }
    one = &w.processes[w.nprocesses++];
    memset(one, 0, sizeof(*one));
    one->pid = w.next_pid++;
    one->takes_ms = takes_ms;
    one->kill_takes_ms = kill_takes_ms;
    one->ends_ms = NEVER;
}

static int world_list(void *ctx, pid_t *pids, size_t cap, size_t *count)
{
    size_t n = 0;

    (void)ctx;
    w.lists++;
    w.turn_lists++;
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_REST);
    if (w.list_error != 0 && w.list_fails != 0) {
        w.list_fails--;
        *count = 12345;
        return w.list_error;
    }
    for (size_t i = 0; i < w.nbad; i++, n++) {
        if (n < cap) {
            pids[n] = w.bad_pids[i];
        }
    }
    for (size_t i = 0; i < w.nprocesses; i++, n++) {
        if (n < cap) {
            pids[n] = w.processes[i].pid;
        }
    }
    *count = n > SIZE_MAX - w.list_lies ? SIZE_MAX : n + w.list_lies;
    for (; n < cap && n < *count; n++) {
        pids[n] = 0;
    }
    return 0;
}

/* The processes are in the order of their pids. */
static struct process *process_of(pid_t pid)
{
    size_t from = 0;
    size_t to = w.nprocesses;

    while (from < to) {
        size_t at = from + (to - from) / 2;

        if (w.processes[at].pid == pid) {
            return &w.processes[at];
        }
        if (w.processes[at].pid < pid) {
            from = at + 1;
        }
        else {
            to = at;
        }
    }
    return NULL;
}

static int world_kill(void *ctx, pid_t pid, int sig)
{
    struct process *one;

    (void)ctx;
    CHECK(pid > 1);
    w.turn_kills++;
    if (w.starts != 0 && pid == w.helper_pid) {
        CHECK_INT(sig, SIGKILL);
        CHECK(!w.helper_reaped);
        CHECK(!w.helper_killed);
        CHECK(w.now_ms >= w.disks_began_ms + SHUTDOWN_DISKS_MS ||
              w.now_ms >= w.began_ms + SHUTDOWN_TOTAL_MS);
        w.helper_killed = true;
        w.helper_ends_ms = sooner(w.helper_ends_ms, after(w.helper_kill_takes_ms));
        return 0;
    }
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_REST);
    one = process_of(pid);
    if (one == NULL) {
        REPORT("a signal for the unknown process %d", (int)pid);
        return ESRCH;
    }
    if (sig == SIGTERM) {
        CHECK(!one->terminated && !one->killed);
        one->terminated = true;
        one->ends_ms = sooner(one->ends_ms, after(one->takes_ms));
        return 0;
    }
    CHECK_INT(sig, SIGKILL);
    if (!one->killed) {
        one->killed = true;
        one->ends_ms = sooner(one->ends_ms, after(one->kill_takes_ms));
        if (w.fork_bomb) {
            add_process(NEVER, 0);
        }
    }
    return 0;
}

static int world_start(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    (void)ctx;
    CHECK(strcmp(name, "launchd_unmount") == 0);
    CHECK_INT(uid, 0);
    CHECK_INT(w.starts, 0);
    w.starts++;
    w.disks_began_ms = w.now_ms;
    if (w.start_error != 0) {
        return w.start_error;
    }
    w.channel_open = true;
    w.helper_runs = w.helper_pid > 1;
    w.helper_ends_ms = after(w.helper_takes_ms);
    *channel = HELPER_CHANNEL;
    *pid = w.helper_pid;
    return 0;
}

static int world_receive(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                         int *descriptors, size_t *count)
{
    size_t n = w.nsaid - w.said_at;

    (void)ctx;
    (void)descriptors;
    CHECK(w.channel_open);
    CHECK_INT(channel, HELPER_CHANNEL);
    CHECK(cap != 0);
    CHECK_INT(*count, 0);
    w.receives++;
    *length = 0;
    if (w.said_without_end) {
        memset(bytes, 0, cap);
        ((unsigned char *)bytes)[0] = UNMOUNT_FAILED;
        *length = cap;
        return 0;
    }
    if (n == 0) {
        return w.receive_error != 0 ? w.receive_error : w.helper_runs ? EAGAIN : EPIPE;
    }
    n = n < cap ? n : cap;
    n = w.chunk != 0 && n > w.chunk ? w.chunk : n;
    memcpy(bytes, w.said + w.said_at, n);
    w.said_at += n;
    *length = n;
    return 0;
}

static void world_close(void *ctx, int channel)
{
    (void)ctx;
    CHECK(w.channel_open);
    CHECK_INT(channel, HELPER_CHANNEL);
    w.channel_open = false;
}

static int world_end(void *ctx, bool halt, bool quick)
{
    (void)ctx;
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_KERNEL);
    CHECK(!w.channel_open);
    if (w.ntries < TRIES_MAX) {
        w.tries[w.ntries] = (struct try){w.now_ms, halt, quick};
    }
    w.ntries++;
    w.now_ms += w.end_takes_ms;
    return w.end_error;
}

/* ---- the runtime ---- */

static size_t running(enum stop_scope scope)
{
    size_t n = 0;

    for (size_t i = 0; i < JOBS_MAX; i++) {
        n += w.jobs[scope][i].runs;
    }
    return n;
}

void runtime_stop_jobs(struct runtime *rt, enum stop_scope scope, uint64_t deadline_ms,
                       uint64_t now_ms)
{
    CHECK(rt == &w.rt);
    CHECK_INT(now_ms, w.now_ms);
    CHECK_INT(w.stopped[scope], 0);
    CHECK_INT(w.helpers_stopped, 1);
    CHECK_INT(rt->shutdown.state, scope == STOP_USERS ? SHUTDOWN_USERS : SHUTDOWN_SERVICES);
    CHECK(deadline_ms <= now_ms + (scope == STOP_USERS ? SHUTDOWN_USERS_MS : SHUTDOWN_SERVICES_MS));
    CHECK(deadline_ms <= sooner(NEVER, w.began_ms + SHUTDOWN_TOTAL_MS) || deadline_ms == now_ms);
    if (scope == STOP_SYSTEM) {
        CHECK_INT(w.stopped[STOP_USERS], 1);
        CHECK(running(STOP_USERS) == 0 || w.killed_jobs[STOP_USERS] == 1);
    }
    w.stopped[scope]++;
    w.scope_deadline_ms[scope] = deadline_ms;
    for (size_t i = 0; i < JOBS_MAX; i++) {
        w.jobs[scope][i].ends_ms = after(w.jobs[scope][i].takes_ms);
    }
}

size_t runtime_running_jobs(const struct runtime *rt, enum stop_scope scope)
{
    CHECK(rt == &w.rt);
    return running(scope);
}

void runtime_kill_jobs(struct runtime *rt, enum stop_scope scope, uint64_t now_ms)
{
    CHECK(rt == &w.rt);
    CHECK_INT(w.stopped[scope], 1);
    CHECK_INT(w.killed_jobs[scope], 0);
    CHECK(running(scope) != 0);
    CHECK(now_ms >= w.scope_deadline_ms[scope]);
    w.killed_jobs[scope]++;
    for (size_t i = 0; i < JOBS_MAX; i++) {
        struct job *job = &w.jobs[scope][i];

        job->ends_ms = sooner(job->ends_ms, after(job->kill_takes_ms));
    }
}

void runtime_stop_helpers(struct runtime *rt, uint64_t now_ms)
{
    CHECK(rt == &w.rt);
    CHECK_INT(now_ms, w.now_ms);
    CHECK_INT(w.stopped[STOP_USERS], 0);
    w.helpers_stopped++;
}

/* ---- the world goes on ---- */

static void open_world(void)
{
    memset(&w, 0, sizeof(w));
    w.p.alloc = world_alloc;
    w.p.realloc = world_realloc;
    w.p.free = world_free;
    w.p.clock_monotonic_ms = world_clock;
    w.p.log_write = world_log;
    w.p.kill_pid = world_kill;
    w.p.process_list = world_list;
    w.p.helper_start = world_start;
    w.p.helper_receive = world_receive;
    w.p.helper_close = world_close;
    w.p.machine_end = world_end;
    w.rt.platform = &w.p;
    w.rt.mem = platform_alloc(&w.p);
    log_init(&w.rt.log, &w.p);
    w.now_ms = 5000;
    w.next_pid = 1000;
    w.helper_pid = HELPER_PID;
    w.end_error = EPERM;
}

static void close_world(void)
{
    CHECK_INT(w.live, 0);
    CHECK(!w.channel_open);
    free(w.processes);
    free(w.said);
    w.processes = NULL;
    w.said = NULL;
}

static void add_job(enum stop_scope scope, uint64_t takes_ms, uint64_t kill_takes_ms)
{
    for (size_t i = 0; i < JOBS_MAX; i++) {
        if (!w.jobs[scope][i].runs) {
            w.jobs[scope][i] = (struct job){true, takes_ms, kill_takes_ms, NEVER};
            return;
        }
    }
}

static void say_bytes(const void *bytes, size_t length)
{
    w.said = realloc(w.said, w.nsaid + length);
    if (w.said == NULL) {
        abort();
    }
    memcpy(w.said + w.nsaid, bytes, length);
    w.nsaid += length;
}

static void say(int32_t what, int32_t error, const char *path)
{
    unsigned char record[UNMOUNT_RECORD_BYTES] = {0};

    memcpy(record, &what, 4);
    memcpy(record + 4, &error, 4);
    memcpy(record + 8, path, strlen(path));
    say_bytes(record, sizeof(record));
}

static void begin(enum shutdown_mode mode)
{
    w.began_ms = w.now_ms;
    CHECK_INT(shutdown_begin(&w.rt, mode, w.now_ms), 0);
    CHECK(w.rt.shutting_down);
    /* The answer goes first. */
    CHECK_INT(w.helpers_stopped, 0);
    CHECK_INT(w.stopped[STOP_USERS], 0);
}

static void finish_what_ended(void)
{
    size_t kept = 0;

    for (int scope = 0; scope < 2; scope++) {
        for (size_t i = 0; i < JOBS_MAX; i++) {
            struct job *job = &w.jobs[scope][i];

            if (job->runs && job->ends_ms <= w.now_ms) {
                job->runs = false;
            }
        }
    }
    for (size_t i = 0; i < w.nprocesses; i++) {
        if (w.processes[i].ends_ms > w.now_ms) {
            w.processes[kept++] = w.processes[i];
        }
    }
    w.nprocesses = kept;
    if (w.helper_runs && w.helper_ends_ms <= w.now_ms) {
        w.helper_runs = false;
        w.helper_reaped = true;
        CHECK(!shutdown_reaped(&w.rt, w.helper_pid + 1, 0, w.now_ms));
        CHECK(shutdown_reaped(&w.rt, w.helper_pid, w.helper_killed ? SIGKILL : w.helper_status,
                              w.now_ms));
        CHECK(!shutdown_reaped(&w.rt, w.helper_pid, 0, w.now_ms));
        /* The loop does not sleep until the deadline of the disks. */
        CHECK(w.rt.shutdown.state != SHUTDOWN_DISKS ||
              w.rt.timers.first->deadline_ms <= w.now_ms + 1);
        CHECK(!w.channel_open);
    }
}

/* What the loop of the runtime does in one turn. */
static void turn(void)
{
    struct timer *t = w.rt.timers.first;
    size_t before = w.nprocesses;

    w.turn_lists = 0;
    w.turn_kills = 0;
    finish_what_ended();
    if (w.channel_open && (w.nsaid != w.said_at || w.said_without_end || w.receive_error != 0)) {
        w.receives = 0;
        CHECK(!shutdown_helper_ready(&w.rt, HELPER_CHANNEL + 1, w.now_ms));
        CHECK(shutdown_helper_ready(&w.rt, HELPER_CHANNEL, w.now_ms));
        CHECK(w.receives <= 64);
    }
    if (t != NULL && t->deadline_ms <= w.now_ms) {
        CHECK_INT(t->event, TIMER_SHUTDOWN);
        timer_disarm(&w.rt.timers, t);
        shutdown_timer(&w.rt, t, w.now_ms);
    }
    else {
        shutdown_turn(&w.rt, w.now_ms);
    }
    CHECK(w.turn_lists <= 2);
    CHECK(w.turn_kills <= before + 1);
    if (w.turn_kills > w.max_turn_kills) {
        w.max_turn_kills = w.turn_kills;
    }
    CHECK(w.rt.shutdown.state >= w.last);
    if (w.rt.shutdown.state >= SHUTDOWN_REST && w.last < SHUTDOWN_REST) {
        w.rest_began_ms = w.now_ms;
    }
    if (w.rt.shutdown.state > SHUTDOWN_DISKS && w.last <= SHUTDOWN_DISKS) {
        w.hung = w.helper_runs;
        CHECK(!w.hung || w.now_ms >= sooner(w.disks_began_ms + SHUTDOWN_DISKS_MS,
                                            w.began_ms + SHUTDOWN_TOTAL_MS));
    }
    if (w.rt.shutdown.state == SHUTDOWN_STAYED && w.last != SHUTDOWN_STAYED) {
        w.over_ms = w.now_ms;
    }
    w.last = w.rt.shutdown.state;
    if (w.last == SHUTDOWN_NONE || w.last == SHUTDOWN_STAYED) {
        CHECK(w.rt.timers.first == NULL);
    }
    else {
        /* Else the loop would sleep for ever. */
        CHECK(w.rt.timers.first != NULL && w.rt.timers.first->deadline_ms != 0);
    }
}

static uint64_t next_thing(void)
{
    uint64_t next = w.rt.timers.first != NULL ? w.rt.timers.first->deadline_ms : NEVER;

    for (int scope = 0; scope < 2; scope++) {
        for (size_t i = 0; i < JOBS_MAX; i++) {
            if (w.jobs[scope][i].runs) {
                next = sooner(next, w.jobs[scope][i].ends_ms);
            }
        }
    }
    if (w.helper_runs) {
        next = sooner(next, w.helper_ends_ms);
    }
    if (w.channel_open && w.nsaid != w.said_at && !w.said_without_end) {
        next = w.now_ms;
    }
    return next;
}

/* Until the state is over, or the machine is. */
static void run_past(enum shutdown_state state)
{
    for (unsigned n = 0; n < 20000 && w.rt.shutdown.state <= state; n++) {
        uint64_t next;

        turn();
        if (w.rt.shutdown.state > state || w.rt.shutdown.state == SHUTDOWN_STAYED) {
            return;
        }
        next = next_thing();
        CHECK(next != NEVER);
        if (next > w.now_ms) {
            w.now_ms = next;
        }
    }
    CHECK(w.rt.shutdown.state > state);
}

static void run_all(void)
{
    run_past(SHUTDOWN_KERNEL);
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_STAYED);
}

/* What the kernel was asked, with one that always refuses. */
static void check_tries(bool halt, bool hang)
{
    CHECK_INT(w.ntries, 3);
    for (size_t i = 0; i < 3; i++) {
        CHECK_INT(w.tries[i].halt, halt);
        CHECK_INT(w.tries[i].quick, hang || i == 2);
        if (i != 0) {
            CHECK_INT(w.tries[i].at_ms - w.tries[i - 1].at_ms,
                      SHUTDOWN_KERNEL_RETRY_MS + w.end_takes_ms);
        }
    }
}

/* ---- one thing after the other ---- */

static void test_nothing_runs(void)
{
    open_world();
    CHECK(!shutdown_reaped(&w.rt, 0, 0, w.now_ms));
    CHECK(!shutdown_helper_ready(&w.rt, 0, w.now_ms));
    turn();
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_NONE);
    CHECK_INT(shutdown_begin(&w.rt, (enum shutdown_mode)17, w.now_ms), EINVAL);
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_NONE);
    begin(SHUTDOWN_RESTART);
    turn();
    /* All in one turn, up to the program. */
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_DISKS);
    CHECK_INT(w.stopped[STOP_USERS], 1);
    CHECK_INT(w.stopped[STOP_SYSTEM], 1);
    run_all();
    CHECK_INT(w.tries[0].at_ms, w.began_ms);
    check_tries(false, false);
    /* Over is over. */
    CHECK_INT(shutdown_begin(&w.rt, SHUTDOWN_HALT, w.now_ms), EALREADY);
    turn();
    CHECK_INT(w.ntries, 3);
    close_world();
}

static void test_clock_at_zero(void)
{
    open_world();
    w.now_ms = 0;
    begin(SHUTDOWN_RESTART);
    CHECK(w.rt.timers.first != NULL && w.rt.timers.first->deadline_ms == 1);
    run_all();
    check_tries(false, false);
    close_world();
}

static void test_jobs_end(void)
{
    open_world();
    add_job(STOP_USERS, 300, 0);
    add_job(STOP_USERS, 700, 0);
    add_job(STOP_SYSTEM, 400, 0);
    begin(SHUTDOWN_HALT);
    run_past(SHUTDOWN_USERS);
    CHECK_INT(w.now_ms - w.began_ms, 700);
    CHECK_INT(w.scope_deadline_ms[STOP_USERS] - w.began_ms, 25000);
    CHECK_INT(w.scope_deadline_ms[STOP_SYSTEM] - w.now_ms, 35000);
    run_past(SHUTDOWN_SERVICES);
    CHECK_INT(w.now_ms - w.began_ms, 1100);
    CHECK_INT(w.killed_jobs[STOP_USERS] + w.killed_jobs[STOP_SYSTEM], 0);
    run_all();
    check_tries(true, false);
    close_world();
}

/* Everything at its worst: 25 + 35 + 7 + 20 s, and nothing waits for a dead one. */
static void test_nothing_ends(void)
{
    open_world();
    add_job(STOP_USERS, NEVER, NEVER);
    add_job(STOP_SYSTEM, NEVER, NEVER);
    add_process(NEVER, NEVER);
    w.helper_takes_ms = NEVER;
    w.helper_kill_takes_ms = NEVER;
    say(UNMOUNT_AT, 0, "/Volumes/Old");
    say(UNMOUNT_AT, 0, "/Volumes/Slow");
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_USERS);
    CHECK_INT(w.now_ms - w.began_ms, 25000);
    CHECK_INT(w.killed_jobs[STOP_USERS], 1);
    run_past(SHUTDOWN_SERVICES);
    CHECK_INT(w.now_ms - w.began_ms, 60000);
    CHECK_INT(w.killed_jobs[STOP_SYSTEM], 1);
    run_past(SHUTDOWN_REST);
    CHECK_INT(w.now_ms - w.began_ms, 67000);
    CHECK(logged("processes that do not end: 1000\n"));
    run_all();
    CHECK_INT(w.tries[0].at_ms - w.began_ms, 87000);
    CHECK(w.helper_killed);
    CHECK(logged("a disk hangs, at /Volumes/Slow\n"));
    CHECK(logged("data may be lost"));
    check_tries(false, true);
    close_world();
}

static void test_jobs_only(void)
{
    for (int stuck = 0; stuck < 2; stuck++) {
        open_world();
        add_job(STOP_USERS, 100, 0);
        add_job(STOP_SYSTEM, stuck != 0 ? NEVER : 100, NEVER);
        add_process(NEVER, NEVER);
        begin(SHUTDOWN_JOBS_ONLY);
        run_all();
        CHECK_INT(w.now_ms - w.began_ms, stuck != 0 ? 35100 : 200);
        CHECK_INT(w.killed_jobs[STOP_SYSTEM], stuck);
        CHECK_INT(w.ntries, 0);
        CHECK_INT(w.lists, 0);
        CHECK_INT(w.starts, 0);
        close_world();
    }
}

static void test_second_request(void)
{
    for (int state = SHUTDOWN_USERS; state <= SHUTDOWN_STAYED; state++) {
        struct shutdown before;

        open_world();
        add_job(STOP_USERS, 10, 0);
        add_job(STOP_SYSTEM, 10, 0);
        add_process(10, 0);
        w.helper_takes_ms = 10;
        begin(SHUTDOWN_HALT);
        run_past((enum shutdown_state)(state - 1));
        CHECK_INT(w.rt.shutdown.state, state);
        before = w.rt.shutdown;
        CHECK_INT(shutdown_begin(&w.rt, SHUTDOWN_RESTART, w.now_ms), EALREADY);
        CHECK_INT(shutdown_begin(&w.rt, SHUTDOWN_JOBS_ONLY, w.now_ms), EALREADY);
        CHECK_INT(shutdown_begin(&w.rt, (enum shutdown_mode)9, w.now_ms), EALREADY);
        CHECK(memcmp(&before, &w.rt.shutdown, sizeof(before)) == 0);
        run_all();
        check_tries(true, false);
        close_world();
    }
}

/* SIGTERM to process 1, and then somebody wants the machine to go down. */
static void test_jobs_only_first(void)
{
    for (int state = SHUTDOWN_USERS; state <= SHUTDOWN_SERVICES; state++) {
        for (int halt = 0; halt < 2; halt++) {
            open_world();
            add_job(STOP_USERS, 10, 0);
            add_job(STOP_SYSTEM, 10, 0);
            w.helper_takes_ms = 10;
            begin(SHUTDOWN_JOBS_ONLY);
            run_past((enum shutdown_state)(state - 1));
            CHECK_INT(w.rt.shutdown.state, state);
            CHECK_INT(shutdown_begin(&w.rt, SHUTDOWN_JOBS_ONLY, w.now_ms), EALREADY);
            CHECK_INT(shutdown_begin(&w.rt, (enum shutdown_mode)9, w.now_ms), EALREADY);
            CHECK_INT(shutdown_begin(&w.rt, halt != 0 ? SHUTDOWN_HALT : SHUTDOWN_RESTART, w.now_ms),
                      0);
            CHECK_INT(shutdown_begin(&w.rt, SHUTDOWN_RESTART, w.now_ms), EALREADY);
            run_all();
            check_tries(halt != 0, false);
            close_world();
        }
    }
}

static void test_rest(void)
{
    /* SIGTERM is enough: the state is over soon after the last one is. */
    open_world();
    add_process(120, 0);
    add_process(400, 0);
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK(w.now_ms - w.began_ms >= 400 && w.now_ms - w.began_ms <= 450);
    CHECK_INT(w.max_turn_kills, 2);
    run_all();
    close_world();

    /* One needs SIGKILL, and not before 3 s. */
    open_world();
    add_process(NEVER, 0);
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK(w.now_ms - w.began_ms >= 3000 && w.now_ms - w.began_ms <= 3100);
    CHECK(!logged("do not end"));
    run_all();
    close_world();

    /* The turns between two looks cost nothing, however many there are. */
    open_world();
    add_process(NEVER, NEVER);
    begin(SHUTDOWN_RESTART);
    turn();
    CHECK_INT(w.lists, 1);
    for (int i = 0; i < 1000; i++) {
        turn();
    }
    CHECK_INT(w.lists, 1);
    run_all();
    CHECK(w.lists <= SHUTDOWN_REST_TERM_MS / 50 + SHUTDOWN_REST_KILL_MS / 50 + 2);
    close_world();
}

static void test_never_a_group(void)
{
    open_world();
    w.bad_pids[0] = 0;
    w.bad_pids[1] = -1;
    w.bad_pids[2] = 1;
    w.bad_pids[3] = INT32_MIN;
    w.nbad = 4;
    add_process(NEVER, 0);
    begin(SHUTDOWN_RESTART);
    /* world_kill checks each pid. These four are not worth a wait. */
    run_past(SHUTDOWN_REST);
    CHECK(w.now_ms - w.began_ms <= 3100);
    run_all();
    close_world();
}

static void test_fork_bomb(void)
{
    open_world();
    w.fork_bomb = true;
    for (int i = 0; i < 20; i++) {
        add_process(NEVER, 0);
    }
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK_INT(w.now_ms - w.began_ms, 7000);
    run_all();
    check_tries(false, false);
    close_world();
}

static void test_lists(void)
{
    /* The kernel does not say, or there is no such call. */
    for (int hook = 0; hook < 2; hook++) {
        open_world();
        add_process(NEVER, NEVER);
        if (hook != 0) {
            w.p.process_list = NULL;
        }
        w.list_error = ENOTSUP;
        w.list_fails = 1;
        begin(SHUTDOWN_RESTART);
        run_all();
        CHECK_INT(w.tries[0].at_ms, w.began_ms);
        check_tries(false, false);
        close_world();
    }

    /* It never works. */
    open_world();
    w.list_error = ENOMEM;
    w.list_fails = 1000000;
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK_INT(w.now_ms - w.began_ms, 7000);
    run_all();
    close_world();

    /* It works later. */
    open_world();
    add_process(NEVER, 0);
    w.list_error = ENOMEM;
    w.list_fails = 3;
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK(w.now_ms - w.began_ms <= 3200);
    run_all();
    close_world();

    /* The first list fails, and SIGTERM is sent all the same. */
    open_world();
    add_process(0, NEVER);
    w.list_error = ENOMEM;
    w.list_fails = 3;
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK(w.now_ms - w.began_ms <= 300);
    run_all();
    close_world();

    /* A count that is not true. */
    open_world();
    add_process(NEVER, 0);
    w.list_lies = SIZE_MAX;
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK_INT(w.now_ms - w.began_ms, 3050);
    run_all();
    close_world();
}

static void test_many_processes(void)
{
    struct timespec from;
    struct timespec to;

    for (int memory = 0; memory < 2; memory++) {
        open_world();
        for (int i = 0; i < 10000; i++) {
            add_process(NEVER, 0);
        }
        w.no_memory = memory == 0;
        begin(SHUTDOWN_RESTART);
        (void)clock_gettime(CLOCK_MONOTONIC, &from);
        run_past(SHUTDOWN_REST);
        (void)clock_gettime(CLOCK_MONOTONIC, &to);
        CHECK_INT(w.nprocesses, 0);
        CHECK_INT(w.max_turn_kills, memory != 0 ? 10000 : 1024);
        CHECK(w.now_ms - w.began_ms <= 4000);
        printf("10000 processes, %s memory: %u lists, %ld us in all\n",
               memory != 0 ? "with" : "without", w.lists,
               (long)((to.tv_sec - from.tv_sec) * 1000000 + (to.tv_nsec - from.tv_nsec) / 1000));
        run_all();
        close_world();
    }

    /* More than one turn takes on. */
    open_world();
    for (int i = 0; i < 40000; i++) {
        add_process(NEVER, 0);
    }
    begin(SHUTDOWN_RESTART);
    run_past(SHUTDOWN_REST);
    CHECK_INT(w.nprocesses, 0);
    CHECK_INT(w.max_turn_kills, 32768);
    run_all();
    close_world();
}

static void test_helper(void)
{
    static const int statuses[] = {EXITED(0), EXITED(16), SIGSEGV};

    for (size_t i = 0; i < 3; i++) {
        open_world();
        w.helper_takes_ms = 1500;
        w.helper_status = statuses[i];
        w.chunk = 7;
        say(UNMOUNT_AT, 0, "/a");
        say(UNMOUNT_FORCED, 16, "/a");
        say(UNMOUNT_FAILED, 5, "/b\n\x7f");
        say(UNMOUNT_LIST, 12, "");
        begin(SHUTDOWN_RESTART);
        run_all();
        /* It did not hang, whatever else it did. */
        check_tries(false, false);
        CHECK_INT(w.tries[0].at_ms - w.began_ms, 1500);
        CHECK(logged("/a was unmounted by force: 16\n"));
        CHECK(logged("/b?? stays mounted: 5\n"));
        CHECK(logged("not all mounts are known: 12\n"));
        CHECK_INT(logged("not all disks are unmounted: 16\n"), i == 1);
        CHECK_INT(logged("ended by signal 11\n"), i == 2);
        close_world();
    }

    for (int i = 0; i < 4; i++) {
        open_world();
        w.start_error = i == 0 ? EAGAIN : 0;
        w.p.helper_start = i == 1 ? NULL : world_start;
        w.helper_pid = i == 2 ? 0 : i == 3 ? 1 : HELPER_PID;
        begin(SHUTDOWN_RESTART);
        run_all();
        CHECK_INT(w.tries[0].at_ms, w.began_ms);
        CHECK(logged("cannot start launchd_unmount"));
        check_tries(false, false);
        close_world();
    }

    /* It hangs, and is gone after SIGKILL: the disks count as hanging all the same. */
    open_world();
    w.helper_takes_ms = NEVER;
    w.helper_kill_takes_ms = 500;
    say(UNMOUNT_AT, 0, "");
    begin(SHUTDOWN_RESTART);
    run_all();
    CHECK(logged("a disk hangs in sync\n"));
    CHECK(w.helper_reaped);
    check_tries(false, true);
    close_world();

    /* Without a way to kill it, too. */
    open_world();
    w.helper_takes_ms = NEVER;
    w.p.kill_pid = NULL;
    begin(SHUTDOWN_RESTART);
    run_all();
    check_tries(false, true);
    close_world();

    /* It never stops talking. */
    open_world();
    w.helper_takes_ms = NEVER;
    w.helper_kill_takes_ms = NEVER;
    w.said_without_end = true;
    begin(SHUTDOWN_RESTART);
    run_all();
    CHECK_INT(w.tries[0].at_ms - w.began_ms, 20000);
    check_tries(false, true);
    close_world();

    /* The channel fails, and the program ends well. */
    open_world();
    w.helper_takes_ms = 800;
    w.receive_error = EPROTO;
    begin(SHUTDOWN_RESTART);
    run_all();
    CHECK(logged("sent nonsense"));
    CHECK_INT(w.tries[0].at_ms - w.began_ms, 800);
    check_tries(false, false);
    close_world();
}

static void test_kernel(void)
{
    open_world();
    w.end_error = EPERM;
    w.end_takes_ms = 4000;
    begin(SHUTDOWN_HALT);
    run_all();
    check_tries(true, false);
    close_world();

    /* Somebody else's reboot(2) writes the disks: only after a minute is it cut off. */
    open_world();
    w.end_error = EBUSY;
    begin(SHUTDOWN_RESTART);
    run_all();
    CHECK(w.now_ms - w.began_ms >= SHUTDOWN_KERNEL_BUSY_MS);
    CHECK(w.now_ms - w.began_ms <= SHUTDOWN_KERNEL_BUSY_MS + 4 * SHUTDOWN_KERNEL_RETRY_MS);
    CHECK(w.ntries > 50 && w.ntries < 70);
    for (size_t i = 0; i < TRIES_MAX && i < 55; i++) {
        CHECK(!w.tries[i].quick);
    }
    close_world();

    /* One that says it worked and comes back did not work. */
    open_world();
    w.end_error = 0;
    begin(SHUTDOWN_RESTART);
    run_all();
    check_tries(false, false);
    close_world();

    open_world();
    w.p.machine_end = NULL;
    begin(SHUTDOWN_RESTART);
    run_all();
    CHECK_INT(w.ntries, 0);
    close_world();
}

/* A loop that was held up: no state gets time that is not there. */
static void test_late(void)
{
    open_world();
    add_job(STOP_USERS, NEVER, NEVER);
    add_job(STOP_SYSTEM, NEVER, NEVER);
    add_process(NEVER, NEVER);
    begin(SHUTDOWN_RESTART);
    turn();
    w.now_ms += 88000;
    turn();
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_SERVICES);
    CHECK_INT(w.rt.shutdown.deadline_ms - w.began_ms, 90000);
    run_all();
    CHECK_INT(w.tries[0].at_ms - w.began_ms, 90000);
    /* Nobody knows that a disk hangs, so the kernel writes. */
    CHECK_INT(w.starts, 0);
    check_tries(false, false);
    close_world();
}

static void test_names(void)
{
    for (int i = SHUTDOWN_NONE; i <= SHUTDOWN_STAYED; i++) {
        CHECK(shutdown_state_name((enum shutdown_state)i)[0] != '\0');
        for (int j = SHUTDOWN_NONE; j < i; j++) {
            CHECK(strcmp(shutdown_state_name((enum shutdown_state)i),
                         shutdown_state_name((enum shutdown_state)j)) != 0);
        }
    }
    CHECK(strcmp(shutdown_state_name((enum shutdown_state)99), "unknown") == 0);
    CHECK(strcmp(shutdown_state_name((enum shutdown_state) - 1), "unknown") == 0);
}

/* ---- all of it by chance ---- */

static uint64_t some_time(uint32_t longest)
{
    switch (random_below(4)) {
    case 0:
        return 0;
    case 1:
        return NEVER;
    default:
        return random_below(longest);
    }
}

static void random_bytes(void)
{
    unsigned n = random_below(12);

    for (unsigned i = 0; i < n; i++) {
        unsigned char bytes[UNMOUNT_RECORD_BYTES];
        int32_t what = (int32_t)random_below(7) - 1;
        size_t length = sizeof(bytes);

        for (size_t j = 0; j < sizeof(bytes); j++) {
            bytes[j] = (unsigned char)random_below(256);
        }
        if (random_below(4) != 0) {
            memcpy(bytes, &what, sizeof(what));
        }
        if (random_below(4) != 0) {
            bytes[8 + random_below(UNMOUNT_PATH_BYTES)] = 0;
        }
        if (random_below(8) == 0) {
            length = random_below(sizeof(bytes)) + 1;
        }
        say_bytes(bytes, length);
    }
}

static void random_world(void)
{
    enum shutdown_mode mode = (enum shutdown_mode)random_below(3);
    uint64_t late = 0;
    unsigned turns = 0;

    open_world();
    w.now_ms = random_below(100000);
    for (int scope = 0; scope < 2; scope++) {
        for (uint32_t n = random_below(4); n != 0; n--) {
            add_job((enum stop_scope)scope, some_time(50000), some_time(5000));
        }
    }
    for (uint32_t n = random_below(random_below(50) == 0 ? 3000 : 6); n != 0; n--) {
        add_process(some_time(8000), some_time(6000));
    }
    w.fork_bomb = random_below(8) == 0 && w.nprocesses < 10;
    w.no_memory = random_below(4) == 0;
    if (random_below(6) == 0) {
        w.list_error = random_below(2) != 0 ? ENOMEM : ENOTSUP;
        w.list_fails = (int)random_below(200);
    }
    w.start_error = random_below(8) == 0 ? EAGAIN : 0;
    w.helper_takes_ms = some_time(30000);
    w.helper_kill_takes_ms = some_time(4000);
    w.helper_status = (int)random_below(3) == 0 ? SIGKILL : EXITED(random_below(3));
    w.chunk = random_below(300);
    w.said_without_end = random_below(16) == 0;
    w.receive_error = random_below(16) == 0 ? EPROTO : 0;
    random_bytes();
    w.end_error = random_below(2) != 0 ? EIO : EPERM;
    w.end_takes_ms = random_below(3) == 0 ? random_below(3000) : 0;
    if (random_below(16) == 0) {
        w.p.process_list = NULL;
    }
    if (random_below(16) == 0) {
        w.p.kill_pid = NULL;
    }
    if (random_below(16) == 0) {
        w.p.helper_start = NULL;
    }
    if (random_below(16) == 0) {
        w.p.machine_end = NULL;
    }
    begin(mode);
    while (w.rt.shutdown.state != SHUTDOWN_STAYED && turns++ < 20000) {
        uint64_t next;

        turn();
        if (random_below(4) == 0) {
            enum shutdown_mode wish = (enum shutdown_mode)random_below(3);
            bool upgrade = mode == SHUTDOWN_JOBS_ONLY && wish != mode &&
                           w.rt.shutdown.state <= SHUTDOWN_SERVICES;

            CHECK_INT(shutdown_begin(&w.rt, wish, w.now_ms), upgrade ? 0 : EALREADY);
            mode = upgrade ? wish : mode;
        }
        next = next_thing();
        if (next != NEVER && next > w.now_ms) {
            /* Something else wakes the loop, or it comes too late. */
            uint32_t chance = random_below(8);

            if (chance == 0) {
                next = w.now_ms + random_below((uint32_t)(next - w.now_ms) + 1);
            }
            else if (chance == 1 && w.rt.shutdown.state < SHUTDOWN_KERNEL && late < 3000) {
                uint32_t more = random_below(300);

                late += more;
                next += more;
            }
            w.now_ms = next;
        }
    }
    CHECK_INT(w.rt.shutdown.state, SHUTDOWN_STAYED);
    CHECK_INT(w.stopped[STOP_USERS], 1);
    CHECK_INT(w.stopped[STOP_SYSTEM], 1);
    if (mode == SHUTDOWN_JOBS_ONLY) {
        CHECK_INT(w.ntries, 0);
        CHECK_INT(w.lists, 0);
        CHECK_INT(w.starts, 0);
        CHECK(w.over_ms - w.began_ms <= 60000 + late);
    }
    else if (w.p.machine_end == NULL) {
        CHECK_INT(w.ntries, 0);
        CHECK(w.over_ms - w.began_ms <= SHUTDOWN_TOTAL_MS + 300);
    }
    else {
        CHECK_INT(w.ntries, 3);
        /* The total holds, but for the last turn that came late. */
        CHECK(w.tries[0].at_ms - w.began_ms <= SHUTDOWN_TOTAL_MS + 300);
        for (size_t i = 0; i < 3; i++) {
            CHECK_INT(w.tries[i].halt, mode == SHUTDOWN_HALT);
            CHECK_INT(w.tries[i].quick, w.hung || i == 2);
            if (i != 0) {
                CHECK(w.tries[i].at_ms - w.tries[i - 1].at_ms >= SHUTDOWN_KERNEL_RETRY_MS);
            }
        }
        CHECK_INT(w.helper_killed, w.hung && w.p.kill_pid != NULL);
        /* There is time for the disks unless the loop was late. */
        CHECK(w.starts != 0 || w.p.helper_start == NULL || late > 0);
    }
    close_world();
}

int main(void)
{
    test_nothing_runs();
    test_clock_at_zero();
    test_jobs_end();
    test_nothing_ends();
    test_jobs_only();
    test_second_request();
    test_jobs_only_first();
    test_rest();
    test_never_a_group();
    test_fork_bomb();
    test_lists();
    test_many_processes();
    test_helper();
    test_kernel();
    test_late();
    test_names();
    for (int i = 0; i < 20000; i++) {
        random_world();
    }
    printf("states: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
