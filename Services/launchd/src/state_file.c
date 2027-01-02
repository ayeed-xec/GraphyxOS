/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A write makes a new file beside the old one, syncs it, renames it over the old one
 * and syncs the directory. Until the rename is on the disk the name means the old file,
 * after it the new one, and the new one was complete before. Nothing here relies on the
 * order in which a disk without a sync keeps changes.
 *
 * Before the rename the old file, which the caller read and found good, gets the second
 * name "<name>.previous", and that is synced first. So the name and the previous copy are
 * two files that were good at every step, and a file that is not good never becomes the
 * copy: it is set aside as "<name>.damaged" and the copy stays.
 *
 * New files are called "<name>.new-" and 16 random hexadecimal digits, and so is the second
 * name of the old file on its way. A write that was killed leaves them behind; the next
 * write removes them. The name is random not against others, who cannot write in root's
 * directory, but so that a writer which somebody took for dead can never rename the
 * half-written file of the next one.
 */

#include "state_file.h"

#include "state_file_ops.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

/* The host suite, which need not run as root, sets it to who runs the test. */
#ifndef STATE_FILE_OWNER
#define STATE_FILE_OWNER 0
#endif

#define NAME_BYTES 256 /* NAME_MAX and the zero byte */
#define NEW_MARK ".new-"
#define DAMAGED_MARK ".damaged"
#define PREVIOUS_MARK ".previous"
#define DIGITS 16
#define TRIES 4
#define INTERRUPTS_MAX 100
#define LEFTOVERS_MAX 8
#define ENTRIES_MAX 65536u

/* Tries again after a signal, but not for ever. */
#define UNINTERRUPTED(error, call)                                                                 \
    do {                                                                                           \
        int interrupts_ = 0;                                                                       \
        do {                                                                                       \
            (error) = (call);                                                                      \
        } while ((error) == EINTR && ++interrupts_ < INTERRUPTS_MAX);                              \
    } while (0)

static bool name_valid(const char *name)
{
    size_t length = strlen(name);

    /* The longest name made of it is that of rename_damaged, longer than the previous copy's. */
    return length != 0 && length + strlen(DAMAGED_MARK "-") + DIGITS < NAME_BYTES &&
           name[0] != '.' && strchr(name, '/') == NULL;
}

/* Who can write in the directory can put any file under the name. */
static int directory_check(const struct state_files *files, int directory)
{
    struct stat st;
    int error;

    UNINTERRUPTED(error, files->stat(files->ctx, directory, &st));
    if (error != 0) {
        return error;
    }
    return S_ISDIR(st.st_mode) && st.st_uid == files->owner && (st.st_mode & 022) == 0 ? 0 : EPERM;
}

int state_file_sync(const struct state_files *files, int fd)
{
    int error;

    UNINTERRUPTED(error, files->sync_medium(files->ctx, fd));
    switch (error) {
    case 0:
    case EINTR:
    /* These say that data was lost. Another sync could return 0 and not bring it back. */
    case EIO:
    case ENOSPC:
    case EDQUOT:
    case EROFS:
        return error;
    default:
        break; /* the file system does not know it */
    }
    UNINTERRUPTED(error, files->sync(files->ctx, fd));
    return error;
}

/* ---- leftovers ---- */

struct leftovers {
    const char *name;
    size_t seen;
    size_t count;
    char names[LEFTOVERS_MAX][NAME_BYTES];
};

static bool leftover_note(void *arg, const char *entry)
{
    struct leftovers *left = arg;
    size_t length = strlen(left->name);
    size_t mark = strlen(NEW_MARK);

    if (left->count == LEFTOVERS_MAX) {
        return false; /* the list was interrupted and starts again */
    }
    if (strncmp(entry, left->name, length) == 0 && strncmp(entry + length, NEW_MARK, mark) == 0 &&
        strlen(entry + length + mark) == DIGITS &&
        strspn(entry + length + mark, "0123456789abcdef") == DIGITS) {
        memcpy(left->names[left->count++], entry, length + mark + DIGITS + 1);
    }
    return left->count < LEFTOVERS_MAX && ++left->seen < ENTRIES_MAX;
}

/*
 * Removes what earlier writes left behind. Fails only when so many stay that one
 * more would let them grow without end.
 */
static int leftovers_remove(const struct state_files *files, int directory, const char *name)
{
    struct leftovers left = {.name = name};
    size_t kept = 0;
    int last = 0;
    int error;

    UNINTERRUPTED(error, files->list(files->ctx, directory, leftover_note, &left));
    (void)error; /* what was found until then is good */
    for (size_t i = 0; i < left.count; i++) {
        UNINTERRUPTED(error, files->unlink(files->ctx, directory, left.names[i]));
        if (error != 0 && error != ENOENT) {
            last = error;
            kept++;
        }
    }
    return kept == LEFTOVERS_MAX ? last : 0;
}

/* name, mark and random digits. */
static int random_name(const struct state_files *files, const char *name, const char *mark,
                       char out[NAME_BYTES])
{
    unsigned char bits[DIGITS / 2];
    size_t length;
    int error;

    UNINTERRUPTED(error, files->random(files->ctx, bits, sizeof(bits)));
    if (error != 0) {
        return error;
    }
    length = (size_t)snprintf(out, NAME_BYTES, "%s%s", name, mark);
    for (size_t i = 0; i < sizeof(bits); i++) {
        length += (size_t)snprintf(out + length, NAME_BYTES - length, "%02x", bits[i]);
    }
    return 0;
}

static void forget(const struct state_files *files, int directory, const char *name)
{
    int error;

    UNINTERRUPTED(error, files->unlink(files->ctx, directory, name));
    (void)error; /* the next write tries again */
}

/* ---- reading ---- */

/*
 * The owner and mode of the directory and of the file say who can change them. The number
 * of links says nothing: link(2) needs no right on the file, and a crash can keep both
 * names of a rename.
 */
static int open_checked(const struct state_files *files, int directory, const char *name,
                        size_t cap, int *fd, struct stat *st)
{
    int error;

    /* Not blocking, so that a FIFO of that name holds nobody up. */
    UNINTERRUPTED(error, files->open(files->ctx, directory, name,
                                     O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0, fd));
    if (error != 0) {
        /* ELOOP is a symbolic link; the others are sockets and devices. */
        return error == ELOOP || error == ENXIO || error == EOPNOTSUPP ? EPERM : error;
    }
    UNINTERRUPTED(error, files->stat(files->ctx, *fd, st));
    if (error == 0) {
        if (!S_ISREG(st->st_mode) || st->st_uid != files->owner || (st->st_mode & 022) != 0) {
            error = EPERM;
        }
        else if (st->st_size < 0 || (uintmax_t)st->st_size > cap) {
            error = EFBIG;
        }
    }
    if (error != 0) {
        files->close(files->ctx, *fd);
    }
    return error;
}

/* The file is never changed in place, so a size that is not the one of stat is an error. */
static int read_all(const struct state_files *files, int fd, unsigned char *bytes, size_t length)
{
    size_t at = 0;

    for (;;) {
        size_t done = 0;
        int error;

        UNINTERRUPTED(error, files->read(files->ctx, fd, bytes + at, length + 1 - at, &done));
        if (error != 0) {
            return error;
        }
        if (done == 0) {
            return at == length ? 0 : EIO;
        }
        at += done;
        if (at > length) {
            return EIO;
        }
    }
}

/* file: the file of the name. previous: its previous copy, alone or when there is no file. */
static int read_copy(const struct state_files *files, int directory, const char *name, size_t cap,
                     bool file, bool previous, unsigned char **bytes, size_t *length)
{
    char copy[NAME_BYTES];
    unsigned char *buffer;
    struct stat st;
    int fd = -1;
    int error;

    *bytes = NULL;
    *length = 0;
    if (!name_valid(name) || cap == SIZE_MAX) {
        return EINVAL;
    }
    error = directory_check(files, directory);
    if (error != 0) {
        return error;
    }
    error = file ? open_checked(files, directory, name, cap, &fd, &st) : ENOENT;
    /* Only for a name without a file: one that is there and refused is not passed over. */
    if (error == ENOENT && previous) {
        snprintf(copy, sizeof(copy), "%s" PREVIOUS_MARK, name);
        error = open_checked(files, directory, copy, cap, &fd, &st);
    }
    if (error != 0) {
        return error;
    }
    buffer = files->allocate(files->ctx, (size_t)st.st_size + 1);
    error = buffer == NULL ? ENOMEM : read_all(files, fd, buffer, (size_t)st.st_size);
    files->close(files->ctx, fd);
    if (error != 0) {
        free(buffer);
        return error;
    }
    *bytes = buffer;
    *length = (size_t)st.st_size;
    return 0;
}

int state_file_read(const struct state_files *files, int directory, const char *name, size_t cap,
                    unsigned char **bytes, size_t *length)
{
    return read_copy(files, directory, name, cap, true, true, bytes, length);
}

int state_file_read_previous(const struct state_files *files, int directory, const char *name,
                             size_t cap, unsigned char **bytes, size_t *length)
{
    return read_copy(files, directory, name, cap, false, true, bytes, length);
}

/* ---- writing ---- */

static int fill(const struct state_files *files, int fd, const unsigned char *bytes, size_t length)
{
    size_t at = 0;
    int error;

    while (at < length) {
        size_t done = 0;

        UNINTERRUPTED(error, files->write(files->ctx, fd, bytes + at, length - at, &done));
        if (error != 0) {
            return error;
        }
        if (done == 0 || done > length - at) {
            return EIO;
        }
        at += done;
    }
    /* Not in open(2), where the umask has a say. */
    UNINTERRUPTED(error, files->chmod(files->ctx, fd, 0644));
    return error != 0 ? error : state_file_sync(files, fd);
}

/* A complete file on the disk under a new name; none when it fails. */
static int new_file(const struct state_files *files, int directory, const char *name,
                    const unsigned char *bytes, size_t length, char out[NAME_BYTES])
{
    int fd = -1;
    int error = EEXIST;

    for (int i = 0; i < TRIES && error == EEXIST; i++) {
        error = random_name(files, name, NEW_MARK, out);
        if (error == 0) {
            UNINTERRUPTED(error, files->open(files->ctx, directory, out,
                                             O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC |
                                                 O_NONBLOCK,
                                             0600, &fd));
        }
    }
    if (error != 0) {
        return error;
    }
    error = fill(files, fd, bytes, length);
    files->close(files->ctx, fd);
    if (error != 0) {
        forget(files, directory, out);
    }
    return error;
}

/*
 * Renames from to the name of the damaged file. An older one goes in the same step. A
 * directory there, or anything there when from is a directory, is no older one and cannot
 * be replaced: it moves to a name of its own first.
 */
static int rename_damaged(const struct state_files *files, int directory, const char *name,
                          const char *from)
{
    char damaged[NAME_BYTES];
    char moved[NAME_BYTES];
    int error;

    snprintf(damaged, sizeof(damaged), "%s" DAMAGED_MARK, name);
    UNINTERRUPTED(error, files->rename(files->ctx, directory, from, damaged));
    if (error == EISDIR || error == ENOTDIR || error == ENOTEMPTY || error == EEXIST) {
        error = random_name(files, name, DAMAGED_MARK "-", moved);
        if (error == 0) {
            UNINTERRUPTED(error, files->rename(files->ctx, directory, damaged, moved));
        }
        if (error == 0) {
            UNINTERRUPTED(error, files->rename(files->ctx, directory, from, damaged));
        }
    }
    return error;
}

/*
 * Gives the damaged file its second name, which is on the disk before the first one
 * is taken away. When no way to keep it works, the save goes on without: what launchctl
 * was asked for counts more than a file that nobody can use. Fails only when the sync does,
 * as the one after the save could then return 0 and be wrong.
 */
static int keep_damaged(const struct state_files *files, int directory, const char *name)
{
    char link[NAME_BYTES];
    int error = EEXIST;

    for (int i = 0; i < TRIES && error == EEXIST; i++) {
        error = random_name(files, name, NEW_MARK, link);
        if (error == 0) {
            UNINTERRUPTED(error, files->link(files->ctx, directory, name, link));
        }
    }
    if (error == ENOENT) {
        return 0;
    }
    if (error == 0) {
        error = rename_damaged(files, directory, name, link);
        /* rename(2) does nothing when both are one file, after an earlier try. */
        forget(files, directory, link);
    }
    if (error != 0) {
        /* A directory, a file system without links, or a disk without room for one. After a
         * crash here the name can be missing, which means what the damaged file means: an
         * empty set. */
        (void)rename_damaged(files, directory, name, name);
    }
    return state_file_sync(files, directory);
}

/*
 * Gives the old file the name of the previous copy, in place of the older copy and in one
 * step, so that there is a good copy at any time. No old file, a file system without links,
 * no room for one or a directory in the way: the older copy stays and the save goes on.
 * Fails only when the sync does.
 */
static int keep_previous(const struct state_files *files, int directory, const char *name)
{
    char previous[NAME_BYTES];
    char link[NAME_BYTES];
    int error = EEXIST;

    for (int i = 0; i < TRIES && error == EEXIST; i++) {
        error = random_name(files, name, NEW_MARK, link);
        if (error == 0) {
            UNINTERRUPTED(error, files->link(files->ctx, directory, name, link));
        }
    }
    if (error != 0) {
        return 0;
    }
    snprintf(previous, sizeof(previous), "%s" PREVIOUS_MARK, name);
    UNINTERRUPTED(error, files->rename(files->ctx, directory, link, previous));
    /* rename(2) does nothing when both are one file, after a write that did not end. */
    forget(files, directory, link);
    return error != 0 ? 0 : state_file_sync(files, directory);
}

int state_file_write(const struct state_files *files, int directory, const char *name,
                     const unsigned char *bytes, size_t length, bool set_aside)
{
    char made[NAME_BYTES];
    int error;

    if (!name_valid(name)) {
        return EINVAL;
    }
    error = directory_check(files, directory);
    if (error == 0) {
        error = leftovers_remove(files, directory, name);
    }
    if (error == 0) {
        error = new_file(files, directory, name, bytes, length, made);
    }
    if (error != 0) {
        return error;
    }
    error =
        set_aside ? keep_damaged(files, directory, name) : keep_previous(files, directory, name);
    if (error == 0) {
        UNINTERRUPTED(error, files->rename(files->ctx, directory, made, name));
    }
    if (error != 0) {
        forget(files, directory, made);
        return error;
    }
    return state_file_sync(files, directory);
}

/* ---- the system ---- */

static int system_open(void *ctx, int directory, const char *name, int flags, mode_t mode, int *fd)
{
    (void)ctx;
    *fd = openat(directory, name, flags, mode);
    return *fd < 0 ? errno : 0;
}

static void system_close(void *ctx, int fd)
{
    (void)ctx;
    (void)close(fd);
}

static int system_stat(void *ctx, int fd, struct stat *st)
{
    (void)ctx;
    return fstat(fd, st) != 0 ? errno : 0;
}

static int system_chmod(void *ctx, int fd, mode_t mode)
{
    (void)ctx;
    return fchmod(fd, mode) != 0 ? errno : 0;
}

static int system_read(void *ctx, int fd, void *bytes, size_t length, size_t *done)
{
    ssize_t n = read(fd, bytes, length);

    (void)ctx;
    *done = n < 0 ? 0 : (size_t)n;
    return n < 0 ? errno : 0;
}

static int system_write(void *ctx, int fd, const void *bytes, size_t length, size_t *done)
{
    ssize_t n = write(fd, bytes, length);

    (void)ctx;
    *done = n < 0 ? 0 : (size_t)n;
    return n < 0 ? errno : 0;
}

static int system_sync_medium(void *ctx, int fd)
{
    (void)ctx;
#ifdef F_FULLFSYNC
    return fcntl(fd, F_FULLFSYNC, 0) == -1 ? errno : 0;
#else
    (void)fd;
    return ENOTSUP;
#endif
}

static int system_sync(void *ctx, int fd)
{
    (void)ctx;
    return fsync(fd) != 0 ? errno : 0;
}

static int system_link(void *ctx, int directory, const char *from, const char *to)
{
    (void)ctx;
    return linkat(directory, from, directory, to, 0) != 0 ? errno : 0;
}

static int system_rename(void *ctx, int directory, const char *from, const char *to)
{
    (void)ctx;
    return renameat(directory, from, directory, to) != 0 ? errno : 0;
}

static int system_unlink(void *ctx, int directory, const char *name)
{
    (void)ctx;
    return unlinkat(directory, name, 0) != 0 ? errno : 0;
}

static int system_list(void *ctx, int directory, bool (*callback)(void *arg, const char *name),
                       void *arg)
{
    /* A descriptor of its own: a duplicate would share the place in the directory. */
    int fd = openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *entries = fd < 0 ? NULL : fdopendir(fd);
    int error = 0;

    (void)ctx;
    if (entries == NULL) {
        error = errno;
        if (fd >= 0) {
            (void)close(fd);
        }
        return error;
    }
    for (;;) {
        const struct dirent *entry;

        errno = 0;
        entry = readdir(entries);
        if (entry == NULL) {
            error = errno;
            break;
        }
        if (!callback(arg, entry->d_name)) {
            break;
        }
    }
    (void)closedir(entries);
    return error;
}

static int system_random(void *ctx, void *bytes, size_t length)
{
    (void)ctx;
    return getentropy(bytes, length) != 0 ? errno : 0;
}

static void *system_allocate(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

const struct state_files state_files_system = {
    .ctx = NULL,
    .owner = STATE_FILE_OWNER,
    .open = system_open,
    .close = system_close,
    .stat = system_stat,
    .chmod = system_chmod,
    .read = system_read,
    .write = system_write,
    .sync_medium = system_sync_medium,
    .sync = system_sync,
    .link = system_link,
    .rename = system_rename,
    .unlink = system_unlink,
    .list = system_list,
    .random = system_random,
    .allocate = system_allocate,
};

/* ---- the exit status of the program ---- */

int state_exit_of_error(int error)
{
    switch (error) {
    case ENOENT:
        return STATE_EXIT_MISSING;
    case EPERM:
        return STATE_EXIT_REFUSED;
    case EFBIG:
        return STATE_EXIT_LARGE;
    default:
        return error >= 0 && error <= STATE_EXIT_ERROR_MAX ? error : EIO;
    }
}

int state_error_of_exit(int status)
{
    switch (status) {
    case STATE_EXIT_MISSING:
        return ENOENT;
    case STATE_EXIT_REFUSED:
        return EPERM;
    case STATE_EXIT_LARGE:
        return EFBIG;
    case ENOENT:
    case EPERM:
    case EFBIG:
        return EIO;
    default:
        return status >= 0 && status <= STATE_EXIT_ERROR_MAX ? status : EIO;
    }
}
