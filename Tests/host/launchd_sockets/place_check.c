/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What somebody else does between two steps of launchd_sockets: the steps are called one by
 * one, and the tests are the somebody.
 */

#define main launchd_sockets_main
#include "launchd_sockets.c"
#undef main

#include "check.h"

static void put_file(int directory, const char *name)
{
    int fd = openat(directory, name, O_CREAT | O_EXCL | O_WRONLY, 0600);

    CHECK_INT(write(fd, "text", 4), 4);
    (void)close(fd);
}

static size_t size_of(int directory, const char *name)
{
    struct stat st;

    return fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? (size_t)st.st_size : 999;
}

void run_place_tests(const char *base)
{
    const struct socket_entry entry = {.type = SOCKET_STREAM, .family = SOCKET_UNIX};
    struct made made = {-1, 0, 0};
    char path[SOCKET_PATH_MAX];
    char moved[SOCKET_PATH_MAX];
    const char *name;
    struct stat st;
    int old = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int directory;

    (void)snprintf(path, sizeof(path), "%s/place", base);
    CHECK_INT(mkdir(path, 0755), 0);
    (void)snprintf(path, sizeof(path), "%s/place/socket", base);
    CHECK_INT(enter_parent(path, &directory, &name), 0);
    CHECK(strcmp(name, "socket") == 0);

    /* The name was free, then it is not. */
    CHECK_INT(remove_old(directory, name, &entry), 0);
    put_file(directory, name);
    CHECK_INT(make_here(directory, name, &entry, &made), EADDRINUSE);
    CHECK_INT(size_of(directory, name), 4);
    close_fd(made.fd);
    made.fd = -1;
    CHECK_INT(make_apart(directory, name, &entry, &made), EADDRINUSE);
    CHECK_INT(size_of(directory, name), 4);
    close_fd(made.fd);
    made.fd = -1;

    /* Somebody's socket is left alone, also with a full queue, and hears nothing of the question.
     */
    for (int queue = 0; queue < 2; queue++) {
        struct sockaddr_un address;
        socklen_t length = unix_address("live", &address);
        int live = socket(AF_UNIX, SOCK_STREAM, 0);
        int calls[4];

        CHECK(bind(live, (struct sockaddr *)&address, length) == 0 && listen(live, 0) == 0);
        CHECK_INT(set_blocking(live, false), 0);
        for (int i = 0; i < 4; i++) {
            calls[i] = socket(AF_UNIX, SOCK_STREAM, 0);
            CHECK_INT(set_blocking(calls[i], false), 0);
            if (queue == 1) {
                (void)connect(calls[i], (struct sockaddr *)&address, length);
            }
        }
        CHECK_INT(remove_old(directory, "live", &entry), EADDRINUSE);
        if (queue == 0) {
            CHECK(accept(live, NULL, NULL) < 0 && errno == EAGAIN);
        }
        for (int i = 0; i < 4; i++) {
            (void)close(calls[i]);
        }
        (void)close(live);
        /* Now nobody has it. */
        CHECK_INT(remove_old(directory, "live", &entry), 0);
        CHECK_INT(size_of(directory, "live"), 999);
    }

    /* A link that comes there leads nowhere else. */
    CHECK_INT(symlinkat("elsewhere", directory, "link"), 0);
    CHECK_INT(make_here(directory, "link", &entry, &made), EADDRINUSE);
    CHECK_INT(size_of(directory, "elsewhere"), 999);
    close_fd(made.fd);
    made.fd = -1;

    /* The directory gets another name, and a link has the old one: the socket stays in it. */
    (void)snprintf(path, sizeof(path), "%s/place", base);
    (void)snprintf(moved, sizeof(moved), "%s/moved", base);
    CHECK_INT(rename(path, moved), 0);
    CHECK_INT(symlink("/", path), 0);
    CHECK_INT(make_here(directory, "socket2", &entry, &made), 0);
    CHECK(fstatat(directory, "socket2", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISSOCK(st.st_mode));
    CHECK(made.inode == (uint64_t)st.st_ino);
    close_fd(made.fd);
    (void)close(directory);

    CHECK_INT(fchdir(old), 0);
    (void)close(old);
    (void)umask(022);
}
