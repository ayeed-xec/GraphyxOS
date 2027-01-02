// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The window server's epoch file: its course, files that are not to be believed, every system call
// failing once, and a program that dies before each of them.

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "epoch.h"
#include "seal.h"

#define LAST 127u
#define SIZE 80

static unsigned long checks, failures;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                   \
        }                                                                                          \
    } while (0)

// ---- calls that fail, or that the program dies before ----

enum trouble { NONE, FAILS, DIES, SHORT, INTERRUPTED };
static enum trouble trouble;
static long countdown;

static bool struck(void)
{
    if (trouble == NONE || --countdown != 0)
        return false;
    if (trouble == DIES)
        _exit(42);
    return true;
}

int __real_openat(int directory, const char *name, int flags, ...);
int __wrap_openat(int directory, const char *name, int flags, ...);
int __wrap_openat(int directory, const char *name, int flags, ...)
{
    va_list rest;
    va_start(rest, flags);
    const mode_t mode = flags & O_CREAT ? (mode_t)va_arg(rest, int) : 0;
    va_end(rest);
    if (struck()) {
        errno = EIO;
        return -1;
    }
    return __real_openat(directory, name, flags, mode);
}
ssize_t __real_read(int fd, void *bytes, size_t size);
ssize_t __wrap_read(int fd, void *bytes, size_t size);
ssize_t __wrap_read(int fd, void *bytes, size_t size)
{
    if (struck()) {
        if (trouble == SHORT)
            return __real_read(fd, bytes, 7);
        errno = trouble == INTERRUPTED ? EINTR : EIO;
        return -1;
    }
    return __real_read(fd, bytes, size);
}
ssize_t __real_write(int fd, const void *bytes, size_t size);
ssize_t __wrap_write(int fd, const void *bytes, size_t size);
ssize_t __wrap_write(int fd, const void *bytes, size_t size)
{
    if (trouble == DIES && countdown == 1) // half of it is there
        (void)!__real_write(fd, bytes, size / 2);
    if (struck()) {
        if (trouble == SHORT)
            return __real_write(fd, bytes, 5);
        errno = trouble == INTERRUPTED ? EINTR : ENOSPC;
        return -1;
    }
    return __real_write(fd, bytes, size);
}
#define WRAP(name, parameters, arguments)                                                          \
    int __real_##name parameters;                                                                  \
    int __wrap_##name parameters;                                                                  \
    int __wrap_##name parameters                                                                   \
    {                                                                                              \
        if (struck()) {                                                                            \
            errno = EIO;                                                                           \
            return -1;                                                                             \
        }                                                                                          \
        return __real_##name arguments;                                                            \
    }
WRAP(fsync, (int fd), (fd))
WRAP(fchmod, (int fd, mode_t mode), (fd, mode))
WRAP(fstat, (int fd, struct stat *about), (fd, about))
WRAP(unlinkat, (int directory, const char *name, int flags), (directory, name, flags))
WRAP(renameat, (int from, const char *old, int to, const char *name), (from, old, to, name))

// Stands for HMAC-SHA-256: every bit of the key and the bytes changes it.
void seal(const uint8_t key[EPOCH_KEY_SIZE], const void *bytes, size_t length,
          uint8_t out[SEAL_SIZE])
{
    uint64_t state = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < EPOCH_KEY_SIZE + length; i++) {
        state ^= i < EPOCH_KEY_SIZE ? key[i] : ((const uint8_t *)bytes)[i - EPOCH_KEY_SIZE];
        state *= UINT64_C(1099511628211);
    }
    for (size_t i = 0; i < SEAL_SIZE; i++)
        out[i] = (uint8_t)(state >> (i % 8 * 8));
}

// ---- the tests ----

static char directory[] = "/tmp/epoch.XXXXXX";
static char path[64], path_new[64];

static bool same_key(const struct epoch *a, const struct epoch *b)
{
    return memcmp(a->key, b->key, sizeof a->key) == 0;
}

static struct epoch next(void)
{
    struct epoch epoch = {0};
    struct stat about;
    CHECK(epoch_next(directory, LAST, &epoch));
    CHECK(epoch.number >= 1 && epoch.number <= LAST);
    CHECK(stat(path, &about) == 0 && (about.st_mode & 07777) == 0600 && about.st_size == SIZE);
    CHECK(access(path_new, F_OK) != 0);
    return epoch;
}

static void course(void)
{
    struct epoch first = next(), before = first;
    CHECK(first.number == 1);
    for (uint32_t i = 2; i <= LAST; i++) {
        struct epoch epoch = next();
        CHECK(epoch.number == i && same_key(&epoch, &first));
        before = epoch;
    }
    struct epoch again = next(); // another round, another key
    CHECK(before.number == LAST && again.number == 1 && !same_key(&again, &first));
    unlink(path);
    struct epoch lost = next();
    CHECK(lost.number == 1 && !same_key(&lost, &again));
    umask(0777); // the mode is ours to say
    next();
    umask(0);
    next();
    umask(022);
}

// None of these is believed: the epoch is the first, with a key that nobody knows.
static void not_believed(void)
{
    uint8_t good[SIZE + 1] = {0}, bad[SIZE + 1];
    struct epoch from = next();
    int fd = open(path, O_RDONLY);
    CHECK(__real_read(fd, good, SIZE) == SIZE);
    close(fd);
    for (size_t i = 0; i < SIZE + 3; i++) {
        size_t size = SIZE;
        memcpy(bad, good, sizeof bad);
        if (i < SIZE)
            bad[i] ^= (uint8_t)(1u << i % 8);
        else
            size = i == SIZE ? 0 : i == SIZE + 1 ? SIZE - 1 : SIZE + 1;
        fd = open(path, O_WRONLY | O_TRUNC | O_CREAT, 0600);
        CHECK(__real_write(fd, bad, size) == (ssize_t)size);
        close(fd);
        struct epoch epoch = next();
        CHECK(epoch.number == 1 && !same_key(&epoch, &from));
        from = epoch;
        fd = open(path, O_RDONLY);
        CHECK(__real_read(fd, good, SIZE) == SIZE);
        close(fd);
    }
    static const mode_t modes[] = {0640, 0604, 0620, 0660, 0666};
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        chmod(path, modes[i]);
        struct epoch epoch = next();
        CHECK(epoch.number == 1 && !same_key(&epoch, &from));
        from = epoch;
    }
    // A link to a good file, a good file with another name, a folder, a pipe.
    char other[80];
    snprintf(other, sizeof other, "%s/other", directory);
    CHECK(rename(path, other) == 0 && symlink(other, path) == 0);
    struct epoch epoch = next();
    CHECK(epoch.number == 1 && !same_key(&epoch, &from));
    unlink(other);
    CHECK(link(path, other) == 0);
    CHECK(next().number == 1);
    unlink(other);
    unlink(path);
    CHECK(mkfifo(path, 0600) == 0);
    CHECK(next().number == 1);
    if (geteuid() == 0) { // somebody else's
        CHECK(chown(path, 12345, 0) == 0);
        CHECK(next().number == 1);
    }
    // What is in the way of the new file: a link that leads elsewhere is not followed.
    CHECK(symlink("/tmp/epoch-must-not-be-there", path_new) == 0);
    CHECK(next().number == 2);
    CHECK(access("/tmp/epoch-must-not-be-there", F_OK) != 0);
}

// Not on disk: the epoch is another one all the same, and its key is not the one in the file.
static void not_saved(const struct epoch *before)
{
    struct epoch epoch = {0};
    CHECK(!epoch_next(directory, LAST, &epoch));
    CHECK(epoch.number >= 1 && epoch.number <= LAST && !same_key(&epoch, before));
}

static void troubles(void)
{
    struct epoch before = next();
    CHECK(mkdir(path_new, 0700) == 0);
    not_saved(&before);
    CHECK(rmdir(path_new) == 0);
    struct epoch none;
    CHECK(!epoch_next("/nowhere/at/all", LAST, &none) && none.number == 1);
    unsigned long calls = 0;
    for (long at = 1;; at++) {
        struct epoch epoch = {0};
        trouble = FAILS;
        countdown = at;
        const bool saved = epoch_next(directory, LAST, &epoch);
        const bool all = countdown > 0;
        trouble = NONE;
        CHECK(epoch.number >= 1 && epoch.number <= LAST);
        CHECK(access(path_new, F_OK) != 0 || !saved);
        struct epoch after = next();
        // Whoever was told that it is saved is followed by the next number and the same key.
        CHECK(!saved || (after.number == epoch.number + 1 && same_key(&after, &epoch)));
        CHECK(saved || !same_key(&after, &epoch));
        if (all)
            break;
        calls++;
    }
    for (long at = 1;; at++) {
        before = next();
        const pid_t child = fork();
        if (child == 0) {
            struct epoch epoch;
            trouble = DIES;
            countdown = at;
            epoch_next(directory, LAST, &epoch);
            _exit(0);
        }
        int status = 0;
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status));
        // The old one or the new one, never none: the key is still the same.
        struct epoch after = next();
        CHECK(same_key(&after, &before));
        CHECK(after.number == before.number + 1 || after.number == before.number + 2);
        if (WEXITSTATUS(status) == 0)
            break;
        CHECK(WEXITSTATUS(status) == 42);
    }
    for (int kind = SHORT; kind <= INTERRUPTED; kind++) {
        for (long at = 1; at <= 14; at++) { // only reads and writes know these two
            before = next();
            trouble = (enum trouble)kind;
            countdown = at;
            struct epoch epoch;
            epoch_next(directory, LAST, &epoch);
            trouble = NONE;
        }
    }
    printf("windowserver_epoch: each of %lu system calls failed once\n", calls);
}

int main(void)
{
    CHECK(mkdtemp(directory) != NULL);
    snprintf(path, sizeof path, "%s/epoch", directory);
    snprintf(path_new, sizeof path_new, "%s/epoch.new", directory);
    course();
    not_believed();
    troubles();
    unlink(path);
    CHECK(rmdir(directory) == 0);
    printf("windowserver_epoch: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
