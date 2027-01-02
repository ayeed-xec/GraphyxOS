// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "file.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "settings.h"
#include "system.h"

#define PATH_MOST 256

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t came = PTHREAD_COND_INITIALIZER;
static char newest[SETTINGS_MOST];
static size_t newest_size;
static const char *newest_path;
static bool waiting, has_writer;

size_t file_read(const char *path, char *text, size_t most)
{
    const int file = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (file < 0) {
        return 0;
    }
    size_t size = 0;
    for (;;) {
        const ssize_t got = read(file, text + size, most - size);
        if (got > 0) {
            size += (size_t)got;
        }
        else if (got == 0 || errno != EINTR) {
            size = got == 0 ? size : 0;
            break;
        }
    }
    close(file);
    return size;
}

static bool write_all(const char *path, const char *text, size_t size)
{
    char next[PATH_MOST];
    if (snprintf(next, sizeof next, "%s.new", path) >= (int)sizeof next) {
        return false;
    }
    const int file = open(next, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (file < 0) {
        return false;
    }
    bool good = true;
    for (size_t done = 0; good && done < size;) {
        const ssize_t written = write(file, text + done, size - done);
        good = written > 0 || (written < 0 && errno == EINTR);
        done += written > 0 ? (size_t)written : 0;
    }
    good = good && fsync(file) == 0;
    good = close(file) == 0 && good;
    return good && rename(next, path) == 0;
}

static void writer(void *nothing)
{
    (void)nothing;
    static char text[SETTINGS_MOST];
    bool said = false;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!waiting) {
            pthread_cond_wait(&came, &lock);
        }
        const size_t size = newest_size;
        const char *path = newest_path;
        memcpy(text, newest, size);
        waiting = false;
        pthread_mutex_unlock(&lock);
        if (!write_all(path, text, size) && !said) {
            fprintf(stderr, "coreaudiod: %s: the settings cannot be saved: %s\n", path,
                    strerror(errno));
            said = true;
        }
    }
}

void file_save(const char *path, const char *text, size_t size)
{
    if (size > sizeof newest) {
        return;
    }
    pthread_mutex_lock(&lock);
    memcpy(newest, text, size);
    newest_size = size;
    newest_path = path;
    waiting = true;
    has_writer = has_writer || system_thread("coreaudiod.settings", writer, NULL);
    pthread_cond_signal(&came);
    pthread_mutex_unlock(&lock);
}
