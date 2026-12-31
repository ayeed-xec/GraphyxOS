/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every part of the system at once, from more threads than there are processors:
 * locks, memory mapped and unmapped, pipes, signals from thread to thread, fork
 * and exec, a file on a tmpfs volume, the root volume and the clock. On one
 * processor the threads take turns; on more, the scheduler, the TLB shootdown,
 * the locks and the file systems run beside each other.
 */

#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

#define THREADS 12
#define ROUNDS 300
#define MAP_SIZE (3 * 16384)
#define BLOCK 512
#define SPIN_ROUNDS 20000000u
#define MAX_SPINNERS 64
#define LOCK_ROUNDS 8000
#define FREE_ROUNDS 2000
#define STUCK_SECONDS 30

static struct worker {
    pthread_t thread;
    atomic_long signals;
    const char *_Atomic step; /* what the thread is doing, for a failure's report */
} workers[THREADS];
static atomic_bool started;
static atomic_int ready, finished;

static _Thread_local int self;

/* Not atomic: the locks are what keeps them right. */
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static long counted;
static pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
static long pair[2];

static _Atomic uint64_t latest;

static atomic_int wrong_pair, wrong_clock, wrong_mapping, wrong_file, wrong_root, wrong_pipe,
    wrong_signal, wrong_child;

static void on_signal(int number)
{
    (void)number;
    atomic_fetch_add(&workers[self].signals, 1);
}

static int sysctl_int(const char *name)
{
    int value = -1;
    size_t size = sizeof(value);

    return sysctlbyname(name, &value, &size, NULL, 0) == 0 ? value : -1;
}

static bool run(const char *path, const char *name, const char *argument)
{
    int status = 0;
    pid_t child = fork();

    if (child == 0) {
        execl(path, name, argument, (char *)NULL);
        _exit(127);
    }
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) &&
           WEXITSTATUS(status) == 0;
}

static bool pair_agrees(bool write)
{
    bool agrees;

    if (write) {
        pthread_rwlock_wrlock(&rwlock);
        agrees = pair[0]++ == pair[1]++;
    }
    else {
        pthread_rwlock_rdlock(&rwlock);
        agrees = pair[0] == pair[1];
    }
    pthread_rwlock_unlock(&rwlock);
    return agrees;
}

/* No processor's clock is behind a time that another one has already read. */
static bool clock_advances(void)
{
    uint64_t seen = atomic_load(&latest);
    const uint64_t now = mach_absolute_time();
    const bool advances = now >= seen;

    while (seen < now && !atomic_compare_exchange_weak(&latest, &seen, now))
        continue;
    return advances;
}

static bool mapping_holds(int round)
{
    bool holds = true;
    unsigned char *p = mmap(NULL, MAP_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);

    if (p == MAP_FAILED)
        return false;
    for (size_t at = 0; at < MAP_SIZE; at += BLOCK) {
        holds = holds && p[at] == 0;
        p[at] = (unsigned char)(self + round + at / BLOCK);
    }
    for (size_t at = 0; at < MAP_SIZE; at += BLOCK)
        holds = holds && p[at] == (unsigned char)(self + round + at / BLOCK);
    return munmap(p, MAP_SIZE) == 0 && holds;
}

static bool file_holds(const char *path, int round)
{
    unsigned char written[BLOCK];
    unsigned char back[BLOCK];
    bool holds;
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0644);

    if (fd < 0)
        return false;
    for (size_t i = 0; i < sizeof(written); i++)
        written[i] = (unsigned char)((size_t)(self * 31 + round) + i);
    holds = write(fd, written, sizeof(written)) == (ssize_t)sizeof(written) &&
            pread(fd, back, sizeof(back), 0) == (ssize_t)sizeof(back) &&
            memcmp(written, back, sizeof(back)) == 0;
    holds = close(fd) == 0 && holds;
    return unlink(path) == 0 && holds;
}

static bool root_reads(void)
{
    uint32_t magic = 0;
    bool reads;
    int fd = open("/bin/hello", O_RDONLY);

    if (fd < 0)
        return false;
    reads = read(fd, &magic, sizeof(magic)) == (ssize_t)sizeof(magic) && magic == 0xfeedfacfu;
    return close(fd) == 0 && reads;
}

static bool pipe_carries(int round)
{
    int ends[2];
    int back = -1;
    bool carries;

    if (pipe(ends) != 0)
        return false;
    carries = write(ends[1], &round, sizeof(round)) == (ssize_t)sizeof(round) &&
              read(ends[0], &back, sizeof(back)) == (ssize_t)sizeof(back) && back == round;
    close(ends[0]);
    close(ends[1]);
    return carries;
}

/*
 * Signal the next thread, and wait until it has run the handler. Signals that are
 * pending merge, so each is waited for before the next; no one else signals it.
 */
static bool signal_arrives(void)
{
    struct worker *next = &workers[(self + 1) % THREADS];
    const long before = atomic_load(&next->signals);

    if (pthread_kill(next->thread, SIGUSR1) != 0)
        return false;
    for (int i = 0; i < 30000 && atomic_load(&next->signals) == before; i++)
        usleep(1000);
    if (atomic_load(&next->signals) == before + 1)
        return true;
    printf("stress: thread %d has handled %ld signals and not one more: %s\n", (self + 1) % THREADS,
           before, atomic_load(&next->step));
    return false;
}

#define STEP(name) atomic_store(&workers[self].step, name)

static void *worker(void *argument)
{
    char path[64];

    self = (int)(intptr_t)argument;
    snprintf(path, sizeof(path), "/private/tmp/stress-%d", self);
    STEP("start");
    atomic_fetch_add(&ready, 1);
    while (!atomic_load(&started))
        sched_yield();
    for (int round = 0; round < ROUNDS; round++) {
        STEP("mutex");
        pthread_mutex_lock(&mutex);
        counted++;
        pthread_mutex_unlock(&mutex);
        STEP("rwlock");
        wrong_pair += !pair_agrees(round % 8 == 0);
        STEP("clock");
        wrong_clock += !clock_advances();
        STEP("mapping");
        wrong_mapping += !mapping_holds(round);
        STEP("file");
        wrong_file += !file_holds(path, round);
        STEP("root");
        wrong_root += !root_reads();
        STEP("pipe");
        wrong_pipe += !pipe_carries(round);
        STEP("signal");
        if (round % 16 == 0)
            wrong_signal += !signal_arrives();
        STEP("child");
        if (round % 100 == 0)
            wrong_child += !run("/usr/bin/true", "true", NULL);
    }
    STEP("end");
    /* A thread that has ended cannot take the signal of the one before it. */
    atomic_fetch_add(&finished, 1);
    while (atomic_load(&finished) < THREADS)
        usleep(1000);
    return NULL;
}

static void interrupt(int number)
{
    (void)number;
}

static atomic_long lock_rounds;

static void lock_rounds_done(void)
{
    atomic_fetch_add(&finished, 1);
    while (atomic_load(&finished) < THREADS)
        usleep(1000);
}

/* The threads ask for the lock without a break, so it is hardly ever free. */
static void *lock_worker(void *argument)
{
    self = (int)(intptr_t)argument;
    for (int round = 0; round < LOCK_ROUNDS; round++) {
        wrong_pair += !pair_agrees((round + self) % 8 == 0);
        atomic_fetch_add(&lock_rounds, 1);
    }
    lock_rounds_done();
    return NULL;
}

/*
 * The threads pause between their locks, so it is free again and again. The kernel starts
 * its record of the lock anew each time a writer takes it free.
 */
static void *free_lock_worker(void *argument)
{
    self = (int)(intptr_t)argument;
    for (int round = 0; round < FREE_ROUNDS; round++) {
        wrong_pair += !pair_agrees((round + self) % 2 == 0);
        atomic_fetch_add(&lock_rounds, 1);
        usleep((useconds_t)((round + self) % 5) * 20);
    }
    lock_rounds_done();
    return NULL;
}

static long long milliseconds(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/*
 * Threads wait for one read-write lock while signals interrupt their waits. A thread
 * that the kernel miscounts then is asleep for good, and every thread behind it (ADR-205).
 */
static bool interrupted_locks_are_granted(void *(*body)(void *), int rounds)
{
    const long all = (long)THREADS * rounds;
    long long moved = milliseconds();
    long last = 0;

    atomic_store(&finished, 0);
    atomic_store(&lock_rounds, 0);
    for (intptr_t i = 0; i < THREADS; i++)
        CHECK(pthread_create(&workers[i].thread, NULL, body, (void *)i) == 0);
    for (unsigned next = 0; atomic_load(&finished) < THREADS; next++) {
        const long now = atomic_load(&lock_rounds);

        if (now != last) {
            last = now;
            moved = milliseconds();
        }
        else if (milliseconds() - moved > STUCK_SECONDS * 1000) {
            printf("stress: the lock's threads stopped after %ld of %ld rounds\n", now, all);
            return false;
        }
        /* The last thread to finish may end between the two, and that is no failure. */
        if (atomic_load(&finished) < THREADS)
            pthread_kill(workers[next % THREADS].thread, SIGUSR2);
    }
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_join(workers[i].thread, NULL) == 0);
    return atomic_load(&lock_rounds) == all;
}

static void *spin(void *argument)
{
    uint32_t x = (uint32_t)(uintptr_t)argument + 1;

    for (uint32_t i = 0; i < SPIN_ROUNDS; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    return (void *)(uintptr_t)x;
}

/* The time COUNT threads take when each has the same work to do. */
static long long spin_time(int count)
{
    pthread_t threads[MAX_SPINNERS];
    const long long start = milliseconds();

    for (int i = 0; i < count; i++)
        CHECK(pthread_create(&threads[i], NULL, spin, (void *)(uintptr_t)i) == 0);
    for (int i = 0; i < count; i++) {
        void *result = NULL;
        CHECK(pthread_join(threads[i], &result) == 0 && result != NULL);
    }
    return milliseconds() - start;
}

int main(void)
{
    struct sigaction action = {.sa_handler = on_signal, .sa_flags = SA_RESTART};
    struct sigaction interruption = {.sa_handler = interrupt};
    const int ncpu = sysctl_int("hw.ncpu");
    const int active = sysctl_int("hw.activecpu");
    long long start, speedup = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("stress: hw.ncpu=%d hw.activecpu=%d\n", ncpu, active);
    CHECK(ncpu >= 1 && ncpu <= MAX_SPINNERS && active == ncpu);
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
    CHECK(sigaction(SIGUSR2, &interruption, NULL) == 0);
    /* The root is read-only, so without a volume here every file fails. */
    CHECK(access("/private/tmp", W_OK) == 0 ||
          run("/sbin/mount_tmpfs", "mount_tmpfs", "/private/tmp"));

    start = milliseconds();
    for (intptr_t i = 0; i < THREADS; i++) {
        if (pthread_create(&workers[i].thread, NULL, worker, (void *)i) != 0) {
            printf("stress: failed: thread %d: %s\n", (int)i, strerror(errno));
            return 1;
        }
    }
    /* The handler counts by the number a thread gives itself when it begins. */
    while (atomic_load(&ready) < THREADS)
        usleep(1000);
    atomic_store(&started, true);
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_join(workers[i].thread, NULL) == 0);
    printf("stress: %d threads, %d rounds, %lld ms\n", THREADS, ROUNDS, milliseconds() - start);

    CHECK(counted == THREADS * ROUNDS);
    CHECK(wrong_pair == 0);
    CHECK(wrong_clock == 0);
    CHECK(wrong_mapping == 0);
    CHECK(wrong_file == 0);
    CHECK(wrong_root == 0);
    CHECK(wrong_pipe == 0);
    CHECK(wrong_signal == 0);
    CHECK(wrong_child == 0);

    start = milliseconds();
    if (!interrupted_locks_are_granted(free_lock_worker, FREE_ROUNDS)) {
        CHECK(!"every thread is granted a lock that is free at times");
        return finish("stress"); /* its threads are asleep for good */
    }
    printf("stress: %d locks that are free at times, %lld ms\n", THREADS * FREE_ROUNDS,
           milliseconds() - start);

    start = milliseconds();
    if (!interrupted_locks_are_granted(lock_worker, LOCK_ROUNDS)) {
        CHECK(!"every thread is granted the lock");
        return finish("stress"); /* its threads are asleep for good */
    }
    CHECK(wrong_pair == 0);
    printf("stress: %d locks interrupted by signals, %lld ms\n", THREADS * LOCK_ROUNDS,
           milliseconds() - start);

    /* The best of three, because the host may have other work. */
    for (int i = 0; ncpu >= 1 && ncpu <= MAX_SPINNERS && i < 3; i++) {
        const long long one = spin_time(1);
        const long long all = spin_time(ncpu);

        if (all > 0 && 100 * one * ncpu / all > speedup)
            speedup = 100 * one * ncpu / all;
    }
    printf("stress: speed-up %lld%% with %d threads\n", speedup, ncpu);
    return finish("stress");
}
