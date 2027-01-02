/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/launchd_sockets: makes the sockets of one job, or removes their paths, so
 * that launchd waits for no name server and no disk (Docs/spec/launchd.md, "Sockets",
 * ADR-424). launchd starts it as root:
 *
 *   launchd_sockets <uid>
 *
 * It takes on the account of the uid before it reads its request (sockets_wire.h) from
 * descriptor 3, and answers there. It has no deadline of its own but the one for a
 * connection; launchd ends it. The exit status is 0 when the request was dealt with, else
 * an errno value.
 *
 * A socket with a path is made under a name that nobody can guess, gets its owner, its mode
 * and its queue there and only then its real name. So nobody can put a link in its way,
 * which bind(2) would follow, and nobody meets it before the rights are right. When it gets
 * an owner that happens in a directory which only root can enter: chown(2) knows no
 * descriptor of a socket, and in a directory of the user the name could be a hard link to
 * a file of the system by then.
 */

#include "sockets_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#define BACKLOG 128
#define CONNECT_MS 10000
#define DEFAULT_MODE 0666u
#define PRIVATE_NAME "socket"
#define NAME_TRIES 8

#ifndef AI_NUMERICSERV
#define AI_NUMERICSERV 0
#endif
/* The right to search a directory is enough to use it. */
#if defined(O_SEARCH)
#define OPEN_SEARCH O_SEARCH
#elif defined(O_PATH)
#define OPEN_SEARCH O_PATH
#else
#define OPEN_SEARCH O_RDONLY
#endif

/* A socket that was made, and where. */
struct made {
    int fd;
    uint64_t device;
    uint64_t inode;
};

static void close_fd(int fd)
{
    if (fd >= 0) {
        (void)close(fd);
    }
}

/* ---- the account ---- */

static bool parse_uid(const char *text, uid_t *uid)
{
    uint64_t value = 0;
    size_t digits = 0;

    for (; text[digits] >= '0' && text[digits] <= '9'; digits++) {
        value = value * 10 + (uint64_t)(text[digits] - '0');
        /* The last uid means "no user". */
        if (value >= UINT32_MAX) {
            return false;
        }
    }
    *uid = (uid_t)value;
    return digits != 0 && text[digits] == '\0';
}

/* For good: from here on nothing is done with other rights. */
static int become(uid_t uid)
{
    const struct passwd *account;
    char *name;
    gid_t gid;
    int error = 0;

    if (uid == geteuid()) {
        return 0;
    }
    errno = 0;
    account = getpwuid(uid);
    if (account == NULL) {
        return errno != 0 ? errno : ENOENT;
    }
    /* The library may use the storage of the account again. */
    name = strdup(account->pw_name);
    gid = account->pw_gid;
    if (name == NULL) {
        return ENOMEM;
    }
    if (setgid(gid) != 0 || initgroups(name, gid) != 0 || setuid(uid) != 0) {
        error = errno;
    }
    else if (getuid() != uid || geteuid() != uid || getgid() != gid || getegid() != gid ||
             setuid(0) == 0) {
        error = EPERM;
    }
    free(name);
    return error;
}

/* ---- sockets ---- */

static int type_of(enum socket_type type)
{
    return type == SOCKET_STREAM     ? SOCK_STREAM
           : type == SOCKET_DATAGRAM ? SOCK_DGRAM
                                     : SOCK_SEQPACKET;
}

static int open_socket(int family, const struct socket_entry *entry, int *fd)
{
    int error = 0;

    *fd = socket(family, type_of(entry->type), entry->protocol);
    if (*fd < 0) {
        return errno;
    }
    if (fcntl(*fd, F_SETFD, FD_CLOEXEC) != 0) {
        error = errno;
        (void)close(*fd);
        *fd = -1;
    }
    return error;
}

static int set_blocking(int fd, bool blocking)
{
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags < 0 || fcntl(fd, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) != 0) {
        return errno;
    }
    return 0;
}

static int listen_on(int fd, enum socket_type type)
{
    return type != SOCKET_DATAGRAM && listen(fd, BACKLOG) != 0 ? errno : 0;
}

/* A host that does not answer leaves time for the other sockets. The job gets one that blocks. */
static int connect_to(int fd, const struct sockaddr *address, socklen_t length)
{
    int error = set_blocking(fd, false);

    if (error != 0) {
        return error;
    }
    if (connect(fd, address, length) != 0) {
        struct pollfd ready = {fd, POLLOUT, 0};
        socklen_t size = sizeof(error);
        int count;

        if (errno != EINPROGRESS) {
            return errno;
        }
        do {
            count = poll(&ready, 1, CONNECT_MS);
        } while (count < 0 && errno == EINTR);
        if (count == 0) {
            return ETIMEDOUT;
        }
        if (count < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0) {
            return errno;
        }
        if (error != 0) {
            return error;
        }
    }
    return set_blocking(fd, true);
}

/* ---- paths ---- */

static socklen_t unix_address(const char *path, struct sockaddr_un *address)
{
    size_t length = strlen(path);

    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    memcpy(address->sun_path, path, length + 1);
#ifdef __APPLE__
    address->sun_len = (unsigned char)(offsetof(struct sockaddr_un, sun_path) + length + 1);
#endif
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + length + 1);
}

/* The directory of the path, which becomes the current one, and the name in it. */
static int enter_parent(const char *path, int *directory, const char **name)
{
    char parent[SOCKET_PATH_MAX];
    size_t length = (size_t)(strrchr(path, '/') - path);

    *name = path + length + 1;
    memcpy(parent, path, length == 0 ? 1 : length);
    parent[length == 0 ? 1 : length] = '\0';
    *directory = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (*directory < 0 && errno == EACCES) {
        *directory = open(parent, OPEN_SEARCH | O_DIRECTORY | O_CLOEXEC);
    }
    if (*directory < 0) {
        return errno;
    }
    if (fchdir(*directory) != 0) {
        int error = errno;

        (void)close(*directory);
        *directory = -1;
        return error;
    }
    return 0;
}

/*
 * Makes room for the name, when there is a socket that nobody has open: what a crash of the
 * machine leaves. Anything else belongs to somebody.
 *
 * ECONNREFUSED alone does not say that nobody has it: xnu gives it for a full queue, too. So
 * the question is asked with a datagram socket. A stream socket that somebody has answers
 * EPROTOTYPE, before its queue is looked at, and never sees a connection.
 */
static int remove_old(int directory, const char *name, const struct socket_entry *entry)
{
    struct sockaddr_un address;
    struct stat st;
    socklen_t length;
    int error;
    int fd;

    if (fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        return errno == ENOENT ? 0 : errno;
    }
    if (!S_ISSOCK(st.st_mode) ||
        (st.st_uid != geteuid() && !(entry->owner_set && st.st_uid == entry->owner))) {
        return EADDRINUSE;
    }
    fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) {
        return errno;
    }
    length = unix_address(name, &address);
    error = set_blocking(fd, false);
    if (error == 0) {
        error = connect(fd, (const struct sockaddr *)&address, length) != 0 ? errno : 0;
    }
    (void)close(fd);
    if (error != ECONNREFUSED) {
        return EADDRINUSE;
    }
    return unlinkat(directory, name, 0) != 0 && errno != ENOENT ? errno : 0;
}

#if defined(__linux__) && !defined(RENAME_NOREPLACE)
#define RENAME_NOREPLACE 1
int renameat2(int from, const char *old_name, int to, const char *new_name, unsigned flags);
#endif

/* Gives it the name, unless that is taken. */
static int rename_free(int from, const char *old_name, int to, const char *new_name)
{
    struct stat st;

#ifdef __linux__
    if (renameat2(from, old_name, to, new_name, RENAME_NOREPLACE) == 0) {
        return 0;
    }
#else
    if (renameatx_np(from, old_name, to, new_name, RENAME_EXCL) == 0) {
        return 0;
    }
#endif
    if (errno == EEXIST) {
        return EADDRINUSE;
    }
    if (errno != ENOTSUP && errno != EINVAL) {
        return errno;
    }
    /* A file system without that. */
    if (fstatat(to, new_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        return EADDRINUSE;
    }
    if (errno != ENOENT) {
        return errno;
    }
    return renameat(from, old_name, to, new_name) != 0 ? errno : 0;
}

static int random_name(char *name, size_t size)
{
    unsigned char bytes[8];
    size_t length;

#ifdef __APPLE__
    arc4random_buf(bytes, sizeof(bytes));
#else
    if (getentropy(bytes, sizeof(bytes)) != 0) {
        return errno;
    }
#endif
    length = (size_t)snprintf(name, size, ".launchd-");
    for (size_t i = 0; i < sizeof(bytes); i++) {
        (void)snprintf(name + length + 2 * i, size - length - 2 * i, "%02x", bytes[i]);
    }
    return 0;
}

/*
 * The current directory is the one where it is bound. The mode comes from the umask, so
 * no name is looked up again for it.
 */
static int bind_and_listen(int directory, const char *name, const struct socket_entry *entry,
                           struct made *made)
{
    struct sockaddr_un address;
    struct stat st;
    socklen_t length = unix_address(name, &address);
    int error = open_socket(AF_UNIX, entry, &made->fd);
    int result;

    if (error != 0) {
        return error;
    }
    (void)umask((mode_t)(~(entry->mode_set ? entry->mode : DEFAULT_MODE) & 0777u));
    result = bind(made->fd, (const struct sockaddr *)&address, length);
    error = result != 0 ? errno : 0;
    (void)umask(077);
    if (error != 0) {
        return error;
    }
    if ((entry->owner_set || entry->group_set) &&
        fchownat(directory, name, entry->owner_set ? (uid_t)entry->owner : (uid_t)-1,
                 entry->group_set ? (gid_t)entry->group : (gid_t)-1, AT_SYMLINK_NOFOLLOW) != 0) {
        error = errno;
    }
    if (error == 0) {
        error = listen_on(made->fd, entry->type);
    }
    if (error == 0 && fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        error = errno;
    }
    if (error == 0) {
        made->device = (uint64_t)st.st_dev;
        made->inode = (uint64_t)st.st_ino;
    }
    else {
        (void)unlinkat(directory, name, 0);
    }
    return error;
}

static int make_here(int directory, const char *name, const struct socket_entry *entry,
                     struct made *made)
{
    char temporary[32];
    int error = 0;

    for (int i = 0; i < NAME_TRIES; i++) {
        error = random_name(temporary, sizeof(temporary));
        if (error == 0) {
            error = bind_and_listen(directory, temporary, entry, made);
        }
        if (error != EADDRINUSE) {
            break;
        }
        close_fd(made->fd);
        made->fd = -1;
    }
    if (error == 0) {
        error = rename_free(directory, temporary, directory, name);
        if (error != 0) {
            (void)unlinkat(directory, temporary, 0);
        }
    }
    return error;
}

/* The same in a directory of its own, for a socket that gets another owner. */
static int make_apart(int directory, const char *name, const struct socket_entry *entry,
                      struct made *made)
{
    char temporary[32];
    struct stat st;
    int apart = -1;
    int error = random_name(temporary, sizeof(temporary));

    if (error != 0) {
        return error;
    }
    if (mkdirat(directory, temporary, 0700) != 0) {
        return errno;
    }
    apart = openat(directory, temporary, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (apart < 0 || fstat(apart, &st) != 0) {
        error = errno;
    }
    else if (st.st_uid != geteuid() || (st.st_mode & 077) != 0) {
        error = EPERM; /* somebody put another one there */
    }
    else if (fchdir(apart) != 0) {
        error = errno;
    }
    if (error == 0) {
        error = bind_and_listen(apart, PRIVATE_NAME, entry, made);
        if (error == 0) {
            error = rename_free(apart, PRIVATE_NAME, directory, name);
            if (error != 0) {
                (void)unlinkat(apart, PRIVATE_NAME, 0);
            }
        }
        if (fchdir(directory) != 0 && error == 0) {
            error = errno;
        }
    }
    close_fd(apart);
    (void)unlinkat(directory, temporary, AT_REMOVEDIR);
    return error;
}

static int make_path(const struct socket_entry *entry, struct made *made)
{
    const char *name;
    int directory;
    int error = enter_parent(entry->path, &directory, &name);

    if (error != 0) {
        return error;
    }
    error = remove_old(directory, name, entry);
    if (error == 0) {
        error = entry->owner_set || entry->group_set ? make_apart(directory, name, entry, made)
                                                     : make_here(directory, name, entry, made);
    }
    (void)close(directory);
    return error;
}

static int remove_path(const char *path, uint64_t device, uint64_t inode)
{
    const char *name;
    struct stat st;
    int directory;
    int error = enter_parent(path, &directory, &name);

    if (error != 0) {
        return error;
    }
    if (fstatat(directory, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        error = errno;
    }
    else if (S_ISSOCK(st.st_mode) && (uint64_t)st.st_dev == device &&
             (uint64_t)st.st_ino == inode && unlinkat(directory, name, 0) != 0) {
        error = errno;
    }
    (void)close(directory);
    return error;
}

/* ---- addresses ---- */

static int error_of_lookup(int result)
{
    switch (result) {
    case EAI_SYSTEM:
        return errno != 0 ? errno : EIO;
    case EAI_MEMORY:
        return ENOMEM;
    case EAI_AGAIN:
        return EAGAIN;
    case EAI_SERVICE:
    case EAI_SOCKTYPE:
        return EPROTONOSUPPORT;
    case EAI_FAMILY:
    case EAI_NONAME:
#ifdef EAI_NODATA
    case EAI_NODATA:
#endif
#ifdef EAI_ADDRFAMILY
    case EAI_ADDRFAMILY:
#endif
        return EAFNOSUPPORT;
    default:
        return EIO;
    }
}

static int bind_address(int fd, const struct socket_entry *entry, const struct addrinfo *address)
{
    int one = 1;
    int only = entry->family != SOCKET_IPV4V6;

    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0 ||
        (address->ai_family == AF_INET6 &&
         setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &only, sizeof(only)) != 0) ||
        bind(fd, address->ai_addr, address->ai_addrlen) != 0) {
        return errno;
    }
    return listen_on(fd, entry->type);
}

static int make_address(const struct socket_entry *entry, struct made *made)
{
    struct addrinfo hints;
    struct addrinfo *found = NULL;
    int error;
    int result;

    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = type_of(entry->type);
    hints.ai_protocol = entry->protocol;
    hints.ai_flags = entry->connects ? 0 : AI_PASSIVE;
    hints.ai_family = entry->family == SOCKET_IPV4  ? AF_INET
                      : entry->family == SOCKET_ANY ? AF_UNSPEC
                                                    : AF_INET6;
    if (entry->family == SOCKET_IPV4V6 && entry->node != NULL) {
        hints.ai_flags |= AI_V4MAPPED | AI_ALL;
    }
    errno = 0;
    result =
        getaddrinfo(entry->node, entry->service != NULL ? entry->service : "0", &hints, &found);
    if (result != 0) {
        return error_of_lookup(result);
    }
    /* The first address that will do. */
    error = EAFNOSUPPORT;
    for (const struct addrinfo *at = found; at != NULL; at = at->ai_next) {
        error = open_socket(at->ai_family, entry, &made->fd);
        if (error == 0) {
            error = entry->connects ? connect_to(made->fd, at->ai_addr, at->ai_addrlen)
                                    : bind_address(made->fd, entry, at);
        }
        if (error == 0) {
            break;
        }
        close_fd(made->fd);
        made->fd = -1;
    }
    freeaddrinfo(found);
    return error;
}

static int make_socket(const struct socket_entry *entry, struct made *made)
{
    struct sockaddr_un address;
    socklen_t length;
    int error;

    made->fd = -1;
    made->device = 0;
    made->inode = 0;
    if (entry->path == NULL) {
        error = make_address(entry, made);
    }
    else if (!entry->connects) {
        error = make_path(entry, made);
    }
    else {
        error = open_socket(AF_UNIX, entry, &made->fd);
        if (error == 0) {
            length = unix_address(entry->path, &address);
            error = connect_to(made->fd, (const struct sockaddr *)&address, length);
        }
    }
    if (error != 0) {
        close_fd(made->fd);
        made->fd = -1;
    }
    return error;
}

/* ---- the talk with launchd ---- */

static int read_all(unsigned char *bytes, size_t length)
{
    while (length != 0) {
        ssize_t n = read(SOCKETS_DESCRIPTOR, bytes, length);

        if (n > 0) {
            bytes += n;
            length -= (size_t)n;
        }
        else if (n == 0 || errno != EINTR) {
            return n == 0 ? EPIPE : errno;
        }
    }
    return 0;
}

static int read_request(struct sockets_request *request)
{
    static unsigned char bytes[SOCKETS_REQUEST_MAX];
    size_t length;
    int error = read_all(bytes, SOCKETS_HEADER_BYTES);

    if (error != 0) {
        return error;
    }
    length = sockets_request_length(bytes);
    if (length == 0) {
        return EPROTO;
    }
    error = read_all(bytes + SOCKETS_HEADER_BYTES, length - SOCKETS_HEADER_BYTES);
    if (error == 0 && !sockets_request_decode(bytes, length, request)) {
        error = EPROTO;
    }
    return error;
}

/* The descriptor goes with the first byte. */
static int send_answer(const struct socket_answer *answer, int fd)
{
    unsigned char bytes[SOCKETS_ANSWER_BYTES];
    union {
        struct cmsghdr header;
        char room[CMSG_SPACE(sizeof(int))];
    } control;
    size_t sent = 0;

    socket_answer_encode(answer, bytes);
    while (sent < sizeof(bytes)) {
        struct iovec part = {bytes + sent, sizeof(bytes) - sent};
        struct msghdr message;
        ssize_t n;

        memset(&message, 0, sizeof(message));
        message.msg_iov = &part;
        message.msg_iovlen = 1;
        if (fd >= 0 && sent == 0) {
            struct cmsghdr *header;

            memset(&control, 0, sizeof(control));
            message.msg_control = &control;
            message.msg_controllen = CMSG_LEN(sizeof(int));
            header = CMSG_FIRSTHDR(&message);
            header->cmsg_level = SOL_SOCKET;
            header->cmsg_type = SCM_RIGHTS;
            header->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(header), &fd, sizeof(fd));
        }
        n = sendmsg(SOCKETS_DESCRIPTOR, &message, 0);
        if (n < 0 && errno != EINTR) {
            return errno;
        }
        sent += n > 0 ? (size_t)n : 0;
    }
    return 0;
}

static int make_all(const struct sockets_request *request)
{
    for (size_t i = 0; i < request->count; i++) {
        const struct socket_entry *entry = &request->entries[i];
        struct socket_answer answer;
        struct made made;
        int error;

        memset(&answer, 0, sizeof(answer));
        answer.id = entry->id;
        answer.error = make_socket(entry, &made);
        answer.device = made.device;
        answer.inode = made.inode;
        error = send_answer(&answer, made.fd);
        close_fd(made.fd);
        if (error != 0) {
            /* launchd does not know of it and will not have it removed. */
            if (answer.error == 0 && entry->path != NULL && !entry->connects) {
                (void)remove_path(entry->path, made.device, made.inode);
            }
            return error;
        }
    }
    return 0;
}

static int remove_all(const struct sockets_request *request)
{
    int error = 0;

    for (size_t i = 0; i < request->count; i++) {
        const struct socket_entry *entry = &request->entries[i];
        int failed = remove_path(entry->path, entry->device, entry->inode);

        error = error != 0 ? error : failed;
    }
    return error;
}

int main(int argc, char **argv)
{
    static struct sockets_request request;
    uid_t uid = 0;
    int error = argc == 2 && parse_uid(argv[1], &uid) ? 0 : EINVAL;

    (void)umask(077);
    /* launchd that went away is an error like any other. */
    (void)signal(SIGPIPE, SIG_IGN);
    if (error == 0) {
        error = become(uid);
    }
    if (error == 0) {
        error = read_request(&request);
    }
    if (error == 0) {
        error = request.kind == SOCKETS_MAKE ? make_all(&request) : remove_all(&request);
    }
    return error > 125 ? EIO : error;
}
