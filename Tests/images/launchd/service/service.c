/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The XPC service of the launchd test image. It is the program of every service
 * bundle in /Applications/BundleClient.app, of the ordinary job
 * org.graphyx.bundle.twin (argument "system"), and of a run by hand, which must
 * end in xpc_main. A request is a dictionary with the command in "op":
 *   echo      returns "n"
 *   who       ids, groups, environment, directory, session and open files
 *   peers     "peers": connections so far; "strangers": requests that came from
 *             another process than the first one
 *   lookup    bootstrap_look_up of "name" from inside the service
 *   crash     SIGSEGV, without an answer
 *   exit      _exit(0), without an answer
 *   die-next  as exit, and the next instance ends before it reads anything
 */

#include <fcntl.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <xpc/xpc.h>

#define FIRST_FD 3
#define LAST_FD 64
/* The word of an audit token that has the audit session. */
#define TOKEN_ASID 6

extern char **environ;

static const char *role = "bundle";
static int open_files;
static int64_t peers;
static int64_t strangers;
static pid_t first_client;

/* Only one client of a user tells a service of this name to do that. */
static void die_path(char *path, size_t size)
{
    const char *name = getenv("XPC_SERVICE_NAME");

    snprintf(path, size, "/private/tmp/die-next-%s-%u", name != NULL ? name : "none",
             (unsigned)getuid());
}

static int count_open_files(void)
{
    int fd;
    int count = 0;

    for (fd = FIRST_FD; fd < LAST_FD; fd++) {
        if (fcntl(fd, F_GETFD) != -1) {
            count++;
        }
    }
    return count;
}

static int64_t audit_session(void)
{
    audit_token_t token;
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;

    if (task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&token, &count) !=
        KERN_SUCCESS) {
        return -1;
    }
    return (int64_t)token.val[TOKEN_ASID];
}

static bool is_dev_null(int fd)
{
    struct stat null;
    struct stat st;

    return stat("/dev/null", &null) == 0 && fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) &&
           st.st_rdev == null.st_rdev;
}

static void append(xpc_object_t list, xpc_object_t value)
{
    xpc_array_append_value(list, value);
    xpc_release(value);
}

static void tell_who(xpc_object_t reply)
{
    gid_t groups[64];
    char cwd[1024];
    int count = getgroups(64, groups);
    xpc_object_t list = xpc_array_create(NULL, 0);
    xpc_object_t environment = xpc_array_create(NULL, 0);
    int i;

    for (i = 0; i < count; i++) {
        append(list, xpc_uint64_create(groups[i]));
    }
    for (i = 0; environ[i] != NULL; i++) {
        append(environment, xpc_string_create(environ[i]));
    }
    xpc_dictionary_set_uint64(reply, "uid", getuid());
    xpc_dictionary_set_uint64(reply, "euid", geteuid());
    xpc_dictionary_set_uint64(reply, "gid", getgid());
    xpc_dictionary_set_uint64(reply, "egid", getegid());
    xpc_dictionary_set_value(reply, "groups", list);
    xpc_dictionary_set_value(reply, "environment", environment);
    xpc_dictionary_set_string(reply, "cwd",
                              getcwd(cwd, sizeof(cwd)) != NULL ? cwd : "(no directory)");
    xpc_dictionary_set_int64(reply, "asid", audit_session());
    xpc_dictionary_set_bool(reply, "leader", getsid(0) == getpid() && getpgrp() == getpid());
    xpc_dictionary_set_bool(reply, "null-stdio",
                            is_dev_null(0) && is_dev_null(1) && is_dev_null(2));
    xpc_dictionary_set_int64(reply, "open-files", open_files);
    xpc_release(list);
    xpc_release(environment);
}

static void look_up(xpc_object_t request, xpc_object_t reply)
{
    const char *name = xpc_dictionary_get_string(request, "name");
    mach_port_t port = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_look_up(bootstrap_port, name != NULL ? name : "", &port);

    if (kr == KERN_SUCCESS) {
        (void)mach_port_deallocate(mach_task_self(), port);
    }
    xpc_dictionary_set_int64(reply, "result", kr);
}

static void die_next(void)
{
    char path[256];
    int fd;

    die_path(path, sizeof(path));
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
        close(fd);
    }
    _exit(0);
}

static void handle(xpc_connection_t peer, xpc_object_t request)
{
    const char *op;
    xpc_object_t reply;
    pid_t client;

    if (xpc_get_type(request) != XPC_TYPE_DICTIONARY) {
        return;
    }
    client = xpc_connection_get_pid(peer);
    if (first_client == 0) {
        first_client = client;
    }
    if (client != first_client) {
        strangers++;
    }
    op = xpc_dictionary_get_string(request, "op");
    if (op == NULL) {
        op = "";
    }
    if (strcmp(op, "crash") == 0) {
        /* Not raise(): xnu lets no thread of a work queue be signalled alone. */
        (void)kill(getpid(), SIGSEGV);
        pause();
    }
    if (strcmp(op, "exit") == 0) {
        _exit(0);
    }
    if (strcmp(op, "die-next") == 0) {
        die_next();
    }

    reply = xpc_dictionary_create_reply(request);
    if (reply == NULL) {
        return;
    }
    xpc_dictionary_set_int64(reply, "n", xpc_dictionary_get_int64(request, "n"));
    xpc_dictionary_set_int64(reply, "pid", getpid());
    xpc_dictionary_set_string(reply, "role", role);
    if (strcmp(op, "who") == 0) {
        tell_who(reply);
    }
    else if (strcmp(op, "peers") == 0) {
        xpc_dictionary_set_int64(reply, "peers", peers);
        xpc_dictionary_set_int64(reply, "strangers", strangers);
    }
    else if (strcmp(op, "lookup") == 0) {
        look_up(request, reply);
    }
    xpc_connection_send_message(peer, reply);
    xpc_release(reply);
}

static void accept_peer(xpc_connection_t peer)
{
    peers++;
    xpc_connection_set_event_handler(peer, ^(xpc_object_t event) {
      handle(peer, event);
    });
    xpc_connection_resume(peer);
}

int main(int argc, char **argv)
{
    char path[256];

    open_files = count_open_files();
    if (argc > 1) {
        role = argv[1];
    }
    die_path(path, sizeof(path));
    if (strcmp(role, "bundle") == 0 && unlink(path) == 0) {
        _exit(0);
    }
    xpc_main(accept_peer);
}
