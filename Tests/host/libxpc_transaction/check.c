/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Libraries/libxpc/src/transaction.c and the messages that hold transactions, on the played
 * system of played.c. Many cases end the process, so each runs in one of its own, and the
 * parent sees in `shared` how it ended.
 */

#include "internal.h"
#include "kernel.h"
#include "model.h"
#include "played.h"
#include "transaction.h"

#include <errno.h>
#include <os/object.h>
#include <os/transaction_private.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/private.h>

XPC_EXPORT void xpc_atfork_child(void);

#define SECOND 1000000000ull
#define NAME "org.example.busy"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        __atomic_add_fetch(&shared->checks, 1, __ATOMIC_RELAXED);                                  \
        if (!(cond)) {                                                                             \
            __atomic_add_fetch(&shared->failures, 1, __ATOMIC_RELAXED);                            \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                              \
            fflush(stdout);                                                                        \
        }                                                                                          \
    } while (0)

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        __atomic_add_fetch(&shared->checks, 1, __ATOMIC_RELAXED);                                  \
        if (g_ != w_) {                                                                            \
            __atomic_add_fetch(&shared->failures, 1, __ATOMIC_RELAXED);                            \
            printf("%s:%d: failed: %s = %lld, want %lld\n", __FILE__, __LINE__, #got, g_, w_);     \
            fflush(stdout);                                                                        \
        }                                                                                          \
    } while (0)

/* The other threads get up to 10 s to do what a check waits for. */
#define EVENTUALLY(cond)                                                                           \
    do {                                                                                           \
        for (int i_ = 0; i_ < 20000 && !(cond); i_++) {                                            \
            usleep(500);                                                                           \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

static uint32_t seed;

static uint32_t next_random(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

enum ending { RETURNED, KILLED, LEFT, WRONG };

/* Runs the function in a process of its own and says how that ended. */
static enum ending ending_of(void (*function)(void))
{
    int status = 0;
    pid_t child;

    shared->killed = 0;
    shared->left = 0;
    shared->cut_off = 0;
    shared->handled = 0;
    shared->end = 0;
    fflush(stdout);
    child = fork();
    if (child == 0) {
        alarm(60);
        forget_kernel();
        function();
        fflush(stdout);
        _exit(42);
    }
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    CHECK_INT(shared->cut_off, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 42) {
        return RETURNED;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGKILL && shared->killed == 1) {
        return KILLED;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && shared->left == 1) {
        return LEFT;
    }
    printf("wait status %#x\n", (unsigned)status);
    return WRONG;
}

static void set_variable(pid_t pid, uint32_t flags, uint64_t seconds)
{
    char value[64];

    snprintf(value, sizeof(value), "%d:%u:%llu", (int)pid, flags, (unsigned long long)seconds);
    setenv(XPC_TRANSACTIONS_VARIABLE, value, 1);
}

static void start(uint32_t flags, uint64_t seconds)
{
    set_variable(getpid(), flags, seconds);
    xpc_transaction_start();
}

/* ---- the model of the kernel ---- */

static void test_kernel(void)
{
    struct kernel_process p = {0};
    bool kill;

    CHECK_INT(kernel_set(&p, true, true, &kill), EINVAL);
    CHECK_INT(kernel_terminate(&p), SIGTERM);
    kernel_new_proc(&p);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_ALLOW_IDLE_EXIT, &kill), EINVAL);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_TRACK | PROC_DIRTY_DEFER, &kill), EINVAL);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_TRACK, &kill), 0);
    CHECK(!kernel_kill_idle(&p));
    CHECK_INT(kernel_set(&p, true, false, &kill), EALREADY);
    CHECK_INT(kernel_set(&p, true, true, &kill), 0);
    CHECK_INT(kernel_set(&p, true, true, &kill), EALREADY);
    CHECK_INT(kernel_get(&p), PROC_DIRTY_TRACKED | PROC_DIRTY_IS_DIRTY);
    CHECK_INT(kernel_terminate(&p), SIGTERM);
    CHECK_INT(kernel_set(&p, true, true, &kill), EBUSY);
    CHECK(!kill);
    CHECK_INT(kernel_set(&p, true, false, &kill), 0);
    CHECK(kill);
    kernel_new_proc(&p);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, &kill), 0);
    CHECK_INT(kernel_terminate(&p), SIGKILL);
    CHECK_INT(kernel_set(&p, true, true, &kill), EBUSY);
    CHECK(!kernel_kill_idle(&p));
    kernel_new_proc(&p);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, &kill), 0);
    CHECK(kernel_kill_idle(&p));
    kernel_new_proc(&p);
    CHECK_INT(kernel_track(&p, PROC_DIRTY_TRACK, &kill), 0);
    CHECK_INT(kernel_set(&p, false, true, &kill), 0);
    CHECK_INT(kernel_set(&p, false, false, &kill), 0);
    CHECK(kill);
    p.exiting = true;
    CHECK_INT(kernel_set(&p, true, false, &kill), EBUSY);
}

/* ---- the count ---- */

static void test_count(void)
{
    xpc_transaction_begin();
    CHECK_INT(kernel_calls, 0);
    xpc_transaction_end();
    xpc_transaction_end();
    start(PROC_DIRTY_TRACK, 0);
    CHECK_INT(kernel_flags(), PROC_DIRTY_TRACKED);
    CHECK(getenv(XPC_TRANSACTIONS_VARIABLE) == NULL);
    CHECK_INT(timers_set, 0);
    xpc_transaction_begin();
    CHECK(kernel_busy());
    xpc_transaction_begin();
    xpc_transaction_end();
    CHECK(kernel_busy());
    CHECK_INT(kernel_calls, 1);
    xpc_transaction_end();
    CHECK(!kernel_busy());
    xpc_transaction_end();
    CHECK_INT(kernel_calls, 2);
    /* One end too many does not eat the next begin. */
    xpc_transaction_begin();
    CHECK(kernel_busy());
    xpc_transaction_end();
    CHECK_INT(kernel_repeats, 0);
}

static void memory_short_busy(void)
{
    start(PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, 0);
    xpc_transaction_begin();
    working = 1;
    memory_is_short();
    working = 0;
    xpc_transaction_end();
    memory_is_short();
}

static void asked_busy(void)
{
    start(PROC_DIRTY_TRACK, 0);
    xpc_transaction_begin();
    working = 1;
    CHECK_INT(ask_to_end(), SIGTERM);
    /* More work may start while some is left. */
    xpc_transaction_begin();
    xpc_transaction_end();
    working = 0;
    xpc_transaction_end();
}

static void test_asked(void)
{
    CHECK_INT(ending_of(asked_busy), KILLED);
    CHECK_INT(ending_of(memory_short_busy), KILLED);
}

/* ---- EBUSY ---- */

static void begin_after_kill(void)
{
    start(PROC_DIRTY_TRACK, 0);
    late_kill = true;
    pauses_broken = 3;
    CHECK_INT(ask_to_end(), SIGKILL);
    xpc_transaction_begin();
    working = 1;
}

static void begin_without_kill(void)
{
    start(PROC_DIRTY_TRACK, 0);
    no_kill = true;
    pauses_broken = 3;
    CHECK_INT(ask_to_end(), SIGKILL);
    xpc_transaction_begin();
    CHECK_INT(pauses, 4);
    xpc_transaction_end();
    xpc_transaction_begin();
    CHECK_INT(pauses, 4);
    CHECK_INT(kernel_calls, 1);
    xpc_transaction_exit_clean();
    xpc_transaction_end();
}

static void ended_before_tracked(void)
{
    CHECK_INT(ask_to_end(), SIGTERM);
    start(PROC_DIRTY_TRACK, 0);
    CHECK_INT(kernel_flags() & PROC_DIRTY_TRACKED, 0);
    xpc_transaction_begin();
    CHECK_INT(pauses, 0);
    xpc_transaction_end();
}

static void test_ending_already(void)
{
    CHECK_INT(ending_of(ended_before_tracked), RETURNED);
    CHECK_INT(ending_of(begin_after_kill), KILLED);
    CHECK_INT(ending_of(begin_without_kill), LEFT);
}

/* ---- threads ---- */

#define THREADS 8
static int rounds;
static bool with_gaps; /* so that at times no thread is at work */
static bool in_kernel_wrong;

static void *work_thread(void *argument)
{
    uint32_t state = seed * 31 + (uint32_t)(uintptr_t)argument * 7919 + 1;

    for (int i = 0; i < rounds; i++) {
        uint32_t r = next_random(&state);

        if (with_gaps) {
            usleep(r >> 8 & 0xff);
        }
        else if (r % 4 == 0) {
            sched_yield();
        }
        xpc_transaction_begin();
        __atomic_add_fetch(&working, 1, __ATOMIC_ACQ_REL);
        if (!kernel_busy()) {
            __atomic_store_n(&in_kernel_wrong, true, __ATOMIC_RELAXED);
        }
        if (r % 8 < 3) {
            sched_yield();
        }
        __atomic_sub_fetch(&working, 1, __ATOMIC_ACQ_REL);
        xpc_transaction_end();
    }
    return NULL;
}

static void work_threads(pthread_t threads[THREADS])
{
    for (uintptr_t i = 0; i < THREADS; i++) {
        if (pthread_create(&threads[i], NULL, work_thread, (void *)i) != 0) {
            abort();
        }
    }
}

static void join_threads(pthread_t threads[THREADS])
{
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
}

static void test_threads(void)
{
    pthread_t threads[THREADS];

    seed = 1;
    rounds = 5000;
    start(PROC_DIRTY_TRACK, 0);
    work_threads(threads);
    join_threads(threads);
    CHECK(!in_kernel_wrong);
    CHECK(!kernel_busy());
    CHECK_INT(kernel_repeats, 0);
    CHECK_INT(kernel_calls % 2, 0);
    CHECK_INT(pauses, 0);
}

static void (*end_under_load)(void);

static void loaded(void)
{
    pthread_t threads[THREADS];
    uint32_t state = seed + 1;

    rounds = 1 << 30;
    with_gaps = true;
    start(PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT, 1);
    work_threads(threads);
    for (uint32_t i = next_random(&state) % 200; i > 0; i--) {
        sched_yield();
    }
    end_under_load();
    join_threads(threads);
}

static void load_asked(void)
{
    (void)ask_to_end();
}

static void load_memory(void)
{
    for (;;) {
        memory_is_short();
        sched_yield();
    }
}

static void load_idle(void)
{
    for (;;) {
        clock_advance(SECOND);
        sched_yield();
    }
}

static void test_ends_under_load(void)
{
    static const struct {
        void (*function)(void);
        enum ending ending;
    } ways[] = {
        {load_asked, KILLED},
        {load_memory, KILLED},
        {xpc_transaction_exit_clean, LEFT},
        {load_idle, LEFT},
    };

    for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        end_under_load = ways[i].function;
        for (seed = 1; seed <= 25; seed++) {
            CHECK_INT(ending_of(loaded), ways[i].ending);
        }
    }
}

/* ---- random orders, against a count of what should happen ---- */

static void random_order(void)
{
    uint32_t state = seed * 2654435761u + 1;
    const uint64_t idle = seed % 3 == 0 ? 0 : 5 * SECOND;
    const bool tracked = seed % 5 != 0;
    os_transaction_t objects[4] = {NULL};
    uint64_t idle_since = 0; /* from the first end of a transaction */
    bool idling = false;
    int count = 0;
    bool asked = false;
    bool leaving = false;

    /* The expected end is in numbers[0] before the step that may bring it. */
    start(tracked ? PROC_DIRTY_TRACK | PROC_DIRTY_ALLOW_IDLE_EXIT : 0, idle / SECOND);
    for (int step = 0; step < 400; step++) {
        uint32_t r = next_random(&state);
        unsigned slot = (r >> 8) % 4;
        bool ends_one = false;

        shared->numbers[0] = RETURNED;
        switch (r % 32) {
        case 0:
            shared->numbers[0] = count == 0 ? LEFT : RETURNED;
            leaving = true;
            xpc_transaction_exit_clean();
            break;
        case 1:
            shared->numbers[0] = count == 0 && tracked ? KILLED : RETURNED;
            asked = asked || tracked;
            (void)ask_to_end();
            break;
        case 2:
            shared->numbers[0] = count == 0 && tracked ? KILLED : RETURNED;
            memory_is_short();
            break;
        case 3:
        case 4:
        case 5: {
            uint64_t step_ns = (r >> 12) % 3 * SECOND;

            if (count == 0 && idling && idle != 0 && clock_now() + step_ns >= idle_since + idle) {
                shared->numbers[0] = LEFT;
                shared->numbers[1] = (int)((idle_since + idle) / SECOND);
            }
            clock_advance(step_ns);
            break;
        }
        default:
            if (r % 32 < 18) {
                if (r % 2 != 0) {
                    xpc_transaction_begin();
                    count++;
                }
                else if (objects[slot] == NULL) {
                    objects[slot] = os_transaction_create("one");
                    count++;
                }
                break;
            }
            {
                int in_objects = 0;

                for (int i = 0; i < 4; i++) {
                    in_objects += objects[i] != NULL;
                }
                ends_one = r % 2 != 0 ? count > in_objects : objects[slot] != NULL;
            }
            if (!ends_one) {
                break;
            }
            count--;
            if (count == 0) {
                idle_since = clock_now();
                idling = true;
                shared->numbers[0] = leaving ? LEFT : asked ? KILLED : RETURNED;
                shared->numbers[1] = 0;
            }
            if (r % 2 != 0) {
                xpc_transaction_end();
            }
            else {
                os_transaction_t object = objects[slot];

                objects[slot] = NULL;
                os_release(object);
            }
        }
        if (shared->numbers[0] != RETURNED) {
            return;
        }
        CHECK_INT(kernel_busy(), tracked && count != 0);
    }
}

static void test_random_orders(void)
{
    int seen[4] = {0};

    for (seed = 1; seed <= 600; seed++) {
        enum ending ending = ending_of(random_order);

        CHECK_INT(ending, shared->numbers[0]);
        if (ending != (enum ending)shared->numbers[0]) {
            printf("seed %u\n", seed);
        }
        seen[ending]++;
    }
    CHECK(seen[KILLED] > 50 && seen[LEFT] > 50);
}

/* ---- idle exit ---- */

static void service_start(void);

/* However long the program takes to get ready. */
static void idle_from_start(void)
{
    start(PROC_DIRTY_TRACK, 10);
    clock_advance(1000 * SECOND);
    CHECK_INT(timers_set, 0);
    service_start();
    EVENTUALLY(__atomic_load_n(&timers_set, __ATOMIC_ACQUIRE) == 1);
    clock_advance(10 * SECOND - 1);
    usleep(20000);
    shared->numbers[0] = 1;
    clock_advance(1);
    EVENTUALLY(false);
}

static void idle_after_work(void)
{
    start(0, 10);
    clock_advance(9 * SECOND);
    xpc_transaction_begin();
    clock_advance(100 * SECOND);
    /* A busy process has no timer. */
    CHECK_INT(timers_set, 0);
    for (int i = 0; i < 1000; i++) {
        xpc_transaction_end();
        xpc_transaction_begin();
        clock_advance(SECOND / 10);
    }
    CHECK(timers_set <= 1 + 11);
    xpc_transaction_end();
    shared->numbers[0] = (int)(clock_now() / SECOND);
    clock_advance(1000 * SECOND);
}

static void never_idle(void)
{
    start(PROC_DIRTY_TRACK, 0);
    xpc_transaction_begin();
    xpc_transaction_end();
    clock_advance(1000000 * SECOND);
    CHECK_INT(timers_set, 0);
}

static void test_idle(void)
{
    shared->numbers[0] = 0;
    CHECK_INT(ending_of(idle_from_start), LEFT);
    CHECK_INT(shared->numbers[0], 1);
    CHECK_INT(shared->end, 1 + 1010 * SECOND);
    CHECK_INT(ending_of(idle_after_work), LEFT);
    CHECK_INT(shared->end / SECOND, shared->numbers[0] + 10);
    CHECK_INT(ending_of(never_idle), RETURNED);
}

/* ---- leaving when asked ---- */

static void exit_clean_now(void)
{
    xpc_transaction_exit_clean();
}

static void exit_clean_later(void)
{
    start(PROC_DIRTY_TRACK, 0);
    xpc_transaction_begin();
    xpc_transaction_begin();
    working = 1;
    xpc_transaction_exit_clean();
    xpc_transaction_end();
    working = 0;
    shared->numbers[0] = 7;
    xpc_transaction_end();
}

static void test_exit_clean(void)
{
    CHECK_INT(ending_of(exit_clean_now), LEFT);
    shared->numbers[0] = 0;
    CHECK_INT(ending_of(exit_clean_later), LEFT);
    CHECK_INT(shared->numbers[0], 7);
}

/* ---- the variable ---- */

/* Whether the value is one: slow, and written another way than the library's. */
static bool is_valid(const char *value, uint32_t *flags, uint64_t *seconds)
{
    static const uint64_t limits[3] = {INT32_MAX, UINT32_MAX, INT64_MAX / SECOND};
    uint64_t numbers[3];

    for (int i = 0; i < 3; i++) {
        size_t digits = strspn(value, "0123456789");
        char *end;

        errno = 0;
        numbers[i] = strtoull(value, &end, 10);
        if (digits == 0 || errno != 0 || numbers[i] > limits[i] ||
            value[digits] != (i < 2 ? ':' : '\0')) {
            return false;
        }
        value += digits + 1;
    }
    *flags = (uint32_t)numbers[1];
    *seconds = numbers[2];
    return numbers[0] == (uint64_t)getpid();
}

static void try_value(const char *value)
{
    uint32_t flags = 0;
    uint64_t seconds = 0;
    bool valid = is_valid(value, &flags, &seconds);
    bool tracks = valid && (flags & PROC_DIRTY_TRACK) != 0;
    struct kernel_process p = {0};
    bool kill;

    /* The kernel has the last word on the flags. */
    tracks = tracks && kernel_track(&p, flags, &kill) == 0 && !kill;
    if (valid && (flags & PROC_DIRTY_SHUTDOWN_ON_CLEAN) != 0) {
        return;
    }
    forget_kernel();
    xpc_transaction_fork_child();
    timers_set = 0;
    setenv(XPC_TRANSACTIONS_VARIABLE, value, 1);
    xpc_transaction_start();
    CHECK_INT((kernel_flags() & PROC_DIRTY_TRACKED) != 0, tracks);
    CHECK_INT(timers_set, 0);
    xpc_transaction_begin();
    xpc_transaction_end();
    CHECK_INT(timers_set, valid && seconds != 0);
    CHECK(getenv(XPC_TRANSACTIONS_VARIABLE) == NULL);
    /* Takes the timer away again: there is no transaction, but nothing to leave for either. */
    if (timers_set != 0) {
        xpc_transaction_begin();
        clock_advance(seconds * SECOND);
        xpc_transaction_fork_child();
    }
}

static void test_variable(void)
{
    static const char *const values[] = {
        "",
        ":",
        "::",
        "1",
        "%d",
        "%d:",
        "%d:1",
        "%d:1:",
        "%d:1:0",
        "%d:0:5",
        "%d:3:5",
        "%d:2:5",
        "%d:1:0 ",
        " %d:1:0",
        "+%d:1:0",
        "-%d:1:0",
        "%d:-1:0",
        "%d:1:-1",
        "%d:1:0:0",
        "%d:0x1:0",
        "0%d:1:0",
        "1%d:1:0",
        "%d:1:0x5",
        "%d:4294967295:0",
        "%d:4294967297:0",
        "%d:18446744073709551617:0",
        "%d:1:9223372036",
        "%d:1:9223372037",
        "%d:1:18446744073709551617",
        "4294967296:1:0",
    };
    char value[96];

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        const char *mark = strstr(values[i], "%d");

        if (mark == NULL) {
            snprintf(value, sizeof(value), "%s", values[i]);
        }
        else {
            snprintf(value, sizeof(value), "%.*s%d%s", (int)(mark - values[i]), values[i],
                     (int)getpid(), mark + 2);
        }
        try_value(value);
    }
    seed = 12345;
    for (int i = 0; i < 100000; i++) {
        static const char alphabet[] = "0123456789::::- x";
        size_t length = (size_t)snprintf(value, 64, "%d:%u:%u", (int)getpid(),
                                         next_random(&seed) % 32, next_random(&seed) % 100);

        for (uint32_t edits = next_random(&seed) % 3; edits > 0; edits--) {
            size_t at = next_random(&seed) % (length + 1);

            value[at] = alphabet[next_random(&seed) % (sizeof(alphabet) - 1)];
            if (at == length) {
                value[++length] = '\0';
            }
        }
        if (next_random(&seed) % 8 == 0) {
            value[next_random(&seed) % (length + 1)] = '\0';
        }
        try_value(value);
    }

    /* A child of the job has the variable but is another process. */
    forget_kernel();
    xpc_transaction_fork_child();
    set_variable(getppid(), PROC_DIRTY_TRACK, 5);
    xpc_transaction_start();
    CHECK_INT(kernel_flags(), 0);
    set_user_id = true;
    start(PROC_DIRTY_TRACK, 5);
    CHECK_INT(kernel_flags(), 0);
    set_user_id = false;
}

/* ---- fork ---- */

static pthread_barrier_t inside;

static void stay_inside(void)
{
    pthread_barrier_wait(&inside);
    pthread_barrier_wait(&inside);
}

static void *begin_thread(void *argument)
{
    (void)argument;
    xpc_transaction_begin();
    return NULL;
}

static void test_fork(void)
{
    pthread_t thread;
    int status = 0;
    pid_t child;

    start(PROC_DIRTY_TRACK, 5);
    pthread_barrier_init(&inside, NULL, 2);
    in_kernel = stay_inside;
    pthread_create(&thread, NULL, begin_thread, NULL);
    pthread_barrier_wait(&inside);
    /* The lock is held by a thread that the child will not have. */
    fflush(stdout);
    child = fork();
    if (child == 0) {
        alarm(30);
        forget_kernel();
        xpc_atfork_child();
        xpc_transaction_fork_child();
        kernel_calls = 0;
        timers_set = 0;
        xpc_transaction_begin();
        xpc_transaction_end();
        CHECK_INT(kernel_calls, 0);
        CHECK_INT(timers_set, 0);
        /* At zero: this leaves now. */
        xpc_transaction_exit_clean();
        _exit(1);
    }
    pthread_barrier_wait(&inside);
    pthread_join(thread, NULL);
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(kernel_busy());
    xpc_transaction_end();
    CHECK(!kernel_busy());
}

/* ---- objects ---- */

static void test_objects(void)
{
    char text[] = "org.example.work";
    os_transaction_t object;
    long memory;
    char *copy;

    start(PROC_DIRTY_TRACK, 0);
    memory = live_memory();
    object = os_transaction_create(text);
    CHECK(kernel_busy());
    text[0] = 'x';
    copy = os_transaction_copy_description(object);
    CHECK(copy != NULL && strcmp(copy, "org.example.work") == 0);
    played_free(copy);
    CHECK(os_transaction_copy_description(NULL) == NULL);
    (void)os_retain(object);
    os_release(object);
    CHECK(kernel_busy());
    os_release(object);
    CHECK(!kernel_busy());

    /* Without a description, or without memory for it, it still counts. */
    object = os_transaction_create(NULL);
    CHECK(object != NULL && kernel_busy());
    os_release(object);
    CHECK(!kernel_busy());
    fail_at(1);
    object = os_transaction_create("lost");
    CHECK(has_failed());
    CHECK(object != NULL && kernel_busy());
    fail_at(1);
    CHECK(os_transaction_copy_description(object) == NULL);
    fail_at(0);
    os_release(object);
    CHECK(!kernel_busy());
    CHECK_INT(live_memory(), memory);
    CHECK_INT(live_objects(), 0);
}

/* ---- messages ---- */

enum way {
    HANDLE,       /* and answer, when an answer is expected */
    KEEP,         /* a reference, in kept */
    CREATE_REPLY, /* in kept_reply, and send nothing */
    ANSWER_LATER, /* like it, and let go of the request */
};

static enum way way;
static xpc_object_t kept;
static xpc_object_t kept_reply;
static int seen;
static int service_task;
static int client_task;
static xpc_connection_t listener;
static xpc_connection_t client;
static int answers;

static int load(const int *value)
{
    return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

static void message_done(void)
{
    __atomic_add_fetch(&shared->handled, 1, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&finished, 1, __ATOMIC_ACQ_REL);
}

static void handle(xpc_object_t message)
{
    enum way what = __atomic_load_n(&way, __ATOMIC_ACQUIRE);

    if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
        return;
    }
    if (!kernel_busy()) {
        __atomic_store_n(&in_kernel_wrong, true, __ATOMIC_RELAXED);
    }
    if (what == KEEP) {
        kept = xpc_retain(message);
        message_done();
    }
    else {
        xpc_object_t reply = xpc_dictionary_create_reply(message);

        /* With the answer the process may end. */
        message_done();
        if (reply != NULL && what == HANDLE) {
            xpc_connection_send_message(xpc_dictionary_get_remote_connection(message), reply);
        }
        if (reply != NULL && what != HANDLE) {
            kept_reply = reply;
        }
        else if (reply != NULL) {
            xpc_release(reply);
        }
    }
    __atomic_add_fetch(&seen, 1, __ATOMIC_ACQ_REL);
}

static void service_start(void)
{
    launchd_start();
    launchd_add(NAME, false);
    service_task = task_create(100, 0, 0);
    client_task = task_create(501, 1501, 20);
    task_enter(service_task);
    listener = xpc_connection_create_mach_service(NAME, NULL, XPC_CONNECTION_MACH_SERVICE_LISTENER);
    xpc_connection_set_event_handler(listener, ^(xpc_object_t event) {
      if (xpc_get_type(event) == XPC_TYPE_CONNECTION) {
          xpc_connection_set_event_handler(event, ^(xpc_object_t message) {
            handle(message);
          });
          xpc_connection_activate(event);
      }
    });
    xpc_connection_activate(listener);
}

static void client_start(void)
{
    task_enter(client_task);
    client = xpc_connection_create_mach_service(NAME, NULL, 0);
    xpc_connection_set_event_handler(client, ^(xpc_object_t event) {
      (void)event;
    });
    xpc_connection_activate(client);
}

static void send(bool expects_answer)
{
    xpc_object_t message;

    task_enter(client_task);
    message = xpc_dictionary_create(NULL, NULL, 0);
    if (message == NULL) {
        return;
    }
    if (expects_answer) {
        xpc_connection_send_message_with_reply(client, message, NULL, ^(xpc_object_t reply) {
          (void)reply;
          __atomic_add_fetch(&answers, 1, __ATOMIC_ACQ_REL);
        });
    }
    else {
        xpc_connection_send_message(client, message);
    }
    xpc_release(message);
}

static void test_messages(void)
{
    start(PROC_DIRTY_TRACK, 0);
    service_start();
    client_start();
    CHECK(!kernel_busy());

    __atomic_store_n(&way, HANDLE, __ATOMIC_RELEASE);
    send(false);
    EVENTUALLY(load(&seen) == 1);
    EVENTUALLY(!kernel_busy());
    send(true);
    EVENTUALLY(load(&answers) == 1);
    EVENTUALLY(!kernel_busy());

    /* No answer expected: until the last reference is gone. */
    __atomic_store_n(&way, KEEP, __ATOMIC_RELEASE);
    send(false);
    EVENTUALLY(load(&seen) == 3);
    usleep(20000);
    CHECK(kernel_busy());
    task_enter(service_task);
    xpc_release(kept);
    CHECK(!kernel_busy());

    /* An answer expected, but the request goes without one. */
    send(true);
    EVENTUALLY(load(&seen) == 4);
    usleep(20000);
    CHECK(kernel_busy());
    task_enter(service_task);
    /* A reply that is dropped leaves the request unanswered. */
    kept_reply = xpc_dictionary_create_reply(kept);
    xpc_release(kept_reply);
    CHECK(kernel_busy());
    /* The reply counts when the request is gone. */
    kept_reply = xpc_dictionary_create_reply(kept);
    CHECK(kept_reply != NULL);
    {
        xpc_connection_t peer = xpc_retain(xpc_dictionary_get_remote_connection(kept));

        xpc_release(kept);
        CHECK(kernel_busy());
        xpc_connection_send_message(peer, kept_reply);
        CHECK(!kernel_busy());
        /* Its last reference does not end another one. */
        xpc_transaction_begin();
        xpc_release(kept_reply);
        CHECK(kernel_busy());
        xpc_transaction_end();
        xpc_release(peer);
    }
    EVENTUALLY(load(&answers) == 2);

    /* A reply that is never sent. */
    __atomic_store_n(&way, ANSWER_LATER, __ATOMIC_RELEASE);
    send(true);
    EVENTUALLY(load(&seen) == 5);
    usleep(20000);
    CHECK(kernel_busy());
    task_enter(service_task);
    xpc_release(kept_reply);
    CHECK(!kernel_busy());

    __atomic_store_n(&way, KEEP, __ATOMIC_RELEASE);
    send(true);
    EVENTUALLY(load(&seen) == 6);
    usleep(20000);
    CHECK(kernel_busy());
    task_enter(service_task);
    xpc_release(kept);
    CHECK(!kernel_busy());
    CHECK(!in_kernel_wrong);
    CHECK_INT(load(&taken), 6);
}

/* The message of the parent is no transaction of the child's. */
static void test_fork_message(void)
{
    int status = 0;
    pid_t child;

    start(PROC_DIRTY_TRACK, 0);
    service_start();
    client_start();
    __atomic_store_n(&way, KEEP, __ATOMIC_RELEASE);
    send(true);
    EVENTUALLY(load(&seen) == 1);
    usleep(20000);
    model_quiesce(true);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        alarm(30);
        forget_kernel();
        xpc_atfork_child();
        xpc_transaction_fork_child();
        model_quiesce(false);
        start(PROC_DIRTY_TRACK, 0);
        xpc_transaction_begin();
        /* Neither the message nor a reply to it counts here, or ends what does. */
        xpc_release(xpc_dictionary_create_reply(kept));
        CHECK(kernel_busy());
        xpc_release(kept);
        CHECK(kernel_busy());
        xpc_transaction_end();
        _exit(kernel_busy() ? 1 : 0);
    }
    model_quiesce(false);
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(kernel_busy());
    task_enter(service_task);
    xpc_release(kept);
    CHECK(!kernel_busy());
}

/* ---- a message in the moment of leaving ---- */

static void *send_thread(void *argument)
{
    uint32_t state = seed;

    (void)argument;
    client_start();
    for (;;) {
        send(next_random(&state) % 2 == 0);
        if (next_random(&state) % 4 == 0) {
            usleep(next_random(&state) % 200);
        }
    }
    return NULL;
}

static void message_race(void)
{
    uint32_t state = seed;
    pthread_t sender;

    /* process_end() finds a message that was taken from the port and not handled. */
    start(PROC_DIRTY_TRACK, 1);
    service_start();
    pthread_create(&sender, NULL, send_thread, NULL);
    if (seed % 4 != 0) {
        for (int i = 0; i < 20000 && load(&seen) == 0; i++) {
            usleep(100);
        }
    }
    usleep(next_random(&state) % 1000);
    end_under_load();
    pthread_join(sender, NULL);
}

static void test_message_race(void)
{
    static const struct {
        void (*function)(void);
        enum ending ending;
    } ways[] = {
        {load_asked, KILLED},
        {xpc_transaction_exit_clean, LEFT},
        {load_idle, LEFT},
    };
    int handled = 0;

    for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        end_under_load = ways[i].function;
        for (seed = 1; seed <= 25; seed++) {
            CHECK_INT(ending_of(message_race), ways[i].ending);
            handled += shared->handled;
        }
    }
    CHECK(handled > 50);
}

/* SIGKILL is on its way when the message comes: it stays in the port. */
static void message_too_late(void)
{
    start(PROC_DIRTY_TRACK, 0);
    service_start();
    late_kill = true;
    (void)ask_to_end();
    client_start();
    send(true);
    sleep(30);
}

static void test_message_too_late(void)
{
    CHECK_INT(ending_of(message_too_late), KILLED);
    CHECK_INT(shared->handled, 0);
}

/* ---- memory ---- */

static void test_no_memory(void)
{
    long nth;

    start(PROC_DIRTY_TRACK, 0);
    service_start();
    __atomic_store_n(&way, HANDLE, __ATOMIC_RELEASE);
    for (nth = 1; nth < 1000; nth++) {
        bool expects_answer = nth % 2 == 0;
        int before = expects_answer ? load(&answers) : load(&seen);
        bool failed;

        client_start();
        fail_at(nth);
        send(expects_answer);
        EVENTUALLY(has_failed() || (expects_answer ? load(&answers) : load(&seen)) != before);
        /* A peer that the service never heard of keeps its message until the client goes. */
        for (int i = 0; i < 20 && kernel_busy(); i++) {
            usleep(1000);
        }
        task_enter(client_task);
        xpc_connection_cancel(client);
        xpc_release(client);
        EVENTUALLY(!kernel_busy());
        failed = has_failed();
        fail_at(0);
        if (!failed && expects_answer) {
            break;
        }
    }
    CHECK(nth > 10 && nth < 1000);
    /* And it still serves. */
    client_start();
    nth = load(&seen);
    send(false);
    EVENTUALLY(load(&seen) == nth + 1);
    EVENTUALLY(!kernel_busy());
    CHECK(!in_kernel_wrong);
}

static void test_cycles(void)
{
    long memory;
    int calls;

    start(PROC_DIRTY_TRACK, 3600);
    memory = live_memory();
    for (int i = 0; i < 10000; i++) {
        os_transaction_t object = os_transaction_create("cycle");

        xpc_transaction_begin();
        xpc_transaction_end();
        os_release(object);
    }
    CHECK_INT(live_memory(), memory);
    CHECK_INT(live_objects(), 0);
    CHECK_INT(kernel_calls, 20000);
    CHECK_INT(timers_set, 1);

    __atomic_store_n(&way, HANDLE, __ATOMIC_RELEASE);
    service_start();
    client_start();
    for (int i = 1; i <= 10; i++) {
        send(true);
    }
    EVENTUALLY(load(&answers) == 10);
    EVENTUALLY(!kernel_busy());
    usleep(20000);
    memory = live_memory();
    calls = kernel_calls;
    for (int i = 11; i <= 10010; i++) {
        send(i % 2 == 0);
        if (i % 16 == 0) {
            while (load(&seen) < i) {
                sched_yield();
            }
        }
    }
    EVENTUALLY(load(&seen) == 10010);
    EVENTUALLY(load(&answers) == 5010);
    EVENTUALLY(!kernel_busy());
    EVENTUALLY(live_memory() == memory);
    CHECK(kernel_calls > calls);
    CHECK_INT(kernel_repeats, 0);
    CHECK(!in_kernel_wrong);
}

static const struct {
    const char *name;
    void (*run)(void);
} cases[] = {
    {"kernel", test_kernel},
    {"count", test_count},
    {"asked", test_asked},
    {"ending already", test_ending_already},
    {"threads", test_threads},
    {"ends under load", test_ends_under_load},
    {"random orders", test_random_orders},
    {"idle", test_idle},
    {"exit clean", test_exit_clean},
    {"variable", test_variable},
    {"fork", test_fork},
    {"objects", test_objects},
    {"messages", test_messages},
    {"fork with a message", test_fork_message},
    {"message race", test_message_race},
    {"message too late", test_message_too_late},
    {"no memory", test_no_memory},
    {"cycles", test_cycles},
};

int main(int argc, char **argv)
{
    int bad = 0;

    shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) {
        return 1;
    }
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int status = 0;
        pid_t child;

        if (argc > 1 && strcmp(argv[1], cases[i].name) != 0) {
            continue;
        }
        fflush(stdout);
        child = fork();
        if (child == 0) {
            alarm(120);
            cases[i].run();
            fflush(stdout);
            /* Its queues still have threads; run.sh counts leaks in the cases themselves. */
            _exit(42);
        }
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 42) {
            printf("%s: ended with wait status %#x\n", cases[i].name, (unsigned)status);
            bad++;
        }
    }
    printf("libxpc_transaction: %d checks, %d failed\n", shared->checks, shared->failures + bad);
    return shared->failures + bad == 0 ? 0 : 1;
}
