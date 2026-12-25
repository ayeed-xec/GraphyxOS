// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef PROBE_KEYMGR_CHECKS_H
#define PROBE_KEYMGR_CHECKS_H

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    SCAN = 401,
    FRESH = 4660,
    OTHER = 4661,
    LIMIT_MS = 8000,
    EXIT_KEYS = 10,
    RACERS = 8,
    LAPS = 2000,
    RACE_KEYS = 4,
    RACE = 4700,
    TEXT = 2048,
    LINE = 16384,
};

enum {
    N_GET,
    N_GET2,
    N_SET,
    N_UNLOCK,
    N_TGET,
    N_TSET,
    N_DWARF2,
    N_INITIALIZER,
    N_GLOBAL,
    N_SETMODE,
    N_GETMODE,
    N_COUNT,
    N_INIT_KEYMGR,
    N_NAMES = 25,
};

#define BIT(n) (1 << (n))

enum {
    NEED_PW = BIT(N_GET) | BIT(N_SET) | BIT(N_UNLOCK),
    NEED_PW2 = NEED_PW | BIT(N_GET2),
    NEED_TD = BIT(N_TGET) | BIT(N_TSET),
    NEED_MODE = NEED_PW | BIT(N_SETMODE) | BIT(N_GETMODE),
};

enum {
    LIST_PW = 1,
    LIST_TD = 2,
};

static const char *const names[N_NAMES] = {
    "_keymgr_get_and_lock_processwide_ptr",
    "_keymgr_get_and_lock_processwide_ptr_2",
    "_keymgr_set_and_unlock_processwide_ptr",
    "_keymgr_unlock_processwide_ptr",
    "_keymgr_get_per_thread_data",
    "_keymgr_set_per_thread_data",
    "__keymgr_dwarf2_register_sections",
    "__keymgr_initializer",
    "__keymgr_global",
    "_keymgr_set_lockmode_processwide_ptr",
    "_keymgr_get_lockmode_processwide_ptr",
    "_keymgr_get_lock_count_processwide_ptr",
    "_init_keymgr",
    "_keymgr_get_and_lock_key",
    "_keymgr_set_and_unlock_key",
    "_keymgr_unlock_key",
    "_keymgr_lock",
    "_keymgr_unlock",
    "_keymgr_get_key_element",
    "_keymgr_set_key_element",
    "_keymgr_create_key_element",
    "_keymgr_get_or_create_key_element",
    "_keymgr_init_per_thread_data",
    "dwarf2_unwind_dyld_add_image_hook",
    "dwarf2_unwind_dyld_remove_image_hook",
};

static const struct {
    const char *label;
    int key;
} special[] = {
    {"4660", FRESH},      {"0", 0}, {"302", 302}, {"minus-1", -1}, {"int-min", INT_MIN},
    {"int-max", INT_MAX},
};

static const struct {
    const char *label;
    int name;
} starts[] = {
    {"dwarf2", N_DWARF2},
    {"initializer", N_INITIALIZER},
    {"init-keymgr", N_INIT_KEYMGR},
};

struct shared {
    int last;
    int td_other_ret;
    int td_other_key;
    unsigned char pw_preset[SCAN];
    unsigned char pw_stored[SCAN];
    unsigned char td_preset[SCAN];
    unsigned char td_zero[SCAN];
    unsigned char td_stored[SCAN];
};

struct helper {
    int key;
    void *seen;
    atomic_int state;
    atomic_int release;
};

static void *(*km_get)(int);
static long (*km_get2)(int, void **);
static long (*km_set)(int, void *);
static long (*km_unlock)(int);
static void *(*km_tget)(int);
static long (*km_tset)(int, void *);
static long (*km_setmode)(int, int);
static long (*km_getmode)(int);
static long (*km_count)(int);
static long (*km_start[3])(void);

static int have;
static int out_fd;
static int thread_key;
static struct shared *sh;
static struct helper helpers[2];
static char marks[2];
static char cells[SCAN];
static void *const mark_a = &marks[0];
static void *const mark_b = &marks[1];

static void bind_names(void *const found[N_NAMES])
{
    for (int i = 0; i <= N_INIT_KEYMGR; i++)
        if (found[i] != NULL)
            have |= BIT(i);
    km_get = (void *(*)(int))found[N_GET];
    km_get2 = (long (*)(int, void **))found[N_GET2];
    km_set = (long (*)(int, void *))found[N_SET];
    km_unlock = (long (*)(int))found[N_UNLOCK];
    km_tget = (void *(*)(int))found[N_TGET];
    km_tset = (long (*)(int, void *))found[N_TSET];
    km_setmode = (long (*)(int, int))found[N_SETMODE];
    km_getmode = (long (*)(int))found[N_GETMODE];
    km_count = (long (*)(int))found[N_COUNT];
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++)
        km_start[i] = (long (*)(void))found[starts[i].name];
}

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof(buf))
        n = (int)sizeof(buf) - 1;
    if (n > 0 && write(out_fd, buf, (size_t)n) < 0)
        _exit(3);
}

static void say_ret(const char *name, long value)
{
    int low = (int)value;
    if ((value == (long)low || value == (long)(unsigned)low) && low > -4096 && low < 4096)
        say("%s=%d ", name, low);
    else
        say("%s=wide ", name);
}

static const char *which(void *value)
{
    if (value == NULL)
        return "null";
    if (value == mark_a)
        return "pw";
    return value == mark_b ? "td" : "other";
}

static void *helper_main(void *arg)
{
    struct helper *h = arg;
    h->seen = km_get(h->key);
    atomic_store(&h->state, 1);
    while (!atomic_load(&h->release))
        usleep(1000);
    km_unlock(h->key);
    atomic_store(&h->state, 2);
    return NULL;
}

static void spawn(struct helper *h, int key)
{
    pthread_t thread;
    h->key = key;
    h->seen = NULL;
    atomic_store(&h->state, 0);
    atomic_store(&h->release, 0);
    must(pthread_create(&thread, NULL, helper_main, h) == 0, "pthread_create");
    must(pthread_detach(thread) == 0, "pthread_detach");
}

static long now_ms(void)
{
    struct timespec now;
    must(clock_gettime(CLOCK_MONOTONIC, &now) == 0, "clock_gettime");
    return (long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int reached(struct helper *h, int state, int ms)
{
    long deadline = now_ms() + ms;
    while (atomic_load(&h->state) < state && now_ms() < deadline)
        usleep(1000);
    return atomic_load(&h->state) >= state;
}

static void run_thread(void *(*fn)(void *))
{
    pthread_t thread;
    must(pthread_create(&thread, NULL, fn, NULL) == 0, "pthread_create");
    must(pthread_join(thread, NULL) == 0, "pthread_join");
}

static const char *child_fate(int status)
{
    if (WIFEXITED(status))
        return "returned";
    return WTERMSIG(status) == SIGALRM ? "blocked" : "crashed";
}

static void pw_key(int key)
{
    say("fresh-null=%d ", km_get(key) == NULL);
    spawn(&helpers[0], key);
    say("locks=%d ", !reached(&helpers[0], 1, 300));
    say_ret("set-ret", km_set(key, mark_a));
    int released = reached(&helpers[0], 1, 1000);
    say("set-releases=%d other-saw-value=%d ", released, released && helpers[0].seen == mark_a);
    atomic_store(&helpers[0].release, 1);
    say("other-unlocked=%d ", reached(&helpers[0], 2, 1000));
    say("reread-same=%d ", km_get(key) == mark_a);
    say_ret("unlock-ret", km_unlock(key));
    say("kept-after-unlock=%d ", km_get(key) == mark_a);
    km_set(key, NULL);
    say("clears=%d ", km_get(key) == NULL);
    km_unlock(key);
}

static void pw_scan(int unused)
{
    (void)unused;
    for (int k = 0; k < SCAN; k++) {
        sh->last = k;
        sh->pw_preset[k] = (unsigned char)(km_get(k) != NULL);
        km_set(k, &cells[k]);
    }
    for (int k = 0; k < SCAN; k++) {
        sh->last = k;
        sh->pw_stored[k] = (unsigned char)(km_get(k) == &cells[k]);
        km_unlock(k);
    }
    say("pw-scanned=%d ", SCAN);
}

static void pw_excludes(int key)
{
    km_get(key);
    spawn(&helpers[0], key);
    say("other-blocked=%d ", !reached(&helpers[0], 1, 300));
    km_get(OTHER);
    say("other-key-free=1 ");
    km_unlock(OTHER);
    say_ret("unlock-ret", km_unlock(key));
    say("other-got-after-unlock=%d ", reached(&helpers[0], 1, 1000));
}

static atomic_int race_start;
static atomic_int race_wrong;
static long race_counts[RACE_KEYS];
static char race_tokens[RACERS];

static void *racer(void *arg)
{
    while (!atomic_load(&race_start))
        usleep(100);
    for (int lap = 0; lap < LAPS; lap++) {
        int key = RACE + lap % RACE_KEYS;
        long *count = km_get(key);
        if (count == NULL)
            count = &race_counts[lap % RACE_KEYS];
        ++*count;
        km_set(key, count);
        if ((have & NEED_TD) != NEED_TD)
            continue;
        km_tset(key + RACE_KEYS, arg);
        if (km_tget(key + RACE_KEYS) != arg)
            atomic_store(&race_wrong, 1);
        km_tset(key + RACE_KEYS, NULL);
    }
    return NULL;
}

static void pw_contended(int unused)
{
    pthread_t threads[RACERS];
    long total = 0;

    (void)unused;
    for (int i = 0; i < RACERS; i++)
        must(pthread_create(&threads[i], NULL, racer, &race_tokens[i]) == 0, "pthread_create");
    atomic_store(&race_start, 1);
    for (int i = 0; i < RACERS; i++)
        must(pthread_join(threads[i], NULL) == 0, "pthread_join");
    for (int k = 0; k < RACE_KEYS; k++)
        total += race_counts[k];
    say("threads=%d laps=%d total-exact=%d ", RACERS, LAPS, total == (long)RACERS * LAPS);
    if ((have & NEED_TD) == NEED_TD)
        say("td-own=%d ", !atomic_load(&race_wrong));
}

static void lock_again(int use2, const char *name)
{
    void *slot = mark_b;
    if (use2) {
        say_ret(name, km_get2(FRESH, &slot));
        say("%s-out-same=%d ", name, slot == mark_a);
    }
    else
        say("%s-same=%d ", name, km_get(FRESH) == mark_a);
}

static void relock(int mode)
{
    km_get(FRESH);
    km_set(FRESH, mark_a);
    lock_again(mode == 1, "first");
    lock_again(mode == 1, "second");
    spawn(&helpers[0], FRESH);
    say("other-blocked=%d ", !reached(&helpers[0], 1, 300));
    if (mode == 2)
        say_ret("set-ret", km_set(FRESH, mark_b));
    else
        say_ret("unlock1-ret", km_unlock(FRESH));
    say("other-got-after-one-release=%d ", reached(&helpers[0], 1, 300));
    say_ret("unlock2-ret", km_unlock(FRESH));
    int got = reached(&helpers[0], 1, 1000);
    void *seen = helpers[0].seen;
    say("other-got-after-two-releases=%d other-saw=%s ", got,
        !got             ? "nothing"
        : seen == mark_a ? "first"
        : seen == mark_b ? "second"
                         : "other");
}

static void pw_unlock_unheld(int key)
{
    say_ret("never-used-ret", km_unlock(key));
    km_get(OTHER);
    km_unlock(OTHER);
    say_ret("released-ret", km_unlock(OTHER));
    km_get(key);
    km_get(OTHER);
    say("get-after=returned ");
    spawn(&helpers[0], key);
    spawn(&helpers[1], OTHER);
    say("never-used-excludes=%d ", !reached(&helpers[0], 1, 300));
    say("released-excludes=%d ", !reached(&helpers[1], 1, 300));
}

static void pw_unlock_others(int key)
{
    spawn(&helpers[0], key);
    say("holder-got=%d ", reached(&helpers[0], 1, 1000));
    say_ret("ret", km_unlock(key));
    spawn(&helpers[1], key);
    say("lock-broken=%d ", reached(&helpers[1], 1, 300));
}

static void pw_set_unlocked(int key)
{
    say_ret("never-used-ret", km_set(key, mark_a));
    km_get(OTHER);
    km_unlock(OTHER);
    say_ret("released-ret", km_set(OTHER, mark_a));
    say("never-used-stored=%d ", km_get(key) == mark_a);
    say("released-stored=%d ", km_get(OTHER) == mark_a);
    spawn(&helpers[0], key);
    spawn(&helpers[1], OTHER);
    say("never-used-excludes=%d ", !reached(&helpers[0], 1, 300));
    say("released-excludes=%d ", !reached(&helpers[1], 1, 300));
}

static void pw_set_others(int key)
{
    spawn(&helpers[0], key);
    say("holder-got=%d ", reached(&helpers[0], 1, 1000));
    say_ret("ret", km_set(key, mark_a));
    spawn(&helpers[1], key);
    int broken = reached(&helpers[1], 1, 300);
    say("lock-broken=%d ", broken);
    if (!broken) {
        atomic_store(&helpers[0].release, 1);
        say("other-got-after-release=%d ", reached(&helpers[1], 1, 1000));
    }
    say("stored=%d ", reached(&helpers[1], 1, 0) && helpers[1].seen == mark_a);
}

static void pw2_value(int key)
{
    void *slot = mark_b;
    km_get(key);
    km_set(key, mark_a);
    long ret = km_get2(key, &slot);
    say_ret("ret", ret);
    say("out-written=%d out-is-value=%d ret-is-value=%d ", slot != mark_b, slot == mark_a,
        (void *)(intptr_t)ret == mark_a);
    say_ret("unlock-ret", km_unlock(key));
}

static void pw2_key(int key)
{
    void *slot = mark_b;
    say_ret("ret", km_get2(key, &slot));
    say("out-written=%d out-null=%d ", slot != mark_b, slot == NULL);
    spawn(&helpers[0], key);
    say("locks=%d ", !reached(&helpers[0], 1, 300));
    say_ret("unlock-ret", km_unlock(key));
    say("unlock-releases=%d ", reached(&helpers[0], 1, 1000));
}

static void pw2_null_out(int key)
{
    say_ret("ret", km_get2(key, NULL));
    spawn(&helpers[0], key);
    say("locks=%d ", !reached(&helpers[0], 1, 300));
}

static void pw_count(int key)
{
    say_ret("never-used", km_count(key));
    km_get(key);
    say_ret("held", km_count(key));
    km_unlock(key);
    say_ret("released", km_count(key));
    km_get(key);
    km_get(key);
    say_ret("held-twice", km_count(key));
}

static void pw_mode(int mode)
{
    say_ret("default", km_getmode(FRESH));
    say_ret("set-ret", km_setmode(FRESH, mode));
    say_ret("after", km_getmode(FRESH));
    relock(0);
}

static void td_key(int key)
{
    say("default-null=%d ", km_tget(key) == NULL);
    say_ret("set-ret", km_tset(key, mark_a));
    int stored = km_tget(key) == mark_a;
    say("reread-same=%d ", stored);
    sh->td_stored[0] = (unsigned char)stored;
    km_tset(key, NULL);
    say("clears=%d ", km_tget(key) == NULL);
}

static void td_scan(int unused)
{
    (void)unused;
    for (int k = 0; k < SCAN; k++) {
        sh->last = k;
        sh->td_preset[k] = (unsigned char)(km_tget(k) != NULL);
        int ret = (int)km_tset(k, &cells[k]);
        sh->td_zero[k] = (unsigned char)(ret == 0);
        if (ret != 0 && sh->td_other_key < 0) {
            sh->td_other_key = k;
            sh->td_other_ret = ret;
        }
    }
    for (int k = 0; k < SCAN; k++) {
        sh->last = k;
        sh->td_stored[k] = (unsigned char)(km_tget(k) == &cells[k]);
    }
    say("td-scanned=%d ", SCAN);
}

static void *td_other(void *arg)
{
    (void)arg;
    say("other-default-null=%d ", km_tget(thread_key) == NULL);
    km_tset(thread_key, mark_b);
    say("other-reread-same=%d ", km_tget(thread_key) == mark_b);
    km_tset(thread_key, NULL);
    return NULL;
}

static void td_separate(int key)
{
    thread_key = key;
    km_tset(key, mark_a);
    run_thread(td_other);
    say("main-kept=%d ", km_tget(key) == mark_a);
}

static void *td_leaver(void *arg)
{
    (void)arg;
    say_ret("set-ret", km_tset(thread_key, mark_a));
    return NULL;
}

static void *td_next(void *arg)
{
    (void)arg;
    say("next-thread-default-null=%d ", km_tget(thread_key) == NULL);
    return NULL;
}

static void td_exit(int key)
{
    thread_key = key;
    run_thread(td_leaver);
    say("joined=1 ");
    run_thread(td_next);
}

static void cross_pw_first(int key)
{
    km_get(key);
    km_set(key, mark_a);
    say("td-sees=%s ", which(km_tget(key)));
    say_ret("td-set-ret", km_tset(key, mark_b));
    say("td-reread=%s ", which(km_tget(key)));
    say("pw-reread=%s ", which(km_get(key)));
    say_ret("unlock-ret", km_unlock(key));
}

static void cross_td_first(int key)
{
    say_ret("td-set-ret", km_tset(key, mark_b));
    say("pw-sees=%s ", which(km_get(key)));
    spawn(&helpers[0], key);
    say("locks=%d ", !reached(&helpers[0], 1, 300));
    say_ret("set-ret", km_set(key, mark_a));
    say("td-reread=%s ", which(km_tget(key)));
    say("other-saw=%s ", reached(&helpers[0], 1, 1000) ? which(helpers[0].seen) : "nothing");
}

static void td_while_held(int key)
{
    spawn(&helpers[0], key);
    say("holder-got=%d ", reached(&helpers[0], 1, 1000));
    say("td-get=%s ", which(km_tget(key)));
    say_ret("td-set-ret", km_tset(key, mark_b));
    say("td-reread=%s ", which(km_tget(key)));
}

static void start_first(int which_start)
{
    say_ret("first-ret", km_start[which_start]());
    say_ret("second-ret", km_start[which_start]());
    say("extra-image=%d ", dlopen(EXTRA_IMAGE, RTLD_LAZY) != NULL);
    if ((have & NEED_PW) == NEED_PW)
        pw_scan(0);
    if ((have & NEED_TD) == NEED_TD)
        td_scan(0);
}

static void start_late(int which_start)
{
    if ((have & NEED_TD) == NEED_TD)
        km_tset(thread_key, mark_b);
    if ((have & NEED_PW) == NEED_PW) {
        km_get(FRESH);
        km_set(FRESH, mark_a);
        km_get(FRESH);
    }
    say_ret("ret", km_start[which_start]());
    if ((have & NEED_TD) == NEED_TD)
        say("td-kept=%d ", km_tget(thread_key) == mark_b);
    if ((have & NEED_PW) != NEED_PW)
        return;
    spawn(&helpers[0], FRESH);
    say("still-locked=%d ", !reached(&helpers[0], 1, 300));
    say_ret("unlock-ret", km_unlock(FRESH));
    say("other-saw-value=%d ", reached(&helpers[0], 1, 1000) && helpers[0].seen == mark_a);
}

static void fork_other(int key)
{
    int status;
    km_get(OTHER);
    km_set(OTHER, mark_b);
    spawn(&helpers[0], key);
    say("holder-got=%d ", reached(&helpers[0], 1, 1000));
    pid_t pid = fork();
    must(pid >= 0, "fork");
    if (pid == 0) {
        alarm(1);
        say("child-other-key-kept=%d ", km_get(OTHER) == mark_b);
        km_unlock(OTHER);
        km_get(key);
        _exit(0);
    }
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    say("child-get=%s ", child_fate(status));
}

static void fork_self(int key)
{
    int status;
    km_get(key);
    if ((have & NEED_TD) == NEED_TD)
        km_tset(thread_key, mark_b);
    pid_t pid = fork();
    must(pid >= 0, "fork");
    if (pid == 0) {
        alarm(1);
        if ((have & NEED_TD) == NEED_TD)
            say("child-td-kept=%d ", km_tget(thread_key) == mark_b);
        say_ret("child-unlock-ret", km_unlock(key));
        km_get(key);
        say("child-get-after-unlock=returned ");
        _exit(0);
    }
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    say("child=%s ", child_fate(status));
    spawn(&helpers[0], key);
    say("parent-still-holds=%d ", !reached(&helpers[0], 1, 300));
}

static const char *signal_name(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGABRT:
        return "SIGABRT";
    case SIGTRAP:
        return "SIGTRAP";
    case SIGILL:
        return "SIGILL";
    case SIGALRM:
        return "SIGALRM";
    case SIGKILL:
        return "SIGKILL";
    default:
        return "other";
    }
}

__attribute__((format(printf, 2, 3))) static void append(char *line, const char *fmt, ...)
{
    size_t used = strlen(line);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + used, LINE - used, fmt, ap);
    va_end(ap);
}

static void append_ranges(char *line, const char *name, const unsigned char *flags)
{
    int count = 0;
    append(line, "%s=", name);
    for (int k = 0; k < SCAN; k++) {
        if (!flags[k])
            continue;
        int end = k;
        while (end + 1 < SCAN && flags[end + 1])
            end++;
        if (end > k)
            append(line, "%s%d-%d", count ? "," : "", k, end);
        else
            append(line, "%s%d", count ? "," : "", k);
        count++;
        k = end;
    }
    append(line, "%s ", count ? "" : "none");
}

static void run(const char *check, void (*fn)(int), int arg, int needs, int lists)
{
    static char line[LINE];
    int fds[2];
    size_t start;
    size_t used = 0;
    int status = 0;
    int killed = 0;
    long deadline;

    snprintf(line, LINE, "%s ", check);
    if ((have & needs) != needs) {
        append(line, "skipped=missing-symbol");
        checks_emit(line);
        return;
    }
    start = strlen(line);
    memset(sh, 0, sizeof(*sh));
    sh->last = -1;
    sh->td_other_key = -1;
    must(pipe(fds) == 0, "pipe");
    fflush(stdout);
    pid_t pid = fork();
    must(pid >= 0, "fork");
    if (pid == 0) {
        close(fds[0]);
        out_fd = fds[1];
        alarm(30);
        fn(arg);
        _exit(0);
    }
    close(fds[1]);
    must(fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0, "fcntl");
    deadline = now_ms() + LIMIT_MS;
    for (;;) {
        ssize_t n = read(fds[0], line + start + used, TEXT - used);
        if (n > 0) {
            used += (size_t)n;
            if (used < TEXT)
                continue;
        }
        else if (n == 0)
            break;
        else if ((errno == EAGAIN || errno == EINTR) && now_ms() < deadline) {
            usleep(2000);
            continue;
        }
        kill(pid, SIGKILL);
        killed = 1;
        break;
    }
    close(fds[0]);
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    line[start + used] = '\0';
    if (lists)
        append(line, "last=%d ", sh->last);
    if (lists & LIST_PW) {
        append_ranges(line, "pw-preset", sh->pw_preset);
        append_ranges(line, "pw-stored", sh->pw_stored);
    }
    if (lists & LIST_TD) {
        append_ranges(line, "td-preset", sh->td_preset);
        append_ranges(line, "td-ret-zero", sh->td_zero);
        append_ranges(line, "td-stored", sh->td_stored);
        if (sh->td_other_key >= 0)
            append(line, "td-first-nonzero-key=%d td-first-nonzero-ret=%d ", sh->td_other_key,
                   sh->td_other_ret);
    }
    if (killed)
        append(line, "outcome=timeout");
    else if (WIFEXITED(status))
        append(line, "outcome=exit:%d", WEXITSTATUS(status));
    else
        append(line, "outcome=signal:%s(%d)", signal_name(WTERMSIG(status)), WTERMSIG(status));
    checks_emit(line);
}

static void run_named(const char *prefix, const char *label, void (*fn)(int), int arg, int needs,
                      int lists)
{
    char check[64];
    snprintf(check, sizeof(check), "%s-%s", prefix, label);
    run(check, fn, arg, needs, lists);
}

static void run_checks(void)
{
    struct {
        char label[16];
        int key;
    } leavers[EXIT_KEYS];
    int leaver_count = 0;
    char label[16];

    sh = mmap(NULL, sizeof(*sh), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    must(sh != MAP_FAILED, "mmap");

    for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); i++)
        run_named("pw-key", special[i].label, pw_key, special[i].key, NEED_PW, 0);
    run("pw-scan", pw_scan, 0, NEED_PW, LIST_PW);
    run("pw-excludes", pw_excludes, FRESH, NEED_PW, 0);
    run("pw-contended", pw_contended, 0, NEED_PW, 0);
    run("pw-relock", relock, 0, NEED_PW, 0);
    run("pw-relock-set", relock, 2, NEED_PW, 0);
    run("pw-unlock-unheld", pw_unlock_unheld, FRESH, NEED_PW, 0);
    run("pw-unlock-others", pw_unlock_others, FRESH, NEED_PW, 0);
    run("pw-set-unlocked", pw_set_unlocked, FRESH, NEED_PW, 0);
    run("pw-set-others", pw_set_others, FRESH, NEED_PW, 0);

    run("pw-2-value", pw2_value, FRESH, NEED_PW2, 0);
    for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); i++)
        run_named("pw-2-key", special[i].label, pw2_key, special[i].key, NEED_PW2, 0);
    run("pw-2-relock", relock, 1, NEED_PW2, 0);
    run("pw-2-null-out", pw2_null_out, FRESH, NEED_PW2, 0);

    run("pw-lock-count", pw_count, FRESH, NEED_PW | BIT(N_COUNT), 0);
    for (int mode = 0; mode < 4; mode++) {
        snprintf(label, sizeof(label), "%d", mode);
        run_named("pw-lockmode", label, pw_mode, mode, NEED_MODE, 0);
    }

    run("td-scan", td_scan, 0, NEED_TD, LIST_TD);
    for (int k = 0; k < SCAN && leaver_count < EXIT_KEYS - 4; k++) {
        if (!sh->td_stored[k])
            continue;
        snprintf(leavers[leaver_count].label, sizeof(leavers[0].label), "%d", k);
        leavers[leaver_count++].key = k;
    }
    for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); i++) {
        run_named("td-key", special[i].label, td_key, special[i].key, NEED_TD, 0);
        if ((have & NEED_TD) != NEED_TD || !sh->td_stored[0] || leaver_count == EXIT_KEYS ||
            (special[i].key >= 0 && special[i].key < SCAN))
            continue;
        snprintf(leavers[leaver_count].label, sizeof(leavers[0].label), "%s", special[i].label);
        leavers[leaver_count++].key = special[i].key;
    }
    thread_key = leaver_count ? leavers[0].key : FRESH;
    if ((have & NEED_TD) == NEED_TD && leaver_count == 0)
        checks_emit("td-separate skipped=no-working-key");
    else
        run("td-separate", td_separate, thread_key, NEED_TD, 0);
    for (int i = 0; i < leaver_count; i++)
        run_named("td-exit", leavers[i].label, td_exit, leavers[i].key, NEED_TD, 0);
    run("cross-pw-first", cross_pw_first, thread_key, NEED_PW | NEED_TD, 0);
    run("cross-td-first", cross_td_first, thread_key, NEED_PW | NEED_TD, 0);
    run("td-while-pw-held", td_while_held, thread_key, NEED_PW | NEED_TD, 0);

    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        run_named(starts[i].label, "first", start_first, (int)i, BIT(starts[i].name),
                  LIST_PW | LIST_TD);
        run_named(starts[i].label, "late", start_late, (int)i, BIT(starts[i].name), 0);
    }

    run("fork-held-by-other", fork_other, FRESH, NEED_PW, 0);
    run("fork-held-by-self", fork_self, FRESH, NEED_PW, 0);
}

#endif
