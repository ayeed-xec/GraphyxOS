/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd_sockets as a process, with real sockets and files in a directory of its own. The
 * tests are launchd.
 */

#include "check.h"
#include "sockets_wire.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define NOBODY 65534u

extern char **environ;

static const char *program;
static const char *base;

/* ---- talking to it ---- */

static pid_t start(uid_t uid, int *channel)
{
    char number[16];
    int ends[2];
    pid_t pid;

    CHECK_INT(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends), 0);
    snprintf(number, sizeof(number), "%u", (unsigned)uid);
    (void)fflush(stdout);
    pid = fork();
    if (pid == 0) {
        char *const argv[] = {(char *)(uintptr_t)program, number, NULL};

        const gid_t root_group = 0;

        /* It is not to go on with the mask and the groups of its parent. */
        if (geteuid() == 0 && setgroups(1, &root_group) != 0) {
            _exit(126);
        }
        (void)umask(0);
        if (dup2(ends[1], SOCKETS_DESCRIPTOR) == SOCKETS_DESCRIPTOR) {
            execve(program, argv, environ);
        }
        _exit(126);
    }
    (void)close(ends[1]);
    *channel = ends[0];
    return pid;
}

static int end_of(pid_t pid)
{
    int status = 0;

    CHECK_INT(waitpid(pid, &status, 0), pid);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
}

/* One answer and its descriptor or -1; false at the end. */
static bool answer_of(int channel, struct socket_answer *answer, int *fd)
{
    unsigned char bytes[SOCKETS_ANSWER_BYTES];
    union {
        struct cmsghdr header;
        char room[CMSG_SPACE(4 * sizeof(int))];
    } control;
    size_t got = 0;

    *fd = -1;
    while (got < sizeof(bytes)) {
        struct iovec part = {bytes + got, sizeof(bytes) - got};
        struct msghdr message = {.msg_iov = &part,
                                 .msg_iovlen = 1,
                                 .msg_control = &control,
                                 .msg_controllen = sizeof(control)};
        ssize_t n = recvmsg(channel, &message, MSG_CMSG_CLOEXEC);
        struct cmsghdr *header;

        if (n <= 0) {
            CHECK(got == 0);
            return false;
        }
        header = CMSG_FIRSTHDR(&message);
        if (header != NULL) {
            CHECK(*fd == -1 && header->cmsg_type == SCM_RIGHTS &&
                  header->cmsg_len == CMSG_LEN(sizeof(int)));
            memcpy(fd, CMSG_DATA(header), sizeof(*fd));
        }
        got += (size_t)n;
    }
    CHECK(socket_answer_decode(bytes, answer));
    return true;
}

/* Runs it for the entries. The descriptors are the caller's. */
static int run(uid_t uid, enum sockets_request_kind kind, const struct socket_entry *entries,
               size_t count, struct socket_answer *answers, int *fds)
{
    static unsigned char bytes[SOCKETS_REQUEST_MAX];
    size_t size = sockets_request_size(entries, count);
    struct socket_answer more;
    int channel;
    int status;
    int fd;
    pid_t pid = start(uid, &channel);

    CHECK(size != 0);
    sockets_request_encode(kind, entries, count, bytes);
    CHECK_INT(write(channel, bytes, size), size);
    for (size_t i = 0; kind == SOCKETS_MAKE && i < count; i++) {
        fds[i] = -1;
        memset(&answers[i], 0xff, sizeof(answers[i]));
        if (!answer_of(channel, &answers[i], &fds[i])) {
            break;
        }
        CHECK_INT(answers[i].id, entries[i].id);
        CHECK((answers[i].error == 0) == (fds[i] >= 0));
    }
    CHECK(!answer_of(channel, &more, &fd));
    status = end_of(pid);
    (void)close(channel);
    return status;
}

static struct socket_answer last;

/* One socket: the descriptor, or the negative error. */
static int make(uid_t uid, const struct socket_entry *entry)
{
    int fd;

    CHECK_INT(run(uid, SOCKETS_MAKE, entry, 1, &last, &fd), 0);
    return last.error != 0 ? -last.error : fd;
}

/* ---- what came of it ---- */

static int option(int fd, int level, int name)
{
    int value = -1;
    socklen_t size = sizeof(value);

    CHECK_INT(getsockopt(fd, level, name, &value, &size), 0);
    return value;
}

static int port_of(int fd)
{
    struct sockaddr_storage address;
    socklen_t size = sizeof(address);

    memset(&address, 0, sizeof(address));
    CHECK_INT(getsockname(fd, (struct sockaddr *)&address, &size), 0);
    return address.ss_family == AF_INET
               ? ntohs(((struct sockaddr_in *)(void *)&address)->sin_port)
               : ntohs(((struct sockaddr_in6 *)(void *)&address)->sin6_port);
}

/* 0 or the error of a connection to this machine. */
static int reach(int family, int port)
{
    struct sockaddr_in four = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    struct sockaddr_in6 six = {.sin6_family = AF_INET6, .sin6_port = htons((uint16_t)port)};
    int fd = socket(family, SOCK_STREAM, 0);
    int error = 0;

    four.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    six.sin6_addr = in6addr_loopback;
    if (fd < 0 || connect(fd, family == AF_INET ? (struct sockaddr *)&four : (void *)&six,
                          family == AF_INET ? sizeof(four) : sizeof(six)) != 0) {
        error = errno;
    }
    if (fd >= 0) {
        (void)close(fd);
    }
    return error;
}

static int connect_path(const char *path)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    int error;

    memcpy(address.sun_path, path, strlen(path) + 1);
    error = connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0 ? errno : 0;
    (void)close(fd);
    return error;
}

/* A socket at the path, as a crash of the machine leaves it when it is closed. */
static int old_socket(const char *path, bool listens)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    memcpy(address.sun_path, path, strlen(path) + 1);
    CHECK_INT(bind(fd, (struct sockaddr *)&address, sizeof(address)), 0);
    CHECK(!listens || listen(fd, 1) == 0);
    return fd;
}

/* How many names a directory has, to see that nothing is left behind. */
static size_t names_in(const char *directory)
{
    char command[256];
    char line[256];
    size_t count = 0;
    FILE *list;

    snprintf(command, sizeof(command), "ls -A '%s'", directory);
    list = popen(command, "r");
    while (list != NULL && fgets(line, sizeof(line), list) != NULL) {
        count++;
    }
    if (list != NULL) {
        (void)pclose(list);
    }
    return count;
}

static const char *new_directory(const char *name, uid_t owner, mode_t mode)
{
    static char paths[16][128];
    static size_t next;
    char *path = paths[next++ % 16];

    snprintf(path, 128, "%s/%s", base, name);
    CHECK_INT(mkdir(path, 0700), 0);
    CHECK_INT(chmod(path, mode), 0);
    if (geteuid() == 0) {
        CHECK_INT(chown(path, owner, (gid_t)owner), 0);
    }
    return path;
}

static struct socket_entry at_path(char *room, const char *directory, const char *name)
{
    struct socket_entry entry = {.id = 3, .type = SOCKET_STREAM, .family = SOCKET_UNIX};

    snprintf(room, SOCKET_PATH_MAX, "%s/%s", directory, name);
    entry.path = room;
    return entry;
}

/* ---- the tests ---- */

static bool has_six(void)
{
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    struct sockaddr_in6 address = {.sin6_family = AF_INET6, .sin6_addr = in6addr_loopback};
    bool has = fd >= 0 && bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0;

    if (fd >= 0) {
        (void)close(fd);
    }
    return has;
}

static void test_ports(void)
{
    uid_t uid = geteuid();
    struct socket_entry entry = {.id = 9, .type = SOCKET_STREAM, .family = SOCKET_IPV4};
    char number[8];
    int fd = make(uid, &entry);
    int other;

    CHECK(fd >= 0);
    CHECK_INT(option(fd, SOL_SOCKET, SO_ACCEPTCONN), 1);
    CHECK_INT(option(fd, SOL_SOCKET, SO_REUSEADDR), 1);
    CHECK_INT(option(fd, SOL_SOCKET, SO_TYPE), SOCK_STREAM);
    CHECK_INT(reach(AF_INET, port_of(fd)), 0);
    /* The same port again. */
    snprintf(number, sizeof(number), "%d", port_of(fd));
    entry.service = number;
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    entry.type = SOCKET_DATAGRAM;
    other = make(uid, &entry);
    CHECK(other >= 0 && option(other, SOL_SOCKET, SO_TYPE) == SOCK_DGRAM);
    CHECK_INT(port_of(other), port_of(fd));
    (void)close(other);
    (void)close(fd);
    entry.type = SOCKET_STREAM;
    entry.node = "127.0.0.1";
    fd = make(uid, &entry);
    CHECK(fd >= 0 && reach(AF_INET, port_of(fd)) == 0);

    /* The other end of it. */
    entry.connects = true;
    other = make(uid, &entry);
    CHECK(other >= 0 && (fcntl(other, F_GETFL) & O_NONBLOCK) == 0);
    CHECK(write(other, "x", 1) == 1);
    (void)close(other);
    (void)close(fd);
    CHECK_INT(make(uid, &entry), -ECONNREFUSED);
    entry.connects = false;
    entry.service = "no such service";
    CHECK(make(uid, &entry) < 0);
    entry.service = "0";
    entry.family = SOCKET_IPV6;
    CHECK(make(uid, &entry) < 0);
}

static void test_six(void)
{
    uid_t uid = geteuid();
    struct socket_entry entry = {.id = 9, .type = SOCKET_STREAM, .family = SOCKET_IPV6};
    char number[8];
    int four;
    int fd;

    if (!has_six()) {
        printf("launchd_sockets: PARTIAL SKIP ipv6: this machine has no IPv6\n");
        CHECK(make(uid, &entry) < 0);
        return;
    }
    fd = make(uid, &entry);
    CHECK(fd >= 0);
    CHECK_INT(option(fd, IPPROTO_IPV6, IPV6_V6ONLY), 1);
    CHECK_INT(reach(AF_INET6, port_of(fd)), 0);
    /* So the same port is free for IPv4. */
    snprintf(number, sizeof(number), "%d", port_of(fd));
    entry.service = number;
    entry.family = SOCKET_IPV4;
    four = make(uid, &entry);
    CHECK(four >= 0);
    (void)close(four);
    (void)close(fd);
    entry.service = NULL;
    entry.family = SOCKET_IPV4V6;
    fd = make(uid, &entry);
    CHECK(fd >= 0);
    CHECK_INT(option(fd, IPPROTO_IPV6, IPV6_V6ONLY), 0);
    CHECK_INT(reach(AF_INET6, port_of(fd)), 0);
    CHECK_INT(reach(AF_INET, port_of(fd)), 0);
    (void)close(fd);
}

static void test_path(void)
{
    uid_t uid = geteuid();
    const char *directory = new_directory("path", uid, 0755);
    char room[SOCKET_PATH_MAX];
    struct socket_entry entry = at_path(room, directory, "socket");
    struct stat st;
    int client;
    int fd = make(uid, &entry);

    CHECK(fd >= 0);
    CHECK_INT(lstat(room, &st), 0);
    CHECK(S_ISSOCK(st.st_mode) && (st.st_mode & 07777) == 0666 && st.st_uid == uid);
    CHECK(last.device == (uint64_t)st.st_dev && last.inode == (uint64_t)st.st_ino);
    CHECK_INT(connect_path(room), 0);
    CHECK_INT(names_in(directory), 1);
    /* Somebody listens there. */
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    CHECK_INT(connect_path(room), 0);

    entry.connects = true;
    client = make(uid, &entry);
    CHECK(client >= 0 && write(client, "x", 1) == 1);
    (void)close(client);
    entry.connects = false;
    (void)close(fd);

    /* Nobody does: it is an old one. */
    entry.mode_set = true;
    entry.mode = 0602;
    fd = make(uid, &entry);
    CHECK(fd >= 0 && lstat(room, &st) == 0 && (st.st_mode & 07777) == 0602);
    CHECK_INT(names_in(directory), 1);
    (void)close(fd);
    entry.type = SOCKET_DATAGRAM;
    fd = make(uid, &entry);
    CHECK(fd >= 0 && option(fd, SOL_SOCKET, SO_TYPE) == SOCK_DGRAM);
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    (void)close(fd);
}

/* What is no old socket of this user stays as it is. */
static void test_in_the_way(void)
{
    uid_t uid = geteuid();
    const char *directory = new_directory("way", uid, 0755);
    char room[SOCKET_PATH_MAX];
    char target[SOCKET_PATH_MAX];
    struct socket_entry entry = at_path(room, directory, "file");
    struct stat st;
    int fd = open(room, O_CREAT | O_WRONLY | O_EXCL, 0600);

    CHECK_INT(write(fd, "text", 4), 4);
    (void)close(fd);
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    CHECK(lstat(room, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 4);

    entry = at_path(room, directory, "directory");
    CHECK_INT(mkdir(room, 0700), 0);
    CHECK_INT(make(uid, &entry), -EADDRINUSE);

    /* A link to nothing, which bind(2) would follow on Darwin, and one to an old socket. */
    entry = at_path(room, directory, "link");
    snprintf(target, sizeof(target), "%s/target", directory);
    CHECK_INT(symlink(target, room), 0);
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    CHECK(lstat(target, &st) != 0 && lstat(room, &st) == 0 && S_ISLNK(st.st_mode));
    (void)close(old_socket(target, true));
    CHECK_INT(make(uid, &entry), -EADDRINUSE);
    CHECK_INT(lstat(target, &st), 0);

    /* One with a listener that accepts nothing at all. */
    entry = at_path(room, directory, "busy");
    fd = old_socket(room, true);
    for (int i = 0; i < 4; i++) {
        CHECK(make(uid, &entry) == -EADDRINUSE);
    }
    (void)close(fd);
    CHECK_INT(names_in(directory), 5);

    entry = at_path(room, directory, "missing/socket");
    CHECK_INT(make(uid, &entry), -ENOENT);
    entry = at_path(room, directory, "file/socket");
    CHECK_INT(make(uid, &entry), -ENOTDIR);
}

static void test_long_path(void)
{
    uid_t uid = geteuid();
    char room[SOCKET_PATH_MAX + 1];
    const char *directory = new_directory("long", uid, 0755);
    struct socket_entry entry = at_path(room, directory, "");
    size_t length = strlen(directory) + 1;
    int fd;

    memset(room + length, 'a', sizeof(room) - length);
    room[103] = '\0';
    fd = make(uid, &entry);
    CHECK(fd >= 0 && connect_path(room) == 0);
    (void)close(fd);
    room[103] = 'a';
    room[104] = '\0';
    CHECK_INT(sockets_request_size(&entry, 1), 0);
}

static void test_remove(void)
{
    uid_t uid = geteuid();
    const char *directory = new_directory("remove", uid, 0755);
    char rooms[3][SOCKET_PATH_MAX];
    struct socket_entry entries[3];
    struct stat st;
    int fds[3];

    for (int i = 0; i < 3; i++) {
        char name[2] = {(char)('a' + i), '\0'};

        entries[i] = at_path(rooms[i], directory, name);
        fds[i] = make(uid, &entries[i]);
        CHECK(fds[i] >= 0);
        entries[i].device = last.device;
        entries[i].inode = last.inode;
    }
    /* Another socket has the name now. */
    entries[1].inode++;
    CHECK_INT(unlink(rooms[2]), 0);
    CHECK_INT(run(uid, SOCKETS_REMOVE, entries, 3, NULL, NULL), ENOENT);
    CHECK(lstat(rooms[0], &st) != 0 && lstat(rooms[1], &st) == 0);
    entries[1].inode--;
    entries[1].device++;
    CHECK_INT(run(uid, SOCKETS_REMOVE, &entries[1], 1, NULL, NULL), 0);
    CHECK_INT(lstat(rooms[1], &st), 0);
    /* A file, even with the right numbers. */
    CHECK_INT(unlink(rooms[1]), 0);
    (void)close(open(rooms[1], O_CREAT | O_WRONLY | O_EXCL, 0600));
    CHECK_INT(lstat(rooms[1], &st), 0);
    entries[1].device = (uint64_t)st.st_dev;
    entries[1].inode = (uint64_t)st.st_ino;
    CHECK_INT(run(uid, SOCKETS_REMOVE, &entries[1], 1, NULL, NULL), 0);
    CHECK_INT(lstat(rooms[1], &st), 0);
    for (int i = 0; i < 3; i++) {
        (void)close(fds[i]);
    }
}

/* One that fails does not end the others. */
static void test_many(void)
{
    uid_t uid = geteuid();
    static struct socket_entry entries[JOB_SOCKETS_MAX];
    static struct socket_answer answers[JOB_SOCKETS_MAX];
    int fds[JOB_SOCKETS_MAX];

    for (uint32_t i = 0; i < JOB_SOCKETS_MAX; i++) {
        entries[i] =
            (struct socket_entry){.id = 100 + i, .type = SOCKET_STREAM, .family = SOCKET_IPV4};
    }
    entries[5].service = "no such service";
    CHECK_INT(run(uid, SOCKETS_MAKE, entries, JOB_SOCKETS_MAX, answers, fds), 0);
    for (int i = 0; i < (int)JOB_SOCKETS_MAX; i++) {
        CHECK((answers[i].error == 0) == (i != 5));
        if (fds[i] >= 0) {
            CHECK(port_of(fds[i]) != 0);
            (void)close(fds[i]);
        }
    }
}

/* The other account: only root can ask for it. */
static void test_account(void)
{
    char room[SOCKET_PATH_MAX];
    struct socket_entry entry;
    const char *open_to_all;
    const char *theirs;
    const char *mine;
    struct stat st;
    int fd;

    if (geteuid() != 0) {
        printf("launchd_sockets: PARTIAL SKIP accounts: other owners need root (SUITE_SUDO=1)\n");
        return;
    }
    theirs = new_directory("theirs", NOBODY, 0755);
    mine = new_directory("mine", 0, 0755);
    open_to_all = new_directory("all", 0, 01777);
    entry = at_path(room, theirs, "socket");
    fd = make(NOBODY, &entry);
    CHECK(fd >= 0 && lstat(room, &st) == 0 && st.st_uid == NOBODY);
    (void)close(fd);
    entry = at_path(room, mine, "socket");
    CHECK_INT(make(NOBODY, &entry), -EACCES);
    CHECK_INT(names_in(mine), 0);
    /* A directory that may be entered, not read. */
    CHECK_INT(chmod(theirs, 0300), 0);
    entry = at_path(room, theirs, "hidden");
    fd = make(NOBODY, &entry);
    CHECK(fd >= 0);
    (void)close(fd);
    CHECK_INT(chmod(theirs, 0755), 0);

    /* Old sockets of somebody else. Root could remove them, but they are none of a job. */
    entry = at_path(room, open_to_all, "of root");
    (void)close(old_socket(room, true));
    CHECK_INT(make(NOBODY, &entry), -EADDRINUSE);
    entry = at_path(room, open_to_all, "of nobody");
    (void)close(old_socket(room, true));
    CHECK_INT(chown(room, NOBODY, NOBODY), 0);
    CHECK_INT(make(0, &entry), -EADDRINUSE);
    CHECK_INT(lstat(room, &st), 0);
    /* The one that the job itself gave to them is. */
    entry.owner_set = true;
    entry.owner = NOBODY;
    entry.group_set = true;
    entry.group = 7;
    entry.mode_set = true;
    entry.mode = 0660;
    fd = make(0, &entry);
    CHECK(fd >= 0 && lstat(room, &st) == 0);
    CHECK(st.st_uid == NOBODY && st.st_gid == 7 && (st.st_mode & 07777) == 0660);
    CHECK(last.inode == (uint64_t)st.st_ino && connect_path(room) == 0);
    CHECK_INT(names_in(open_to_all), 2);
    CHECK_INT(make(0, &entry), -EADDRINUSE);
    CHECK_INT(names_in(open_to_all), 2);
    (void)close(fd);

    /* A user cannot give a socket away, whatever the request says. */
    entry = at_path(room, theirs, "given");
    entry.owner_set = true;
    entry.owner = 0;
    CHECK_INT(make(NOBODY, &entry), -EPERM);
    CHECK_INT(names_in(theirs), 2);

    /* The groups are those of the account: root's do not open this. */
    entry = at_path(room, new_directory("group", 0, 0770), "socket");
    CHECK_INT(make(NOBODY, &entry), -EACCES);
}

/* What is no request makes nothing. */
static void test_bad_requests(void)
{
    static const char noise[] = "this is not a request, and long enough for a header";
    unsigned char bytes[SOCKETS_REQUEST_MAX];
    const struct socket_entry entry = {.type = SOCKET_STREAM, .family = SOCKET_IPV4};
    size_t size = sockets_request_size(&entry, 1);
    struct socket_answer answer;
    uid_t uid = geteuid();
    uint64_t seed = 5;
    int channel;
    int fd;
    pid_t pid;

    pid = start(uid, &channel);
    CHECK_INT(write(channel, noise, sizeof(noise)), sizeof(noise));
    CHECK_INT(end_of(pid), EPROTO);
    (void)close(channel);
    sockets_request_encode(SOCKETS_MAKE, &entry, 1, bytes);
    for (size_t length = 0; length < size; length += 5) {
        pid = start(uid, &channel);
        CHECK_INT(write(channel, bytes, length), length);
        CHECK_INT(shutdown(channel, SHUT_WR), 0);
        CHECK(!answer_of(channel, &answer, &fd));
        CHECK_INT(end_of(pid), EPIPE);
        (void)close(channel);
    }
    for (int round = 0; round < 60; round++) {
        unsigned char bad[SOCKETS_REQUEST_MAX];
        int status;

        memcpy(bad, bytes, size);
        bad[next_random(&seed) % size] ^= (unsigned char)(1u << next_random(&seed) % 8);
        pid = start(uid, &channel);
        CHECK_INT(write(channel, bad, size), size);
        CHECK_INT(shutdown(channel, SHUT_WR), 0);
        if (answer_of(channel, &answer, &fd) && fd >= 0) {
            (void)close(fd);
        }
        status = end_of(pid);
        CHECK(status == 0 || status == EPROTO || status == EPIPE);
        (void)close(channel);
    }
}

/* launchd goes away before the answer: the path goes, too. */
static void test_nobody_listens(void)
{
    uid_t uid = geteuid();
    const char *directory = new_directory("gone", uid, 0755);
    char room[SOCKET_PATH_MAX];
    struct socket_entry entry = at_path(room, directory, "socket");
    unsigned char bytes[SOCKETS_REQUEST_MAX];
    size_t size = sockets_request_size(&entry, 1);
    int channel;
    pid_t pid = start(uid, &channel);

    sockets_request_encode(SOCKETS_MAKE, &entry, 1, bytes);
    CHECK_INT(write(channel, bytes, size), size);
    (void)close(channel);
    CHECK(end_of(pid) != 0);
    CHECK_INT(names_in(directory), 0);
}

static void test_arguments(void)
{
    static const char *const bad[] = {"", "x", "-1", "1x", " 1", "4294967295", "99999999999999999"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        pid_t pid = fork();

        if (pid == 0) {
            execl(program, program, bad[i], (char *)NULL);
            _exit(126);
        }
        CHECK_INT(end_of(pid), EINVAL);
    }
}

void run_program_tests(const char *path, const char *directory)
{
    program = path;
    base = directory;
    (void)umask(022);
    CHECK_INT(chmod(directory, 0755), 0);
    test_ports();
    test_six();
    test_path();
    test_in_the_way();
    test_long_path();
    test_remove();
    test_many();
    test_account();
    test_bad_requests();
    test_nobody_listens();
    test_arguments();
}
