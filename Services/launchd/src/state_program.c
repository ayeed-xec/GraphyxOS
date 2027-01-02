/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "state_program.h"

#include "overrides.h"
#include "state_file.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROGRAM "/usr/libexec/launchd_state"
#define LENGTH_BYTES 8
#define READ_ROOM 4096u

static struct {
    struct alloc mem;
    int kq;
    pid_t pid; /* 0: none runs */
    int fd;    /* launchd's end of the pipe, or -1 */
    bool write;
    unsigned char *bytes; /* still to be sent, or received so far */
    size_t length;
    size_t offset; /* of a write: what was sent */
    size_t capacity;
    int error;
    bool done;
    struct state_result result;
} program = {.fd = -1};

static void close_pipe(void)
{
    if (program.fd >= 0) {
        /* Its kevents go with it. */
        (void)close(program.fd);
        program.fd = -1;
    }
}

static void send_bytes(void)
{
    while (program.offset < program.length) {
        ssize_t n =
            write(program.fd, program.bytes + program.offset, program.length - program.offset);

        if (n > 0) {
            program.offset += (size_t)n;
        }
        else if (n < 0 && errno == EAGAIN) {
            return;
        }
        else if (n == 0 || errno != EINTR) {
            program.error = n == 0 ? EIO : errno;
            break;
        }
    }
    close_pipe();
}

static void receive_bytes(void)
{
    for (;;) {
        ssize_t n;

        if (program.capacity - program.length < READ_ROOM) {
            size_t capacity = program.capacity * 2 + READ_ROOM;
            unsigned char *bytes;

            if (program.length > OVERRIDES_BYTES_MAX) {
                program.error = EFBIG;
                break;
            }
            bytes = program.mem.realloc(program.mem.ctx, program.bytes, capacity);
            if (bytes == NULL) {
                program.error = ENOMEM;
                break;
            }
            program.bytes = bytes;
            program.capacity = capacity;
        }
        n = read(program.fd, program.bytes + program.length, program.capacity - program.length);
        if (n > 0) {
            program.length += (size_t)n;
        }
        else if (n < 0 && errno == EAGAIN) {
            return;
        }
        else if (n == 0 || errno != EINTR) {
            program.error = n < 0 ? errno : program.error;
            break;
        }
    }
    close_pipe();
}

bool state_program_event(const struct kevent *event)
{
    if (program.fd < 0 || event->ident != (uintptr_t)program.fd) {
        return false;
    }
    if (program.write) {
        send_bytes();
    }
    else {
        receive_bytes();
    }
    return true;
}

static int spawn_program(const struct state_request *request, int child_fd)
{
    char *const envp[] = {(char *)(uintptr_t) "PATH=" DEFAULT_PATH, NULL};
    const char *reads = request->previous ? "read-previous" : "read";
    const char *argv[] = {PROGRAM, request->write ? "write" : reads, request->name,
                          request->write && request->set_aside ? "aside" : NULL, NULL};
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    sigset_t all;
    sigset_t none;
    int error = posix_spawnattr_init(&attr);

    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_init(&actions);
    if (error != 0) {
        (void)posix_spawnattr_destroy(&attr);
        return error;
    }
    sigfillset(&all);
    sigdelset(&all, SIGKILL);
    sigdelset(&all, SIGSTOP);
    sigemptyset(&none);
    error = posix_spawnattr_setsigdefault(&attr, &all);
    if (error == 0) {
        error = posix_spawnattr_setsigmask(&attr, &none);
    }
    if (error == 0) {
        error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
                                                    POSIX_SPAWN_CLOEXEC_DEFAULT);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_adddup2(&actions, child_fd,
                                                 request->write ? STDIN_FILENO : STDOUT_FILENO);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_addopen(
            &actions, request->write ? STDOUT_FILENO : STDIN_FILENO, "/dev/null", O_RDWR, 0);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_RDWR, 0);
    }
    if (error == 0) {
        error = posix_spawn(&program.pid, PROGRAM, &actions, &attr, (char *const *)argv, envp);
    }
    if (error != 0) {
        program.pid = 0;
    }
    (void)posix_spawn_file_actions_destroy(&actions);
    (void)posix_spawnattr_destroy(&attr);
    return error;
}

/* The program's end blocks, launchd's does not. */
static int prepare_pipe(int own_end, bool write)
{
    struct kevent event;
    int flags = fcntl(own_end, F_GETFL, 0);

    if (flags < 0 || fcntl(own_end, F_SETFL, flags | O_NONBLOCK) != 0 ||
        (write && fcntl(own_end, F_SETNOSIGPIPE, 1) != 0)) {
        return errno;
    }
    EV_SET(&event, (uintptr_t)own_end, write ? EVFILT_WRITE : EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0,
           NULL);
    return kevent(program.kq, &event, 1, NULL, 0, NULL) != 0 ? errno : 0;
}

int state_program_start(int kq, const struct alloc *mem, const struct state_request *request)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    int ends[2];
    int own;
    int error;

    if (program.pid != 0 || program.done) {
        return EBUSY;
    }
    if (request->write) {
        length = LENGTH_BYTES + request->length;
        bytes = mem->alloc(mem->ctx, length);
        if (bytes == NULL) {
            return ENOMEM;
        }
        for (size_t i = 0; i < LENGTH_BYTES; i++) {
            bytes[i] = (unsigned char)((uint64_t)request->length >> (8 * (LENGTH_BYTES - 1 - i)));
        }
        memcpy(bytes + LENGTH_BYTES, request->bytes, request->length);
    }
    if (pipe(ends) != 0) {
        error = errno;
        mem->free(mem->ctx, bytes);
        return error;
    }
    own = request->write ? ends[1] : ends[0];
    program.kq = kq;
    error = fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0
                ? errno
                : prepare_pipe(own, request->write);
    if (error == 0) {
        error = spawn_program(request, request->write ? ends[0] : ends[1]);
    }
    (void)close(request->write ? ends[0] : ends[1]);
    if (error != 0) {
        (void)close(own);
        mem->free(mem->ctx, bytes);
        return error;
    }
    program.mem = *mem;
    program.fd = own;
    program.write = request->write;
    program.bytes = bytes;
    program.length = length;
    program.capacity = length;
    program.offset = 0;
    program.error = 0;
    return 0;
}

bool state_program_reaped(pid_t pid, int status)
{
    if (program.pid == 0 || pid != program.pid) {
        return false;
    }
    if (program.fd >= 0 && !program.write) {
        /* The rest is in the pipe, and nobody has its other end any more. */
        receive_bytes();
    }
    close_pipe();
    program.pid = 0;
    program.done = true;
    memset(&program.result, 0, sizeof(program.result));
    program.result.error = WIFEXITED(status) ? state_error_of_exit(WEXITSTATUS(status)) : EIO;
    if (program.result.error == 0) {
        program.result.error = program.error;
    }
    if (program.result.error == 0 && program.write && program.offset != program.length) {
        program.result.error = EIO;
    }
    if (program.result.error == 0 && !program.write) {
        program.result.bytes = program.bytes;
        program.result.length = program.length;
    }
    else {
        program.mem.free(program.mem.ctx, program.bytes);
    }
    program.bytes = NULL;
    return true;
}

int state_program_result(struct state_result *result)
{
    if (!program.done) {
        return 0;
    }
    program.done = false;
    *result = program.result;
    return 1;
}

void state_program_cancel(void)
{
    if (program.pid != 0) {
        (void)kill(program.pid, SIGKILL);
    }
}
