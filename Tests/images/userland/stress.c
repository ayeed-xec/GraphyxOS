/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every part of the system at once: threads on a mutex and a rwlock, memory
 * mapped and unmapped, a pipe, a signal, fork and exec, files on a tmpfs
 * volume and reads of the root, each running in every thread at the same time.
 * On one processor the threads take turns; on more, the scheduler, the TLB,
 * the locks and the file systems are exercised on the real thing.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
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
#define MAPPED 3
#define MAP_SIZE 16384
#define BLOCK 512
#define FORKS 3

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
static atomic_long counter;
static atomic_long readers;
static atomic_long mapped_ok;
static atomic_long file_ok;
static atomic_long pipe_ok;
static atomic_long fork_ok;
static atomic_long signals_sent;
static atomic_long signals_seen;
static atomic_int errors;

static void on_signal(int number)
{
    (void)number;
    atomic_fetch_add(&signals_seen, 1);
}

static int sysctl_int(const char *name)
{
    int value = -1;
    size_t size = sizeof(value);

    if (sysctlbyname(name, &value, &size, NULL, 0) != 0)
        return -1;
    return value;
}

static int mount_tmpfs(void)
{
    pid_t child = fork();
    int status = 0;

    if (child == 0) {
        execl("/sbin/mount_tmpfs", "mount_tmpfs", "/private/tmp", (char *)NULL);
        _exit(127);
    }
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status) == 0 ? 0 : -1;
}

static int check_mapping(int id, int round)
{
    unsigned char *p =
        mmap(NULL, MAPPED * MAP_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);

    if (p == MAP_FAILED)
        return 0;
    for (size_t off = 0; off < MAPPED * MAP_SIZE; off += BLOCK)
        p[off] = (unsigned char)(id + round + off);
    for (size_t off = 0; off < MAPPED * MAP_SIZE; off += BLOCK) {
        if (p[off] != (unsigned char)(id + round + off)) {
            munmap(p, MAPPED * MAP_SIZE);
            return 0;
        }
    }
    return munmap(p, MAPPED * MAP_SIZE) == 0;
}

static int check_file(const char *path, int id, int round)
{
    unsigned char written[BLOCK];
    unsigned char read_back[BLOCK];
    int fd;

    for (size_t i = 0; i < sizeof(written); i++)
        written[i] = (unsigned char)(id * 31 + round + i);
    fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0644);
    if (fd < 0)
        return 0;
    if (write(fd, written, sizeof(written)) != (ssize_t)sizeof(written) ||
        lseek(fd, 0, SEEK_SET) != 0 ||
        read(fd, read_back, sizeof(read_back)) != (ssize_t)sizeof(read_back) ||
        memcmp(written, read_back, sizeof(written)) != 0) {
        close(fd);
        unlink(path);
        return 0;
    }
    close(fd);
    return unlink(path) == 0;
}

static int check_root(void)
{
    unsigned char block[BLOCK];
    int fd = open("/bin/hello", O_RDONLY);
    int ok;

    if (fd < 0)
        return 0;
    ok = read(fd, block, sizeof(block)) > 0;
    close(fd);
    return ok;
}

static int check_pipe(int id)
{
    int fds[2];
    int got = -1;

    if (pipe(fds) != 0)
        return 0;
    if (write(fds[1], &id, sizeof(id)) != (ssize_t)sizeof(id) ||
        read(fds[0], &got, sizeof(got)) != (ssize_t)sizeof(got)) {
        got = -1;
    }
    close(fds[0]);
    close(fds[1]);
    return got == id;
}

static int check_fork_exec(void)
{
    pid_t child = fork();
    int status = 0;

    if (child == 0) {
        execl("/usr/bin/true", "true", (char *)NULL);
        _exit(127);
    }
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return 0;
    return WEXITSTATUS(status) == 0;
}

static void *worker(void *argument)
{
    const int id = (int)(intptr_t)argument;
    char path[64];

    snprintf(path, sizeof(path), "/private/tmp/stress-%d", id);
    for (int round = 0; round < ROUNDS; round++) {
        pthread_mutex_lock(&lock);
        atomic_fetch_add(&counter, 1);
        pthread_mutex_unlock(&lock);

        if ((round & 7) == 0) {
            pthread_rwlock_wrlock(&rwlock);
            atomic_fetch_add(&readers, 1);
            pthread_rwlock_unlock(&rwlock);
        }
        else {
            pthread_rwlock_rdlock(&rwlock);
            (void)atomic_load(&readers);
            pthread_rwlock_unlock(&rwlock);
        }

        if (check_mapping(id, round))
            atomic_fetch_add(&mapped_ok, 1);
        else
            atomic_fetch_add(&errors, 1);

        if (check_file(path, id, round))
            atomic_fetch_add(&file_ok, 1);
        else
            atomic_fetch_add(&errors, 1);

        if (!check_root())
            atomic_fetch_add(&errors, 1);

        if (check_pipe(id))
            atomic_fetch_add(&pipe_ok, 1);
        else
            atomic_fetch_add(&errors, 1);

        if ((round & 15) == 0) {
            atomic_fetch_add(&signals_sent, 1);
            if (kill(getpid(), SIGUSR1) != 0)
                atomic_fetch_add(&errors, 1);
        }

        if (round % (ROUNDS / FORKS) == 0) {
            if (check_fork_exec())
                atomic_fetch_add(&fork_ok, 1);
            else
                atomic_fetch_add(&errors, 1);
        }
    }
    return NULL;
}

static long long monotonic_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int main(void)
{
    static const long long expected = (long long)THREADS * ROUNDS;
    pthread_t threads[THREADS];
    struct sigaction action;
    struct timespec pause = {0, 10000000};
    long long started, elapsed;
    int ncpu = sysctl_int("hw.ncpu");
    int active = sysctl_int("hw.activecpu");

    CHECK(ncpu >= 1);
    CHECK(active >= 1 && active <= ncpu);
    printf("stress: hw.ncpu=%d hw.activecpu=%d\n", ncpu, active);

    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    CHECK(sigaction(SIGUSR1, &action, NULL) == 0);
    /* The volume may already be mounted by the program before this one. */
    CHECK(mount_tmpfs() == 0 || access("/private/tmp", W_OK) == 0);

    started = monotonic_ms();
    for (uintptr_t i = 0; i < THREADS; i++)
        CHECK(pthread_create(&threads[i], NULL, worker, (void *)i) == 0);
    for (uintptr_t i = 0; i < THREADS; i++)
        CHECK(pthread_join(threads[i], NULL) == 0);
    elapsed = monotonic_ms() - started;

    for (int wait = 0; wait < 500 && atomic_load(&signals_seen) < atomic_load(&signals_sent);
         wait++)
        nanosleep(&pause, NULL);

    CHECK(atomic_load(&counter) == expected);
    CHECK(atomic_load(&readers) > 0);
    CHECK(atomic_load(&mapped_ok) == expected);
    CHECK(atomic_load(&file_ok) == expected);
    CHECK(atomic_load(&pipe_ok) == expected);
    CHECK(atomic_load(&fork_ok) == THREADS * FORKS);
    CHECK(atomic_load(&signals_seen) == atomic_load(&signals_sent));
    CHECK(atomic_load(&errors) == 0);
    printf("stress: %d cpus, %d threads, %lld rounds, %lld ms\n", ncpu, THREADS, expected, elapsed);
    return finish("stress");
}
