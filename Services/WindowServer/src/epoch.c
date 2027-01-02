// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "epoch.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "seal.h"

#define NAME "epoch"
#define NAME_NEW "epoch.new"
#define MAGIC UINT32_C(0x45505357) // "WSPE" as bytes
#define VERSION 1u

// The file. It never leaves the machine, so the numbers are as the machine has them.
struct record {
    uint32_t magic;
    uint32_t version;
    uint32_t number;
    uint32_t zero;
    uint8_t key[EPOCH_KEY_SIZE];
    uint8_t check[SEAL_SIZE]; // of all before it, under the key: a damaged file is no file
};

static void check_make(const struct record *record, uint8_t out[SEAL_SIZE])
{
    seal(record->key, record, offsetof(struct record, check), out);
}

static bool read_all(int fd, void *bytes, size_t size)
{
    uint8_t *to = bytes;
    while (size > 0) {
        const ssize_t got = read(fd, to, size);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        to += got;
        size -= (size_t)got;
    }
    return true;
}

static bool write_all(int fd, const void *bytes, size_t size)
{
    const uint8_t *from = bytes;
    while (size > 0) {
        const ssize_t put = write(fd, from, size);
        if (put < 0 && errno == EINTR)
            continue;
        if (put <= 0)
            return false;
        from += put;
        size -= (size_t)put;
    }
    return true;
}

// What another user could have written or read is not believed.
static bool record_load(int directory, uint32_t last, struct record *out)
{
    struct stat about;
    uint8_t check[SEAL_SIZE];
    const int fd = openat(directory, NAME, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;
    const bool ours = fstat(fd, &about) == 0 && S_ISREG(about.st_mode) &&
                      about.st_uid == geteuid() && (about.st_mode & 077) == 0 &&
                      about.st_nlink == 1 && about.st_size == (off_t)sizeof *out &&
                      read_all(fd, out, sizeof *out);
    close(fd);
    if (!ours || out->magic != MAGIC || out->version != VERSION || out->zero != 0 ||
        out->number == 0 || out->number > last)
        return false;
    check_make(out, check);
    return memcmp(check, out->check, sizeof check) == 0;
}

// Another file takes the place of the old one at once, when all of it is on disk. So a crash at any
// moment leaves the old one or the new one.
static bool record_save(int directory, const struct record *record)
{
    if (unlinkat(directory, NAME_NEW, 0) != 0 && errno != ENOENT) // of a server that crashed here
        return false;
    const int fd =
        openat(directory, NAME_NEW, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    const bool written =
        fchmod(fd, 0600) == 0 && write_all(fd, record, sizeof *record) && fsync(fd) == 0;
    if ((close(fd) == 0 && written) && renameat(directory, NAME_NEW, directory, NAME) == 0)
        return fsync(directory) == 0;
    unlinkat(directory, NAME_NEW, 0);
    return false;
}

bool epoch_next(const char *directory, uint32_t last, struct epoch *out)
{
    struct record record;
    const int fd = open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    const bool known = fd >= 0 && record_load(fd, last, &record);
    if (!known || record.number == last) {
        record = (struct record){.magic = MAGIC, .version = VERSION};
        arc4random_buf(record.key, sizeof record.key);
    }
    record.number++;
    check_make(&record, record.check);
    const bool saved = fd >= 0 && record_save(fd, &record);
    if (fd >= 0)
        close(fd);
    if (!saved)
        arc4random_buf(record.key, sizeof record.key);
    out->number = record.number;
    memcpy(out->key, record.key, sizeof out->key);
    return saved;
}
