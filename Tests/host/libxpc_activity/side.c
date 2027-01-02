/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "side.h"

#include "activity.h"
#include "control.h"
#include "fake_platform.h"
#include "manage.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One request; the thread that sent it waits. */
struct exchange {
    struct exchange *next;
    control_reply_t right;
    bool done;
    unsigned char *bytes;
    size_t length;
};

static struct fake_platform f;
static struct runtime rt;
static struct service *job;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* launchd has one thread */
static pthread_cond_t answered = PTHREAD_COND_INITIALIZER;
static struct exchange *exchanges;
static control_reply_t next_right;
static int waiting; /* requests that control_handle did not answer at once */
static bool open;   /* the library's thread may ask once more after a test: nobody is there */
static bool is_job;
static int process;

static int take_reply(void *ctx, control_reply_t right, const unsigned char *bytes, size_t length)
{
    struct exchange **link = &exchanges;

    (void)ctx;
    while (*link != NULL && (*link)->right != right) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        printf("side.c: an answer to nobody\n");
        abort();
    }
    if (bytes != NULL) {
        (*link)->bytes = malloc(length);
        if ((*link)->bytes == NULL) {
            abort();
        }
        memcpy((*link)->bytes, bytes, length);
        (*link)->length = length;
    }
    (*link)->done = true;
    *link = (*link)->next;
    pthread_cond_broadcast(&answered);
    return 0;
}

static void settle(void)
{
    for (int i = 0; i < 4; i++) {
        runtime_turn(&rt, 0);
    }
}

void side_begin(void)
{
    static const char text[] =
        "<plist><dict><key>Label</key><string>job</string><key>ProgramArguments</key><array>"
        "<string>/bin/job</string></array><key>ThrottleInterval</key><integer>1</integer>"
        "</dict></plist>";
    const char *why;

    pthread_mutex_lock(&lock);
    fake_platform_init(&f);
    f.now_ms = 1000;
    f.p.control_reply = take_reply;
    next_right = 1;
    waiting = 0;
    if (runtime_init(&rt, &f.p, NULL, 0) != 0 || runtime_load(&rt) != 0) {
        abort();
    }
    if (rt.control == NULL) {
        abort();
    }
    if (manage_load(&rt, &rt.system, (const unsigned char *)text, strlen(text), false, &job,
                    &why) != 0) {
        abort();
    }
    (void)runtime_event(&rt, job, EV_START, NULL);
    settle();
    is_job = true;
    open = true;
    pthread_mutex_unlock(&lock);
}

int side_end(void)
{
    int left;

    pthread_mutex_lock(&lock);
    open = false;
    runtime_free(&rt);
    left = (f.live != 0) + (f.nwatches != 0) + (exchanges != NULL);
    if (left != 0) {
        printf("side.c: %ld blocks, %d watches left\n", f.live, (int)f.nwatches);
    }
    fake_platform_free(&f);
    pthread_mutex_unlock(&lock);
    return left;
}

void side_be_job(void)
{
    pthread_mutex_lock(&lock);
    is_job = true;
    pthread_mutex_unlock(&lock);
}

void side_be_process(int pid)
{
    pthread_mutex_lock(&lock);
    is_job = false;
    process = pid;
    fake_client_start(&f, pid, 1);
    pthread_mutex_unlock(&lock);
}

void side_forked(int pid)
{
    pthread_mutex_init(&lock, NULL);
    pthread_cond_init(&answered, NULL);
    side_be_process(pid);
}

static struct activity_caller caller(void)
{
    struct activity_caller c = {is_job ? job->pid : process, 1, 0};

    return c;
}

void side_job_ends(void)
{
    pthread_mutex_lock(&lock);
    fake_exit_child(&f, job->pid, 0);
    settle();
    pthread_mutex_unlock(&lock);
}

int side_job_runs(void)
{
    int runs;

    pthread_mutex_lock(&lock);
    runs = (int)job->runs;
    pthread_mutex_unlock(&lock);
    return runs;
}

void side_register(const char *name, uint64_t delay_s, uint64_t interval_s)
{
    struct activity_criteria criteria = {delay_s * 1000, 0, interval_s * 1000, interval_s != 0};
    struct activity_caller c;

    pthread_mutex_lock(&lock);
    c = caller();
    if (activity_set(&rt, &c, name, &criteria) != 0) {
        abort();
    }
    settle();
    pthread_mutex_unlock(&lock);
}

struct side_activity side_look(const char *name)
{
    struct side_activity out = {0};
    struct activity_criteria criteria;
    enum activity_state state;
    struct activity_caller c;
    int error;

    pthread_mutex_lock(&lock);
    c = caller();
    error = activity_get(&rt, &c, name, &criteria, &state);
    if (error == 0) {
        out.state = (int)state;
        out.delay_ms = criteria.delay_ms;
        out.grace_ms = criteria.grace_ms;
        out.interval_ms = criteria.interval_ms;
        out.repeating = criteria.repeating;
    }
    else {
        out.state = -error;
    }
    pthread_mutex_unlock(&lock);
    return out;
}

int side_waiting(void)
{
    int count;

    pthread_mutex_lock(&lock);
    count = waiting;
    pthread_mutex_unlock(&lock);
    return count;
}

bool side_logged(const char *text)
{
    bool found;

    pthread_mutex_lock(&lock);
    found = fake_log_count_with(&f, text) != 0;
    pthread_mutex_unlock(&lock);
    return found;
}

void side_pass(uint64_t seconds)
{
    pthread_mutex_lock(&lock);
    f.now_ms += seconds * 1000;
    settle();
    pthread_mutex_unlock(&lock);
}

void side_shut_down(void)
{
    pthread_mutex_lock(&lock);
    fake_add_signal(&f, SIGTERM);
    settle();
    pthread_mutex_unlock(&lock);
}

bool side_exchange(const unsigned char *bytes, size_t length, unsigned char **reply,
                   size_t *reply_length)
{
    struct exchange exchange;
    struct control_request request;

    memset(&exchange, 0, sizeof(exchange));
    memset(&request, 0, sizeof(request));
    pthread_mutex_lock(&lock);
    if (!open) {
        pthread_mutex_unlock(&lock);
        return false;
    }
    exchange.right = next_right++;
    exchange.next = exchanges;
    exchanges = &exchange;
    request.bytes = bytes;
    request.length = length;
    request.pid = caller().pid;
    request.token[5] = (uint32_t)request.pid;
    request.token[7] = 1;
    request.reply = exchange.right;
    control_handle(rt.control, &request);
    settle();
    if (!exchange.done) {
        waiting++;
        while (!exchange.done) {
            pthread_cond_wait(&answered, &lock);
        }
        waiting--;
    }
    pthread_mutex_unlock(&lock);
    *reply = exchange.bytes;
    *reply_length = exchange.length;
    return exchange.bytes != NULL;
}
