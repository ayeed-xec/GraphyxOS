/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/launchd_watch <uid>: says what the paths are that launchd asks for, and says
 * it again when they change (Docs/spec/launchd.md, "The watcher", ADR-423). launchd starts it
 * as root, with a socket as descriptor 3. It takes on the uid, with the groups of its account,
 * before it reads the first request, so it sees what the user may see and nothing else. It
 * ends when launchd closes the socket.
 *
 * What the kernel does (Kernel/xnu/bsd):
 * - O_EVTONLY opens for reading (FFLAGS in sys/fcntl.h), so it needs that right. It only does
 *   not count as a use of the file system, which can be unmounted (v_kusecount). For a
 *   directory O_SEARCH needs no more than the right to search.
 * - fifo_open counts the descriptor as a reader, so a writer would go on and write to nobody,
 *   and spec_open opens the device. O_NONBLOCK changes only that the first does not wait. So
 *   neither is opened: watch_paths.c looks at the type first.
 * - With O_NONBLOCK a file with a lease is an error and not a wait (vnode_breaklease).
 * - A mount and an unmount are a NOTE_WRITE of the directory above the mount point
 *   (vfs_notify_mount, dounmount).
 */

#include "watch_paths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SOCKET_FD 3
#define DESCRIPTORS_WANTED 10240u
#define EVENTS 64
#define ERROR_EXIT_MAX 125

static int kq = -1;

static void *memory_get(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *memory_grow(void *ctx, void *memory, size_t size)
{
    (void)ctx;
    return realloc(memory, size);
}

static void memory_put(void *ctx, void *memory)
{
    (void)ctx;
    free(memory);
}

static uint64_t clock_ms(void *ctx)
{
    (void)ctx;
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000;
}

static void clock_real(void *ctx, int64_t *seconds, uint32_t *nanoseconds)
{
    struct timespec now = {0, 0};

    (void)ctx;
    (void)clock_gettime(CLOCK_REALTIME, &now);
    *seconds = now.tv_sec;
    *nanoseconds = (uint32_t)now.tv_nsec;
}

static int result_of(int result, const struct stat *st, struct watch_file *file)
{
    if (result != 0) {
        return errno;
    }
    file->type = S_ISREG(st->st_mode)   ? WATCH_FILE_REGULAR
                 : S_ISDIR(st->st_mode) ? WATCH_FILE_DIRECTORY
                 : S_ISLNK(st->st_mode) ? WATCH_FILE_LINK
                                        : WATCH_FILE_OTHER;
    file->mode = st->st_mode;
    file->device = (uint64_t)st->st_dev;
    file->inode = st->st_ino;
    file->generation = st->st_gen;
    file->size = (uint64_t)st->st_size;
    file->modified_s = st->st_mtimespec.tv_sec;
    file->modified_ns = (uint32_t)st->st_mtimespec.tv_nsec;
    file->changed_s = st->st_ctimespec.tv_sec;
    file->changed_ns = (uint32_t)st->st_ctimespec.tv_nsec;
    return 0;
}

static int file_stat_at(void *ctx, int directory, const char *path, bool follow,
                        struct watch_file *file)
{
    struct stat st;

    (void)ctx;
    return result_of(
        fstatat(directory >= 0 ? directory : AT_FDCWD, path, &st, follow ? 0 : AT_SYMLINK_NOFOLLOW),
        &st, file);
}

static int file_stat_open(void *ctx, int fd, struct watch_file *file)
{
    struct stat st;

    (void)ctx;
    return result_of(fstat(fd, &st), &st, file);
}

static int file_read_link(void *ctx, int directory, const char *name, char *to, size_t cap,
                          size_t *length)
{
    ssize_t n = readlinkat(directory, name, to, cap);

    (void)ctx;
    if (n < 0) {
        return errno;
    }
    *length = (size_t)n;
    return 0;
}

static int file_open(void *ctx, int directory, const char *path, enum watch_file_type type,
                     bool follow, int *fd)
{
    const int flags = O_EVTONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW);

    (void)ctx;
    if (directory < 0) {
        directory = AT_FDCWD;
    }
    if (type != WATCH_FILE_DIRECTORY) {
        *fd = openat(directory, path, flags);
    }
    else {
        *fd = openat(directory, path, flags | O_DIRECTORY);
        if (*fd < 0 && errno == EACCES) {
            *fd = openat(directory, path, flags | O_SEARCH);
        }
    }
    return *fd < 0 ? errno : 0;
}

static void file_close(void *ctx, int fd)
{
    (void)ctx;
    (void)close(fd);
}

static int file_arm(void *ctx, int fd)
{
    struct kevent change;

    (void)ctx;
    /* One event and no more until the next look: a file that is written all the time does not
     * wake the program all the time. */
    EV_SET(&change, fd, EVFILT_VNODE, EV_ADD | EV_ONESHOT,
           NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_LINK | NOTE_RENAME |
               NOTE_REVOKE,
           0, NULL);
    return kevent(kq, &change, 1, NULL, 0, NULL) != 0 ? errno : 0;
}

static bool file_remote(void *ctx, int fd)
{
    struct statfs fs;

    (void)ctx;
    return fstatfs(fd, &fs) == 0 && (fs.f_flags & MNT_LOCAL) == 0;
}

static int file_read(void *ctx, int fd, unsigned char *bytes, size_t cap, size_t *length)
{
    (void)ctx;
    *length = 0;
    while (*length < cap) {
        ssize_t n = pread(fd, bytes + *length, cap - *length, (off_t)*length);

        if (n == 0) {
            break;
        }
        if (n > 0) {
            *length += (size_t)n;
        }
        else if (errno != EINTR) {
            return errno;
        }
    }
    return 0;
}

static int file_list(void *ctx, int fd, size_t max, void (*each)(void *arg, const char *name),
                     void *arg)
{
    /* The stream closes its descriptor. The offset is the same, and nobody else needs it. */
    int copy = dup(fd);
    const struct dirent *entry;
    DIR *directory;
    int error;

    (void)ctx;
    if (copy < 0) {
        return errno;
    }
    directory = lseek(copy, 0, SEEK_SET) == 0 ? fdopendir(copy) : NULL;
    if (directory == NULL) {
        error = errno;
        (void)close(copy);
        return error;
    }
    errno = 0;
    while (max != 0 && (entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
            each(arg, entry->d_name);
            max--;
        }
        errno = 0;
    }
    error = errno;
    (void)closedir(directory);
    return error;
}

/* May wait: launchd always reads. */
static int say(void *ctx, const unsigned char *bytes, size_t length)
{
    (void)ctx;
    while (length != 0) {
        ssize_t n = write(SOCKET_FD, bytes, length);

        if (n >= 0) {
            bytes += n;
            length -= (size_t)n;
        }
        else if (errno != EINTR) {
            return errno;
        }
    }
    return 0;
}

static bool uid_parse(const char *text, uid_t *uid)
{
    uint64_t value = 0;

    if (*text == '\0' || (text[0] == '0' && text[1] != '\0')) {
        return false;
    }
    for (; *text >= '0' && *text <= '9'; text++) {
        value = value * 10 + (uint64_t)(*text - '0');
        /* The last uid means "no user". */
        if (value >= UINT32_MAX) {
            return false;
        }
    }
    *uid = (uid_t)value;
    return *text == '\0';
}

/* For good. An uid without an account gets no group that it could gain something by. */
static int become(uid_t uid)
{
    const struct passwd *account;
    gid_t gid;

    if (getuid() == uid && geteuid() == uid) {
        return 0; /* root, as launchd is */
    }
    errno = 0;
    account = getpwuid(uid);
    if (account == NULL) {
        return errno != 0 ? errno : ENOENT;
    }
    gid = account->pw_gid;
    if (setgid(gid) != 0 || initgroups(account->pw_name, gid) != 0 || setuid(uid) != 0) {
        return errno;
    }
    endpwent();
    if (getuid() != uid || geteuid() != uid || getgid() != gid || getegid() != gid ||
        setuid(0) == 0) {
        return EPERM;
    }
    return 0;
}

/* Returns how many descriptors the process may have. */
static size_t descriptors_raise(void)
{
    struct rlimit limit;

    if (getrlimit(RLIMIT_NOFILE, &limit) != 0) {
        return 256;
    }
    if (limit.rlim_cur < DESCRIPTORS_WANTED) {
        const rlim_t before = limit.rlim_cur;

        limit.rlim_cur = limit.rlim_max < DESCRIPTORS_WANTED ? limit.rlim_max : DESCRIPTORS_WANTED;
        if (setrlimit(RLIMIT_NOFILE, &limit) != 0) {
            limit.rlim_cur = before;
        }
    }
    /* The kernel may have a lower limit of its own; then open says so. */
    return limit.rlim_cur < DESCRIPTORS_WANTED ? (size_t)limit.rlim_cur : DESCRIPTORS_WANTED;
}

/* Until launchd closes its end (0), or an error. */
static int serve(struct watch_paths *all)
{
    for (;;) {
        struct kevent events[EVENTS];
        struct timespec wait;
        int wait_ms = 0;
        int error = watch_paths_turn(all, &wait_ms);
        bool readable = false;
        int n;

        if (error != 0) {
            return error;
        }
        wait.tv_sec = wait_ms / 1000;
        wait.tv_nsec = (long)(wait_ms % 1000) * 1000000;
        /* All that are there: what the last looks found is said after that. */
        do {
            n = kevent(kq, NULL, 0, events, EVENTS, wait_ms < 0 ? NULL : &wait);
            if (n < 0 && errno != EINTR) {
                return errno;
            }
            for (int i = 0; i < n; i++) {
                if (events[i].filter == EVFILT_READ) {
                    readable = true;
                }
                else {
                    watch_paths_event(all, (int)events[i].ident);
                }
            }
            wait_ms = 0;
            wait.tv_sec = 0;
            wait.tv_nsec = 0;
        } while (n == EVENTS);
        if (readable) {
            unsigned char bytes[8192];
            ssize_t length = read(SOCKET_FD, bytes, sizeof(bytes));

            if (length == 0) {
                return 0;
            }
            if (length > 0) {
                error = watch_paths_take(all, bytes, (size_t)length);
            }
            else if (errno != EINTR && errno != EAGAIN) {
                error = errno;
            }
            if (error != 0) {
                return error;
            }
        }
    }
}

int main(int argc, char **argv)
{
    static const struct watch_ops ops = {
        .mem = {NULL, memory_get, memory_grow, memory_put},
        .clock_ms = clock_ms,
        .clock_real = clock_real,
        .stat_at = file_stat_at,
        .stat_open = file_stat_open,
        .read_link = file_read_link,
        .open = file_open,
        .close = file_close,
        .arm = file_arm,
        .remote = file_remote,
        .read = file_read,
        .list = file_list,
        .say = say,
    };
    struct watch_paths *all;
    struct kevent change;
    uid_t uid = 0;
    size_t descriptors;
    int flags;
    int error;

    if (argc != 2 || !uid_parse(argv[1], &uid)) {
        return EINVAL;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    descriptors = descriptors_raise();
    error = chdir("/") == 0 ? become(uid) : errno;
    flags = fcntl(SOCKET_FD, F_GETFL);
    if (error == 0 && (flags < 0 || fcntl(SOCKET_FD, F_SETFL, flags & ~O_NONBLOCK) != 0)) {
        error = errno;
    }
    if (error == 0) {
        kq = kqueue();
        EV_SET(&change, SOCKET_FD, EVFILT_READ, EV_ADD, 0, 0, NULL);
        if (kq < 0 || kevent(kq, &change, 1, NULL, 0, NULL) != 0) {
            error = errno;
        }
    }
    if (error == 0) {
        all = watch_paths_make(&ops, descriptors);
        error = all != NULL ? serve(all) : ENOMEM;
        if (all != NULL) {
            watch_paths_free(all);
        }
    }
    return error < 0 || error > ERROR_EXIT_MAX ? EIO : error;
}
