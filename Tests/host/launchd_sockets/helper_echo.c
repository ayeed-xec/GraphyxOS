/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The other end of the tests of helper.c: does what it is told on descriptor 3. */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

extern char **environ;

static void say_facts(const char *uid)
{
    char text[256];
    int length = snprintf(text, sizeof(text), "%s %s", uid, environ[0] != NULL ? environ[0] : "-");

    if (environ[0] != NULL && environ[1] != NULL) {
        length += snprintf(text + length, sizeof(text) - (size_t)length, " and more");
    }
    for (int fd = 0; fd < 256; fd++) {
        if (fcntl(fd, F_GETFD) >= 0) {
            length += snprintf(text + length, sizeof(text) - (size_t)length, " %d", fd);
        }
    }
    text[length++] = '\n';
    (void)!write(3, text, (size_t)length);
}

static void send_three(void)
{
    const int fds[3] = {0, 1, 2};
    union {
        struct cmsghdr header;
        char room[CMSG_SPACE(sizeof(fds))];
    } control;
    char byte = 'x';
    struct iovec part = {&byte, 1};
    struct msghdr message;

    memset(&control, 0, sizeof(control));
    memset(&message, 0, sizeof(message));
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = &control;
    message.msg_controllen = sizeof(control);
    control.header.cmsg_level = SOL_SOCKET;
    control.header.cmsg_type = SCM_RIGHTS;
    control.header.cmsg_len = CMSG_LEN(sizeof(fds));
    memcpy(CMSG_DATA(&control.header), fds, sizeof(fds));
    (void)sendmsg(3, &message, 0);
}

int main(int argc, char **argv)
{
    static char bytes[65536];
    ssize_t length;

    while ((length = read(3, bytes, sizeof(bytes))) > 0) {
        if (length == 5 && memcmp(bytes, "facts", 5) == 0) {
            say_facts(argc == 2 ? argv[1] : "?");
        }
        else if (length == 5 && memcmp(bytes, "3 fds", 5) == 0) {
            send_three();
        }
        else if (length == 5 && memcmp(bytes, "leave", 5) == 0) {
            return 0;
        }
    }
    return 0;
}
