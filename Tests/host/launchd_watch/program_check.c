/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd_watch as a process on real files, with linux/kqueue.c in the place of kqueue. It has
 * real time, so this looks only at what the system calls do; watch_paths.c is tested without.
 */

#include "check.h"
#include "watch_paths.h"
#include "watch_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATIENCE_MS 20000
#define NOBODY 65534

static const char *program_path;
static char directory[512];
static int channel;
static pid_t child;

static const char *in(const char *name)
{
    static char path[2][600];
    static int turn;

    turn = 1 - turn;
    snprintf(path[turn], sizeof(path[turn]), "%s/%s", directory, name);
    return path[turn];
}

static void start(const char *uid)
{
    int ends[2];

    CHECK_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, ends), 0);
    child = fork();
    if (child == 0) {
        /* The end of launchd first: it may have the number 3. */
        int mine = fcntl(ends[1], F_DUPFD, 10);

        (void)close(ends[0]);
        (void)close(ends[1]);
        if (dup2(mine, 3) != 3 || close(mine) != 0) {
            _exit(100);
        }
        execl(program_path, "launchd_watch", uid, (char *)NULL);
        _exit(101);
    }
    (void)close(ends[1]);
    channel = ends[0];
}

static int ended(void)
{
    int status = -1;

    (void)close(channel);
    (void)alarm(PATIENCE_MS / 1000);
    CHECK_INT(waitpid(child, &status, 0), child);
    (void)alarm(0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void ask(uint32_t id, enum watch_kind kind, const char *path)
{
    unsigned char message[WATCH_WIRE_REQUEST_MAX];
    size_t size = WATCH_WIRE_HEADER + 4 + strlen(path);

    watch_wire_header(message, (uint32_t)size, WATCH_WIRE_WATCH, id);
    watch_wire_put(message + WATCH_WIRE_HEADER, kind);
    memcpy(message + WATCH_WIRE_HEADER + 4, path, strlen(path));
    CHECK_INT(write(channel, message, size), size);
}

static bool receive(void *to, size_t length)
{
    size_t have = 0;

    while (have < length) {
        struct pollfd poll_for = {channel, POLLIN, 0};
        ssize_t n;

        if (poll(&poll_for, 1, PATIENCE_MS) <= 0) {
            return false;
        }
        n = read(channel, (char *)to + have, length - have);
        if (n <= 0) {
            return false;
        }
        have += (size_t)n;
    }
    return true;
}

/* The next message; it has to be of the id. Returns the first byte of the stamp, or -1. */
static int hear(uint32_t id, char *content)
{
    static unsigned char message[WATCH_WIRE_STATE_BYTES + WATCH_WIRE_CONTENT_MAX + 1];
    size_t length;

    memset(message, 0, sizeof(message));
    if (!receive(message, 4)) {
        CHECK(!"the program says something");
        return -1;
    }
    length = watch_wire_get(message);
    CHECK(length >= WATCH_WIRE_STATE_BYTES - 4 && length < sizeof(message) - 4);
    CHECK(receive(message + 4, length));
    CHECK_INT(watch_wire_get(message + 8), id);
    if (content != NULL) {
        CHECK_INT(watch_wire_get(message + 4), WATCH_WIRE_CONTENT);
        strcpy(content, (const char *)message + WATCH_WIRE_STATE_BYTES);
    }
    return message[WATCH_WIRE_HEADER];
}

static void write_file(const char *name, const char *text)
{
    int fd = open(in(name), O_WRONLY | O_CREAT | O_TRUNC, 0644);

    CHECK(fd >= 0);
    CHECK_INT(write(fd, text, strlen(text)), strlen(text));
    CHECK_INT(close(fd), 0);
}

static void test_files(const char *uid)
{
    char content[100];
    char path[600];

    start(uid);
    snprintf(path, sizeof(path), "%s", in("one/two/file"));
    ask(1, WATCH_EXISTS, path);
    CHECK_INT(hear(1, NULL), 0);
    CHECK_INT(mkdir(in("one"), 0755), 0);
    CHECK_INT(mkdir(in("one/two"), 0755), 0);
    ask(2, WATCH_NOT_EMPTY, in("one/two"));
    CHECK_INT(hear(2, NULL), 0);
    write_file("new", "some text");
    CHECK_INT(rename(in("new"), in("one/two/file")), 0);
    /* Both say so, in any order. */
    {
        unsigned char message[2][WATCH_WIRE_STATE_BYTES];

        CHECK(receive(message, sizeof(message)));
        CHECK_INT(message[0][11] + message[1][11], 3);
        CHECK(message[0][12] == 1 && message[1][12] == 1);
    }
    CHECK_INT(symlink("one/two/../two/file", in("link")), 0);
    ask(3, WATCH_CONTENT, in("link"));
    (void)hear(3, content);
    CHECK(strcmp(content, "some text") == 0);
    write_file("other", "other text");
    CHECK_INT(symlink(in("other"), in("link.new")), 0);
    CHECK_INT(rename(in("link.new"), in("link")), 0);
    (void)hear(3, content);
    CHECK(strcmp(content, "other text") == 0);
    write_file("other", "x");
    /* The file may be seen empty. */
    do {
        (void)hear(3, content);
    } while (content[0] == '\0');
    CHECK(strcmp(content, "x") == 0);
    ask(4, WATCH_CHANGE, in("one/two"));
    CHECK(hear(4, NULL) != 0);
    CHECK_INT(unlink(in("one/two/file")), 0);
    for (int i = 0; i < 3; i++) {
        unsigned char message[WATCH_WIRE_STATE_BYTES];

        CHECK(receive(message, sizeof(message)));
        CHECK(message[11] == 4 ? message[12] != 0 : message[11] < 3 && message[12] == 0);
    }
    CHECK_INT(rmdir(in("one/two")), 0);
    CHECK_INT(hear(4, NULL), 0);
    CHECK_INT(ended(), 0);
}

static void test_fifo(const char *uid)
{
    CHECK_INT(mkfifo(in("fifo"), 0666), 0);
    start(uid);
    ask(1, WATCH_CHANGE, in("fifo"));
    CHECK(hear(1, NULL) != 0);
    ask(2, WATCH_EXISTS, "/dev/null");
    CHECK_INT(hear(2, NULL), 1);
    /* Nobody reads from it. */
    CHECK_INT(open(in("fifo"), O_WRONLY | O_NONBLOCK), -1);
    CHECK_INT(errno, ENXIO);
    CHECK_INT(ended(), 0);
}

/* Whether a user without rights comes to the files at all. */
static bool everybody_comes(void)
{
    char path[sizeof(directory)];
    struct stat st;

    snprintf(path, sizeof(path), "%s", directory);
    for (char *slash = strrchr(path, '/'); slash != NULL; slash = strrchr(path, '/')) {
        if (stat(path, &st) != 0 || (st.st_mode & S_IXOTH) == 0) {
            return false;
        }
        *slash = '\0';
    }
    return true;
}

static bool look_for_open(const char *path)
{
    for (int fd = 0; fd < 100; fd++) {
        char name[60];
        char file[600];
        ssize_t n;

        snprintf(name, sizeof(name), "/proc/%d/fd/%d", (int)child, fd);
        n = readlink(name, file, sizeof(file));
        if (n == (ssize_t)strlen(path) && memcmp(file, path, (size_t)n) == 0) {
            return true;
        }
    }
    return false;
}

/* Whether the program, which runs as nobody, has the file open, so that events come of it.
 * Root in a container may not look into a process of another user; nobody may. */
static bool has_open(const char *path)
{
    const struct passwd *nobody = getpwuid(NOBODY);
    int status = -1;
    pid_t looks;

    CHECK(nobody != NULL);
    looks = fork();
    if (looks == 0) {
        if (setgid(nobody->pw_gid) != 0 || setuid(NOBODY) != 0) {
            _exit(100);
        }
        _exit(look_for_open(path) ? 0 : 1);
    }
    CHECK_INT(waitpid(looks, &status, 0), looks);
    CHECK(status == 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 1));
    return status == 0;
}

/* As root: it took on the uid before it looked. */
static void test_rights(void)
{
    CHECK_INT(mkdir(in("secret"), 0700), 0);
    write_file("secret/file", "secret");
    CHECK_INT(mkdir(in("search"), 0711), 0);
    write_file("search/file", "open");
    start("65534");
    ask(1, WATCH_EXISTS, in("secret/file"));
    CHECK_INT(hear(1, NULL), 0);
    ask(2, WATCH_EXISTS, in("search/file"));
    CHECK_INT(hear(2, NULL), 1);
    CHECK(has_open(in("search")));
    ask(3, WATCH_NOT_EMPTY, in("search"));
    CHECK_INT(hear(3, NULL), 0);
    CHECK_INT(chmod(in("search"), 0755), 0);
    CHECK_INT(hear(3, NULL), 1);
    CHECK_INT(ended(), 0);
    start("0");
    ask(1, WATCH_EXISTS, in("secret/file"));
    CHECK_INT(hear(1, NULL), 1);
    CHECK_INT(ended(), 0);
}

void run_program_tests(const char *program, const char *parent)
{
    static const char *const wrong[] = {"", "x", "-1", "01", "4294967295", "99999999999", "1 "};
    char uid[20];

    program_path = program;
    snprintf(directory, sizeof(directory), "%s", parent);
    (void)signal(SIGPIPE, SIG_IGN);
    snprintf(uid, sizeof(uid), "%u", (unsigned)geteuid());
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        start(wrong[i]);
        CHECK_INT(ended(), EINVAL);
    }
    test_files(uid);
    test_fifo(uid);
    start(uid);
    CHECK_INT(write(channel, "\0\0\0\1aaaaaaaaa", 13), 13);
    CHECK_INT(ended(), EPROTO);
    if (geteuid() != 0) {
        printf("launchd_watch: PARTIAL SKIP rights: only root can take on another uid\n");
        return;
    }
    start("4200000000");
    CHECK_INT(ended(), ENOENT);
    if (!everybody_comes()) {
        printf("launchd_watch: PARTIAL SKIP rights: the directory is closed to other users\n");
        return;
    }
    test_rights();
}
