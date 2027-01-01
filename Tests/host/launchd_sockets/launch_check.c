/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* launch_activate_socket(3) of libxpc against a launchd that is told what to answer. */

#include "bootstrap_protocol.h"
#include "check.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fileport.h>
#include <unistd.h>

int checks;
int failures;
mach_port_t bootstrap_port = 77;

int launch_activate_socket(const char *name, int **fds, size_t *cnt);
void *test_malloc(size_t size);

/* The rights that the process has, from FIRST on. */
#define FIRST 100u
static bool rights[SOCKET_PORTS_MAX];
static kern_return_t answer;
static mach_msg_type_number_t gives;
static int requests;
static int descriptors_left; /* until there is no more room */
static bool no_memory;

void *test_malloc(size_t size)
{
    return no_memory ? NULL : malloc(size);
}

mach_port_t mach_task_self(void)
{
    return 1;
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name)
{
    CHECK(task == 1 && name >= FIRST && name < FIRST + SOCKET_PORTS_MAX && rights[name - FIRST]);
    rights[name - FIRST] = false;
    return KERN_SUCCESS;
}

int fileport_makefd(fileport_t port)
{
    CHECK(rights[port - FIRST]);
    if (descriptors_left-- <= 0) {
        errno = EMFILE;
        return -1;
    }
    return open("/dev/null", O_RDONLY | O_CLOEXEC);
}

kern_return_t bootstrap_send_activate_socket(mach_port_t bootstrap, service_name_t name,
                                             socket_ports_t sockets,
                                             mach_msg_type_number_t *socketsCnt)
{
    size_t length = strlen(name);

    requests++;
    CHECK(bootstrap == 77 && *socketsCnt == SOCKET_PORTS_MAX);
    CHECK(length == 127 || strcmp(name, "web") == 0);
    /* All of it goes over the wire, so nothing of the stack may be in it. */
    for (size_t i = length; i < sizeof(service_name_t); i++) {
        CHECK(name[i] == '\0');
    }
    if (answer != KERN_SUCCESS) {
        memset(sockets, 0xff, sizeof(socket_ports_t));
        return answer;
    }
    for (mach_msg_type_number_t i = 0; i < gives; i++) {
        rights[i] = true;
        sockets[i] = FIRST + i;
    }
    *socketsCnt = gives;
    return KERN_SUCCESS;
}

static size_t open_descriptors(void)
{
    size_t count = 0;

    for (int fd = 0; fd < 1024; fd++) {
        count += fcntl(fd, F_GETFD) >= 0;
    }
    return count;
}

static int call(const char *name, int expected)
{
    size_t before = open_descriptors();
    int something;
    int *fds = &something;
    size_t count = 99;
    int error = launch_activate_socket(name, &fds, &count);

    CHECK_INT(error, expected);
    if (error != 0) {
        CHECK(fds == NULL && count == 0);
    }
    else {
        CHECK_INT(count, gives);
        for (size_t i = 0; i < count; i++) {
            CHECK((fcntl(fds[i], F_GETFD) & FD_CLOEXEC) != 0);
            CHECK(i == 0 || fds[i] > fds[i - 1]);
            (void)close(fds[i]);
        }
        free(fds);
    }
    for (size_t i = 0; i < SOCKET_PORTS_MAX; i++) {
        CHECK(!rights[i]);
    }
    CHECK_INT(open_descriptors(), before);
    return error;
}

int main(void)
{
    static const struct {
        kern_return_t kr;
        int error;
    } errors[] = {
        {BOOTSTRAP_NOT_PRIVILEGED, ESRCH},
        {BOOTSTRAP_UNKNOWN_SERVICE, ENOENT},
        {BOOTSTRAP_SERVICE_ACTIVE, EALREADY},
        {BOOTSTRAP_NO_MEMORY, ENOMEM},
        {MACH_SEND_NO_BUFFER, ENOMEM},
        {MACH_SEND_INVALID_DEST, ESRCH},
        {KERN_FAILURE, ESRCH},
    };
    char name[200];

    descriptors_left = 1000;
    gives = 1;
    (void)call("web", 0);
    gives = SOCKET_PORTS_MAX;
    (void)call("web", 0);
    gives = 0;
    (void)call("web", ENOENT);
    gives = 3;
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        answer = errors[i].kr;
        (void)call("web", errors[i].error);
    }
    answer = KERN_SUCCESS;

    /* Names that launchd cannot have do not reach it. */
    memset(name, 'n', sizeof(name));
    name[127] = '\0';
    (void)call(name, 0);
    /* And what the long one left on the stack is not sent after a short one. */
    (void)call("web", 0);
    requests = 0;
    name[127] = 'n';
    name[128] = '\0';
    (void)call(name, ENOENT);
    (void)call("", ENOENT);
    (void)call(NULL, ENOENT);
    /* Neither does a process without memory, so the sockets are still there for it. */
    no_memory = true;
    (void)call("web", ENOMEM);
    no_memory = false;
    CHECK_INT(requests, 0);

    /* No room for each of the descriptors in turn. */
    for (int left = 0; left < 3; left++) {
        descriptors_left = left;
        (void)call("web", ENOMEM);
    }
    printf("launch_activate_socket: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
