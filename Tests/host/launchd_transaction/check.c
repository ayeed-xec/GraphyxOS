/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Services/launchd/src/transaction.c with a platform of its own: one process, which the
 * model of the kernel tracks, and hooks that fail in every way they can.
 */

#include "kernel.h"
#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PID 77

static int checks;
static int failures;

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        checks++;                                                                                  \
        if (g_ != w_) {                                                                            \
            failures++;                                                                            \
            printf("%s:%d: failed: %s = %lld, want %lld\n", __FILE__, __LINE__, #got, g_, w_);     \
        }                                                                                          \
    } while (0)

/* ---- the platform ---- */

struct played {
    struct platform p;
    struct kernel_process process;
    bool runs;
    int end_error;   /* process_end fails with it */
    int kill_error;  /* kill_pid does */
    int dirty_error; /* process_dirty does */
    int signals[4];  /* that the process got */
    int nsignals;
    int logs;
    char last_log[512];
};

static void deliver(struct played *p, int sig)
{
    if (p->nsignals < 4) {
        p->signals[p->nsignals] = sig;
    }
    p->nsignals++;
}

static int played_end(void *ctx, pid_t pid, int *sig)
{
    struct played *p = ctx;

    CHECK_INT(pid, PID);
    if (p->end_error != 0) {
        return p->end_error;
    }
    if (!p->runs) {
        return ESRCH;
    }
    *sig = kernel_terminate(&p->process);
    deliver(p, *sig);
    return 0;
}

static int played_dirty(void *ctx, pid_t pid, uint32_t *flags)
{
    struct played *p = ctx;

    CHECK_INT(pid, PID);
    if (p->dirty_error != 0 || !p->runs) {
        return p->dirty_error != 0 ? p->dirty_error : ESRCH;
    }
    *flags = kernel_get(&p->process);
    return 0;
}

static int played_kill(void *ctx, pid_t pid, int sig)
{
    struct played *p = ctx;

    CHECK_INT(pid, PID);
    if (p->kill_error != 0 || !p->runs) {
        return p->kill_error != 0 ? p->kill_error : ESRCH;
    }
    deliver(p, sig);
    return 0;
}

static void played_log(void *ctx, enum log_level level, const char *line, size_t length)
{
    struct played *p = ctx;

    (void)level;
    p->logs++;
    snprintf(p->last_log, sizeof(p->last_log), "%.*s", (int)length, line);
}

static void played_init(struct played *p)
{
    memset(p, 0, sizeof(*p));
    p->p.ctx = p;
    p->p.log_write = played_log;
    p->p.process_end = played_end;
    p->p.process_dirty = played_dirty;
    p->p.kill_pid = played_kill;
    p->runs = true;
}

/* ---- the keys ---- */

static void *plain_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *plain_realloc(void *ctx, void *memory, size_t size)
{
    (void)ctx;
    return realloc(memory, size);
}

static void plain_free(void *ctx, void *memory)
{
    (void)ctx;
    free(memory);
}

static const struct alloc mem = {
    .alloc = plain_alloc, .realloc = plain_realloc, .free = plain_free};

static struct transaction_def parse(struct played *p, const char *keys)
{
    struct transaction_def def;
    struct log log;
    struct plist *plist;
    const char *why = NULL;
    char text[1024];
    int length = snprintf(text, sizeof(text),
                          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                          "<plist version=\"1.0\"><dict>%s</dict></plist>",
                          keys);

    played_init(p);
    log_init(&log, &p->p);
    /* What was there before does not count. */
    memset(&def, 0xff, sizeof(def));
    plist = plist_parse(&mem, (const unsigned char *)text, (size_t)length, &why);
    CHECK_INT(plist != NULL, 1);
    transaction_parse(&log, "org.example.job", plist, &def);
    plist_free(&mem, plist);
    return def;
}

#define ENABLED "<key>EnableTransactions</key><true/>"
#define PRESSURED "<key>EnablePressuredExit</key><true/>"
#define TIME_OUT(value) "<key>TimeOut</key>" value

static void test_keys(void)
{
    static const struct {
        const char *keys;
        struct transaction_def def;
        uint32_t flags;
        int logs;
    } rows[] = {
        {"", {false, false, 0}, 0, 0},
        {ENABLED, {true, false, 0}, PROC_DIRTY_TRACK, 0},
        {PRESSURED, {true, true, 0}, PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, 0},
        {ENABLED PRESSURED, {true, true, 0}, PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, 0},
        {"<key>EnableTransactions</key><false/>", {false, false, 0}, 0, 0},
        {"<key>EnableTransactions</key><false/>" PRESSURED,
         {true, true, 0},
         PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT,
         0},
        {"<key>EnableTransactions</key><integer>1</integer>", {false, false, 0}, 0, 1},
        {"<key>EnablePressuredExit</key><string>yes</string>", {false, false, 0}, 0, 1},
        {ENABLED TIME_OUT("<integer>30</integer>"), {true, false, 30}, PROC_DIRTY_TRACK, 0},
        {TIME_OUT("<integer>0</integer>") ENABLED, {true, false, 0}, PROC_DIRTY_TRACK, 0},
        {TIME_OUT("<integer>30</integer>"), {false, false, 0}, 0, 1},
        {ENABLED TIME_OUT("<integer>-1</integer>"), {true, false, 0}, PROC_DIRTY_TRACK, 1},
        {ENABLED TIME_OUT("<integer>3153600000</integer>"),
         {true, false, 3153600000u},
         PROC_DIRTY_TRACK,
         0},
        {ENABLED TIME_OUT("<integer>3153600001</integer>"), {true, false, 0}, PROC_DIRTY_TRACK, 1},
        {ENABLED TIME_OUT("<integer>4294967326</integer>"), {true, false, 0}, PROC_DIRTY_TRACK, 1},
        {ENABLED TIME_OUT("<true/>"), {true, false, 0}, PROC_DIRTY_TRACK, 1},
        {ENABLED TIME_OUT("<string>30</string>"), {true, false, 0}, PROC_DIRTY_TRACK, 1},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        struct played p;
        struct transaction_def def = parse(&p, rows[i].keys);
        struct kernel_process process = {0};
        bool kill;

        CHECK_INT(def.enabled, rows[i].def.enabled);
        CHECK_INT(def.pressured, rows[i].def.pressured);
        CHECK_INT(def.idle_s, rows[i].def.idle_s);
        CHECK_INT(transaction_track_flags(&def), rows[i].flags);
        CHECK_INT(p.logs, rows[i].logs);
        CHECK_INT(p.logs == 0 || strstr(p.last_log, "org.example.job: ") != NULL, 1);
        /* The kernel takes them all. */
        CHECK_INT(kernel_track(&process, rows[i].flags, &kill), 0);
        CHECK_INT(kill, 0);
    }
}

/* Any keys with any value of any type: the result is always one that launchd can use. */
static void test_random_keys(void)
{
    static const char *const keys[] = {"EnableTransactions", "EnablePressuredExit", "TimeOut"};
    static const char *const values[] = {
        "<true/>",
        "<false/>",
        "<integer>7</integer>",
        "<integer>-7</integer>",
        "<integer>9223372036854775807</integer>",
        "<integer>-9223372036854775808</integer>",
        "<string>1</string>",
        "<array/>",
        "<dict/>",
        "<real>1.5</real>",
        "<data></data>",
    };
    uint32_t state = 4711;

    for (int i = 0; i < 20000; i++) {
        struct transaction_def def;
        struct played p;
        char text[512] = "";
        size_t length = 0;

        for (size_t k = 0; k < 3; k++) {
            state = state * 1664525u + 1013904223u;
            if ((state >> 28) % 4 != 0) {
                length += (size_t)snprintf(
                    text + length, sizeof(text) - length, "<key>%s</key>%s", keys[k],
                    values[(state >> 8) % (sizeof(values) / sizeof(values[0]))]);
            }
        }
        def = parse(&p, text);
        CHECK_INT(!def.enabled && (def.pressured || def.idle_s != 0), 0);
        CHECK_INT(def.idle_s != 0 && def.idle_s != 7, 0);
        CHECK_INT(p.logs <= 3, 1);
    }
}

/* ---- the state ---- */

static void job_init(struct played *p, struct runtime *rt, struct service *svc)
{
    bool kill;

    played_init(p);
    memset(rt, 0, sizeof(*rt));
    memset(svc, 0, sizeof(*svc));
    rt->platform = &p->p;
    log_init(&rt->log, &p->p);
    snprintf(svc->def.label, sizeof(svc->def.label), "org.example.job");
    svc->def.transactions.enabled = true;
    svc->pid = PID;
    CHECK_INT(kernel_track(&p->process, transaction_track_flags(&svc->def.transactions), &kill), 0);
}

static void test_state(void)
{
    static struct runtime rt;
    static struct service svc;
    struct played p;
    bool kill;

    job_init(&p, &rt, &svc);
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_CLEAN);
    kernel_set(&p.process, true, true, &kill);
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_BUSY);
    p.dirty_error = EPERM;
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_UNTRACKED);
    p.dirty_error = 0;
    /* It called exec, which ends the tracking. */
    kernel_new_proc(&p.process);
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_UNTRACKED);
    p.p.process_dirty = NULL;
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_UNTRACKED);
    job_init(&p, &rt, &svc);
    svc.pid = 0;
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_UNTRACKED);
    job_init(&p, &rt, &svc);
    svc.def.transactions.enabled = false;
    CHECK_INT(transaction_state(&rt, &svc), TRANSACTION_UNTRACKED);
}

/* ---- the end ---- */

static void test_end(void)
{
    static struct runtime rt;
    static struct service svc;
    static const int errors[] = {EPERM, ENOTSUP, EINVAL, ENOSYS, EIO, -1};
    struct played p;
    bool kill;

    job_init(&p, &rt, &svc);
    CHECK_INT(transaction_end(&rt, &svc), SIGKILL);
    CHECK_INT(p.nsignals, 1);
    CHECK_INT(p.signals[0], SIGKILL);

    job_init(&p, &rt, &svc);
    kernel_set(&p.process, true, true, &kill);
    CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
    CHECK_INT(p.nsignals, 1);
    CHECK_INT(p.signals[0], SIGTERM);

    /* Before the library has turned the tracking on. */
    job_init(&p, &rt, &svc);
    kernel_new_proc(&p.process);
    CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
    CHECK_INT(p.signals[0], SIGTERM);

    /* Gone: nothing was sent, and there is nothing to say. */
    job_init(&p, &rt, &svc);
    p.runs = false;
    p.kill_error = EPERM; /* nobody asks */
    CHECK_INT(transaction_end(&rt, &svc), 0);
    CHECK_INT(p.nsignals + p.logs, 0);

    /* Whatever fails, a job that runs gets a signal. */
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        job_init(&p, &rt, &svc);
        p.end_error = errors[i];
        CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
        CHECK_INT(p.nsignals, 1);
        CHECK_INT(p.signals[0], SIGTERM);
        CHECK_INT(p.logs, 0);

        /* It went between the two calls. */
        job_init(&p, &rt, &svc);
        p.end_error = errors[i];
        p.runs = false;
        CHECK_INT(transaction_end(&rt, &svc), 0);

        /* Nothing helps: the log says so, and ExitTimeOut goes on. */
        job_init(&p, &rt, &svc);
        p.end_error = errors[i];
        p.kill_error = errors[i];
        CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
        CHECK_INT(p.nsignals, 0);
        CHECK_INT(p.logs, 1);
    }

    job_init(&p, &rt, &svc);
    p.p.process_end = NULL;
    CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
    CHECK_INT(p.signals[0], SIGTERM);
    p.p.kill_pid = NULL;
    CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
    CHECK_INT(p.nsignals, 1);

    /* A job without transactions is not ended by whether it looks idle. */
    job_init(&p, &rt, &svc);
    svc.def.transactions.enabled = false;
    CHECK_INT(transaction_end(&rt, &svc), SIGTERM);
    CHECK_INT(p.nsignals, 1);
    CHECK_INT(p.signals[0], SIGTERM);

    /* Never to a group or to everybody. */
    job_init(&p, &rt, &svc);
    svc.pid = 0;
    CHECK_INT(transaction_end(&rt, &svc), 0);
    svc.pid = -1;
    CHECK_INT(transaction_end(&rt, &svc), 0);
    CHECK_INT(p.nsignals, 0);
}

int main(void)
{
    test_keys();
    test_random_keys();
    test_state();
    test_end();
    printf("launchd_transaction: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
