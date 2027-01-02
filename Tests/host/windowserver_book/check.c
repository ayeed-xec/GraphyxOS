// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The file with the order of the windows: files that are not to be believed, every system call
// failing once, a program that dies before each of them, and one that is killed while it writes.

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "book.h"
#include "ws_book.h"

#define SIZE sizeof(struct ws_book)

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

static bool dies;
static long countdown;

static bool struck(void)
{
    if (countdown == 0 || --countdown != 0)
        return false;
    if (dies)
        _exit(42);
    errno = EIO;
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
    return struck() ? -1 : __real_openat(directory, name, flags, mode);
}
#define WRAP(type, name, parameters, arguments, failed)                                            \
    type __real_##name parameters;                                                                 \
    type __wrap_##name parameters;                                                                 \
    type __wrap_##name parameters                                                                  \
    {                                                                                              \
        return struck() ? failed : __real_##name arguments;                                        \
    }
WRAP(ssize_t, write, (int fd, const void *bytes, size_t size), (fd, bytes, size), -1)
WRAP(int, fchmod, (int fd, mode_t mode), (fd, mode), -1)
WRAP(int, fstat, (int fd, struct stat *about), (fd, about), -1)
WRAP(int, unlinkat, (int directory, const char *name, int flags), (directory, name, flags), -1)
WRAP(void *, mmap, (void *at, size_t size, int protection, int flags, int fd, off_t offset),
     (at, size, protection, flags, fd, offset), MAP_FAILED)

// ---- the tests ----

static char directory[] = "/tmp/book.XXXXXX";
static char path[64];
static const uint8_t ROUND[WS_WIRE_TOKEN_SIZE] = {7, 7, 7};

// As a server that starts: the count of windows it finds, or -1 without a file.
static long next(void)
{
    const ws_window_id *places;
    struct stat about;
    void *memory = book_map(directory, SIZE);
    if (memory == NULL)
        return -1;
    CHECK(stat(path, &about) == 0 && (about.st_mode & 07777) == 0600 &&
          about.st_size == (off_t)SIZE && (size_t)about.st_blocks * 512 >= SIZE);
    struct ws_book *book = ws_book_open(memory, ROUND);
    const long found = (long)ws_book_read(book, &places);
    ws_book_write(book, (ws_window_id[]){1, 2, 3}, 3);
    munmap(memory, SIZE);
    return found;
}

static void not_believed(void)
{
    CHECK(next() == 0);
    CHECK(next() == 3);
    static const mode_t modes[] = {0640, 0604, 0620, 0660, 0666};
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        chmod(path, modes[i]);
        CHECK(next() == 0);
    }
    static const off_t sizes[] = {0, 1, (off_t)SIZE - 1, (off_t)SIZE + 1};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        CHECK(truncate(path, sizes[i]) == 0);
        CHECK(next() == 0);
    }
    // A link to a good file, a good file with another name, a pipe, somebody else's.
    char other[80];
    snprintf(other, sizeof other, "%s/other", directory);
    CHECK(rename(path, other) == 0 && symlink(other, path) == 0);
    CHECK(next() == 0);
    unlink(other);
    CHECK(link(path, other) == 0);
    CHECK(next() == 0);
    unlink(other);
    unlink(path);
    CHECK(mkfifo(path, 0600) == 0);
    CHECK(next() == 0);
    if (geteuid() == 0) {
        CHECK(chown(path, 12345, 0) == 0);
        CHECK(next() == 0);
    }
    unlink(path);
    umask(0777); // the mode is ours to say
    CHECK(next() == 0);
    umask(0);
    CHECK(next() == 3);
    umask(022);
    // No file can be there.
    unlink(path);
    CHECK(mkdir(path, 0700) == 0);
    CHECK(next() == -1);
    CHECK(rmdir(path) == 0);
    CHECK(book_map("/nowhere/at/all", SIZE) == NULL);
}

static void troubles(void)
{
    for (int old = 0; old < 2; old++) { // with a file, and without
        unsigned long calls = 0;
        for (long at = 1;; at++) {
            unlink(path);
            CHECK(!old || next() == 0);
            countdown = at;
            void *memory = book_map(directory, SIZE);
            const bool all = countdown > 0;
            countdown = 0;
            if (memory != NULL)
                munmap(memory, SIZE);
            CHECK(next() >= 0);
            if (all)
                break;
            calls++;
        }
        for (long at = 1;; at++) {
            unlink(path);
            CHECK(!old || next() == 0);
            const pid_t child = fork();
            if (child == 0) {
                dies = true;
                countdown = at;
                book_map(directory, SIZE);
                _exit(0);
            }
            int status = 0;
            CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status));
            CHECK(next() == (old ? 3 : 0));
            if (WEXITSTATUS(status) == 0)
                break;
            CHECK(WEXITSTATUS(status) == 42);
        }
        printf("windowserver_book: each of %lu system calls failed once\n", calls);
    }
}

// An order that says itself whether it is whole: as many windows as the first one's number says.
static void order_write(struct ws_book *book, uint32_t number)
{
    static ws_window_id places[WS_BOOK_PLACES];
    const uint32_t count = 1 + number * 7919 % WS_BOOK_PLACES;
    for (uint32_t i = 0; i < count; i++)
        places[i] = number + i;
    ws_book_write(book, places, count);
}

static void killed(void)
{
    uint32_t last = 0;
    unsigned long grown = 0;
    unlink(path);
    for (unsigned i = 0; i < 300; i++) {
        int ready[2];
        char byte;
        CHECK(pipe(ready) == 0);
        const pid_t child = fork();
        if (child == 0) {
            struct ws_book *book = ws_book_open(book_map(directory, SIZE), ROUND);
            for (uint32_t number = last + 1;; number++) {
                order_write(book, number);
                if (number == last + 1)
                    (void)!write(ready[1], "", 1);
            }
        }
        CHECK(read(ready[0], &byte, 1) == 1);
        usleep(i * 37 % 1500);
        CHECK(kill(child, SIGKILL) == 0 && waitpid(child, NULL, 0) == child);
        close(ready[0]);
        close(ready[1]);
        void *memory = book_map(directory, SIZE);
        const ws_window_id *places;
        const size_t count = ws_book_read(ws_book_open(memory, ROUND), &places);
        CHECK(count > 0);
        const uint32_t number = places[0];
        CHECK(number > last && count == 1 + number * 7919 % WS_BOOK_PLACES);
        bool whole = true;
        for (uint32_t k = 0; k < count; k++)
            whole = whole && places[k] == number + k;
        CHECK(whole);
        grown += number - last;
        last = number;
        munmap(memory, SIZE);
    }
    fprintf(stderr, "windowserver_book: killed 300 times in %lu writes\n", grown);
}

int main(void)
{
    CHECK(mkdtemp(directory) != NULL);
    snprintf(path, sizeof path, "%s/order", directory);
    not_believed();
    troubles();
    killed();
    unlink(path);
    CHECK(rmdir(directory) == 0);
    printf("windowserver_book: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
