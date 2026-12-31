/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The clients of XPC services in the launchd test image. The program is in
 * /Applications/BundleClient.app, whose services it may use, and once more
 * outside of it as /bin/launchd-outsider. launchd starts one job for each mode:
 *   pair <me> <other>  two of them run at the same time, as root and as an
 *                      ordinary user: replies, the service's process, crashes
 *   outsider           tries to reach the services of these two, then sees them
 *                      end with their clients
 *   bad                every bundle that xpcproxy must refuse
 *   twin               a private name that is also a name of the system
 *   exec               a client that replaces itself; goes on as exec-after
 *   hand               xpc_main in a program that is no service
 *   many               200 clients, launchd's ports and memory, times
 *   once               one of these: prints its service's pid and the time
 * All wait until mach-bad has measured launchd, which they would disturb. A check
 * that fails says so, ends the job and lets the stopper end the test.
 */

#include "../shared/guest.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <mach/mach.h>
#include <mach/notify.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xpc/xpc.h>

#define APP "/Applications/BundleClient.app"
#define CLIENT APP "/Contents/MacOS/client"
#define SERVICES APP "/Contents/XPCServices/"
#define SERVICE_PROGRAM "/bin/launchd-service"
#define ECHO "org.graphyx.bundle.echo"
#define TWIN "org.graphyx.bundle.twin"
#define SYSTEM_NAME "com.graphyx.mach.echo"

/* No check needs this long; it only turns a hang into a line of the log. */
#define WAIT_SECONDS 300
#define TOKEN_ASID 6

#define CLIENTS 200
#define BATCH 8
#define WARM_UP 16
#define ROUNDS 200
#define STARTS 5
/* As in the mach-bad check: what a client leaves behind shows 200 times. */
#define PORT_SLACK 8
#define MEMORY_SLACK 65536

/* The first routines of Libraries/libxpc/src/bootstrap_protocol.defs begin at 400. */
#define LOOK_UP_BUNDLE 407

extern char **environ;

static const char *tag = "xpc";

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void check(bool ok, const char *format, ...) __attribute__((format(printf, 2, 3)));

/* One write for a line, so that lines of two jobs do not mix. */
static void print_line(const char *format, va_list arguments, const char *end)
{
    char line[1024];

    vsnprintf(line, sizeof(line), format, arguments);
    printf("%s: %s%s\n", tag, line, end);
    fflush(stdout);
}

static void say(const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    print_line(format, arguments, "");
    va_end(arguments);
}

static void check(bool ok, const char *format, ...)
{
    va_list arguments;

    if (ok) {
        return;
    }
    va_start(arguments, format);
    print_line(format, arguments, "; FAIL");
    va_end(arguments);
    mark_done("xpc-failed");
    _exit(1);
}

static void wait_marker(const char *marker)
{
    int tries;

    for (tries = 0; tries < WAIT_SECONDS * 10; tries++) {
        if (marker_exists(marker)) {
            return;
        }
        usleep(100000);
    }
    check(false, "waited too long for %s", marker);
}

static uint64_t now_us(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

/* ---- the ends of processes that are not our children ---- */

struct watch {
    int queue;
    int count;
};

static void watch_open(struct watch *watch)
{
    watch->queue = kqueue();
    watch->count = 0;
    check(watch->queue >= 0, "kqueue: %d", errno);
}

/* Returns whether the process was still there. */
static bool watch_add(struct watch *watch, pid_t pid)
{
    struct kevent change;

    EV_SET(&change, (uintptr_t)pid, EVFILT_PROC, EV_ADD, NOTE_EXIT, 0, NULL);
    if (kevent(watch->queue, &change, 1, NULL, 0, NULL) == 0) {
        watch->count++;
        return true;
    }
    check(errno == ESRCH, "cannot watch process %d: %d", (int)pid, errno);
    return false;
}

static void watch_all_end(struct watch *watch, const char *what)
{
    struct timespec limit = {.tv_sec = WAIT_SECONDS};

    while (watch->count > 0) {
        struct kevent event;
        int n = kevent(watch->queue, NULL, 0, &event, 1, &limit);

        if (n < 0 && errno == EINTR) {
            continue;
        }
        check(n == 1, "%s did not end", what);
        watch->count--;
    }
    close(watch->queue);
}

/* ---- connections ---- */

struct link {
    xpc_connection_t connection;
    dispatch_semaphore_t error;
    _Atomic int interrupted;
    _Atomic int invalid;
};

static void wait_for(dispatch_semaphore_t semaphore, const char *what)
{
    dispatch_time_t limit = dispatch_time(DISPATCH_TIME_NOW, WAIT_SECONDS * (int64_t)NSEC_PER_SEC);

    check(dispatch_semaphore_wait(semaphore, limit) == 0, "waited too long for %s", what);
}

static void link_start(struct link *link, xpc_connection_t connection, const char *name)
{
    check(connection != NULL, "no connection to %s", name);
    link->connection = connection;
    link->error = dispatch_semaphore_create(0);
    link->interrupted = 0;
    link->invalid = 0;
    xpc_connection_set_event_handler(connection, ^(xpc_object_t event) {
      if (event == XPC_ERROR_CONNECTION_INTERRUPTED) {
          link->interrupted++;
      }
      else if (event == XPC_ERROR_CONNECTION_INVALID) {
          link->invalid++;
      }
      else {
          return;
      }
      dispatch_semaphore_signal(link->error);
    });
    xpc_connection_resume(connection);
}

static void link_open(struct link *link, const char *name)
{
    link_start(link, xpc_connection_create(name, NULL), name);
}

static void link_open_mach(struct link *link, const char *name, uint64_t flags)
{
    link_start(link, xpc_connection_create_mach_service(name, NULL, flags), name);
}

static xpc_object_t make_request(const char *op, int64_t n)
{
    xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);

    check(request != NULL, "no memory for a request");
    xpc_dictionary_set_string(request, "op", op);
    xpc_dictionary_set_int64(request, "n", n);
    return request;
}

/* The answer to a request, a dictionary or an error; the caller releases it. */
static xpc_object_t ask_object(struct link *link, xpc_object_t request, const char *what)
{
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block xpc_object_t answer = NULL;

    xpc_connection_send_message_with_reply(link->connection, request, NULL, ^(xpc_object_t reply) {
      answer = xpc_retain(reply);
      dispatch_semaphore_signal(done);
    });
    wait_for(done, what);
    dispatch_release(done);
    return answer;
}

static xpc_object_t ask(struct link *link, const char *op)
{
    xpc_object_t request = make_request(op, 0);
    xpc_object_t answer = ask_object(link, request, op);

    xpc_release(request);
    check(xpc_get_type(answer) == XPC_TYPE_DICTIONARY, "%s was answered by an error: %s", op,
          answer == XPC_ERROR_CONNECTION_INTERRUPTED ? "interrupted" : "invalid");
    return answer;
}

/* The pid of the instance that answers, which must have the role. */
static pid_t ask_pid(struct link *link, const char *role)
{
    xpc_object_t answer = ask(link, "echo");
    pid_t pid = (pid_t)xpc_dictionary_get_int64(answer, "pid");
    const char *got = xpc_dictionary_get_string(answer, "role");

    check(got != NULL && strcmp(got, role) == 0, "answered by the %s service, wanted %s",
          got != NULL ? got : "(unknown)", role);
    check(pid > 0, "the answer has no pid");
    xpc_release(answer);
    return pid;
}

/* A request that ends the instance: it fails, and the connection hears it once. */
static void ask_to_end(struct link *link, const char *op, int interruptions)
{
    xpc_object_t request = make_request(op, 0);
    xpc_object_t answer = ask_object(link, request, op);

    check(answer == XPC_ERROR_CONNECTION_INTERRUPTED, "%s: the request was not interrupted", op);
    xpc_release(answer);
    xpc_release(request);
    wait_for(link->error, "the interruption");
    check(link->interrupted == interruptions && link->invalid == 0,
          "%s: %d interruptions, %d invalidations, wanted %d and 0", op, link->interrupted,
          link->invalid, interruptions);
}

/* Three messages sent at once after an interruption: one new instance has all of them. */
static pid_t all_answered(struct link *link, pid_t old, const char *after)
{
    enum { MESSAGES = 3 };
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    pid_t pids[MESSAGES];
    /* A block cannot name an array. */
    pid_t *answered = pids;
    int i;

    for (i = 0; i < MESSAGES; i++) {
        xpc_object_t request = make_request("echo", i);
        int number = i;

        pids[i] = 0;
        xpc_connection_send_message_with_reply(
            link->connection, request, NULL, ^(xpc_object_t reply) {
              if (xpc_get_type(reply) == XPC_TYPE_DICTIONARY &&
                  xpc_dictionary_get_int64(reply, "n") == number) {
                  answered[number] = (pid_t)xpc_dictionary_get_int64(reply, "pid");
              }
              dispatch_semaphore_signal(done);
            });
        xpc_release(request);
    }
    for (i = 0; i < MESSAGES; i++) {
        wait_for(done, "a message after an interruption");
    }
    dispatch_release(done);
    for (i = 0; i < MESSAGES; i++) {
        check(pids[i] > 0, "after %s: message %d was lost", after, i);
        check(pids[i] == pids[0] && pids[i] != old,
              "after %s: message %d went to pid %d, not one new", after, i, (int)pids[i]);
    }
    return pids[0];
}

/* ---- launchd's own requests ---- */

struct bundle_request {
    mach_msg_header_t head;
    NDR_record_t ndr;
    char name[128];
    char path[1024];
};

struct bundle_reply {
    mach_msg_header_t head;
    union {
        struct {
            mach_msg_body_t body;
            mach_msg_port_descriptor_t service;
        } port;
        struct {
            NDR_record_t ndr;
            kern_return_t code;
        } error;
        unsigned char room[256];
    } u;
};

/* look_up_bundle with a path of our choice, which libxpc would never send. */
static kern_return_t look_up_bundle(const char *name, const char *path, mach_port_t *service)
{
    union {
        struct bundle_request request;
        struct bundle_reply reply;
    } message;
    mach_port_t reply_port = make_reply_port();
    mach_msg_header_t *head = &message.request.head;
    kern_return_t kr;

    *service = MACH_PORT_NULL;
    check(reply_port != MACH_PORT_NULL, "no reply port");
    memset(&message, 0, sizeof(message));
    head->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    head->msgh_size = sizeof(message.request);
    head->msgh_remote_port = bootstrap_port;
    head->msgh_local_port = reply_port;
    head->msgh_id = LOOK_UP_BUNDLE;
    message.request.ndr = NDR_record;
    snprintf(message.request.name, sizeof(message.request.name), "%s", name);
    snprintf(message.request.path, sizeof(message.request.path), "%s", path);
    kr = mach_msg(head, MACH_SEND_MSG | MACH_RCV_MSG | MACH_RCV_TIMEOUT, head->msgh_size,
                  sizeof(message.reply), reply_port, WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(kr == KERN_SUCCESS, "look_up_bundle: no answer: %#x", (unsigned)kr);
    (void)mach_port_destruct(mach_task_self(), reply_port, 0, 0);
    if ((head->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        *service = message.reply.u.port.service.name;
        return KERN_SUCCESS;
    }
    return message.reply.u.error.code;
}

/* Sends the service a message, which starts it, and waits until its port is gone. */
static void start_and_see_it_refused(mach_port_t service, const char *name)
{
    struct {
        mach_dead_name_notification_t notification;
        mach_msg_max_trailer_t trailer;
    } gone;
    mach_msg_header_t message = {
        .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
        .msgh_size = sizeof(message),
        .msgh_remote_port = service,
        .msgh_id = 1,
    };
    mach_port_t notify = MACH_PORT_NULL;
    mach_port_t previous = MACH_PORT_NULL;
    kern_return_t kr;

    kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &notify);
    check(kr == KERN_SUCCESS, "no port: %d", kr);
    kr = mach_port_request_notification(mach_task_self(), service, MACH_NOTIFY_DEAD_NAME, 1, notify,
                                        MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
    check(kr == KERN_SUCCESS, "%s: cannot watch the port: %d", name, kr);
    kr = mach_msg(&message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(message), 0, MACH_PORT_NULL,
                  WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(kr == KERN_SUCCESS, "%s: cannot send: %#x", name, (unsigned)kr);
    kr = mach_msg(&gone.notification.not_header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(gone),
                  notify, WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(kr == KERN_SUCCESS && gone.notification.not_header.msgh_id == MACH_NOTIFY_DEAD_NAME,
          "%s: the port did not die", name);
    (void)mach_port_mod_refs(mach_task_self(), notify, MACH_PORT_RIGHT_RECEIVE, -1);
}

static void bundle_path(const char *name, char *path, size_t size)
{
    snprintf(path, size, "%s%s.xpc", SERVICES, name);
}

static void expect_unknown(const char *what, const char *name, pid_t target, uint64_t flags)
{
    mach_port_t port = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_look_up2(bootstrap_port, name, &port, target, flags);

    check(kr == BOOTSTRAP_UNKNOWN_SERVICE, "%s of %s gave %d, wanted %d", what, name, kr,
          BOOTSTRAP_UNKNOWN_SERVICE);
}

/* ---- pair ---- */

struct account {
    const char *tag;
    const char *home;
    const char *user;
    const char *shell;
};

/* Tests/images/launchd/etc/passwd */
static const struct account accounts[] = {
    {"root", "/var/root", "root", "/bin/sh"},
    {"user", "/private/tmp", "graphyx", "/usr/bin/false"},
};

/* The value of a variable in the service; it must be there once, or never. */
static const char *variable(xpc_object_t environment, const char *name)
{
    const char *value = NULL;
    size_t length = strlen(name);
    size_t i;

    for (i = 0; i < xpc_array_get_count(environment); i++) {
        const char *entry = xpc_array_get_string(environment, i);

        if (entry != NULL && strncmp(entry, name, length) == 0 && entry[length] == '=') {
            check(value == NULL, "the service has %s twice", name);
            value = entry + length + 1;
        }
    }
    return value;
}

static void expect_variable(xpc_object_t environment, const char *name, const char *want)
{
    const char *got = variable(environment, name);

    check(got != NULL && strcmp(got, want) == 0, "the service has %s=%s, wanted %s", name,
          got != NULL ? got : "(unset)", want);
}

static bool has_group(xpc_object_t list, gid_t group)
{
    size_t i;

    for (i = 0; i < xpc_array_get_count(list); i++) {
        if (xpc_array_get_uint64(list, i) == group) {
            return true;
        }
    }
    return false;
}

static int64_t audit_session(void)
{
    audit_token_t token;
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    kern_return_t kr = task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&token, &count);

    check(kr == KERN_SUCCESS, "no audit token: %d", kr);
    return (int64_t)token.val[TOKEN_ASID];
}

static void check_ids(xpc_object_t who)
{
    xpc_object_t list = xpc_dictionary_get_array(who, "groups");
    gid_t groups[64];
    char text[256] = "";
    int count = getgroups(64, groups);
    int i;

    check(xpc_dictionary_get_uint64(who, "uid") == getuid() &&
              xpc_dictionary_get_uint64(who, "euid") == geteuid(),
          "the service has uid %llu", xpc_dictionary_get_uint64(who, "uid"));
    check(xpc_dictionary_get_uint64(who, "gid") == getgid() &&
              xpc_dictionary_get_uint64(who, "egid") == getegid(),
          "the service has gid %llu", xpc_dictionary_get_uint64(who, "gid"));
    check(count >= 0 && list != NULL && xpc_array_get_count(list) == (size_t)count,
          "the service has %zu groups, wanted %d", list != NULL ? xpc_array_get_count(list) : 0,
          count);
    for (i = 0; i < count; i++) {
        size_t used = strlen(text);

        check(has_group(list, groups[i]), "the service is not in group %u", (unsigned)groups[i]);
        snprintf(text + used, sizeof(text) - used, "%s%u", i > 0 ? "," : "", (unsigned)groups[i]);
    }
    say("the service has the client's ids: uid=%u gid=%u groups=%s", (unsigned)getuid(),
        (unsigned)getgid(), text);
}

static void check_environment(xpc_object_t who, const struct account *account)
{
    xpc_object_t environment = xpc_dictionary_get_array(who, "environment");
    const char *cwd = xpc_dictionary_get_string(who, "cwd");
    char names[512] = "";
    size_t i;

    check(environment != NULL, "the service told no environment");
    check(getenv("CLIENT_MARK") != NULL, "the client has no variable of its own to pass on");
    check(variable(environment, "CLIENT_MARK") == NULL, "the service has a variable of the client");
    expect_variable(environment, "XPC_SERVICE_NAME", ECHO);
    expect_variable(environment, "SERVICE_MARK", "from the bundle");
    expect_variable(environment, "HOME", account->home);
    expect_variable(environment, "USER", account->user);
    expect_variable(environment, "LOGNAME", account->user);
    expect_variable(environment, "SHELL", account->shell);
    for (i = 0; i < xpc_array_get_count(environment); i++) {
        const char *entry = xpc_array_get_string(environment, i);
        size_t used = strlen(names);

        snprintf(names + used, sizeof(names) - used, " %.*s", (int)strcspn(entry, "="), entry);
    }
    check(cwd != NULL && strcmp(cwd, "/") == 0, "the service runs in %s",
          cwd != NULL ? cwd : "(unknown)");
    check(xpc_dictionary_get_bool(who, "leader"), "the service leads no session of its own");
    check(xpc_dictionary_get_bool(who, "null-stdio"), "the service's streams are not /dev/null");
    check(xpc_dictionary_get_int64(who, "open-files") == 0,
          "the service began with %lld open files", xpc_dictionary_get_int64(who, "open-files"));
    say("the service's environment is its own:%s", names);
}

/* Five starts, the most launchd allows at once (ADR-260). */
static pid_t check_restarts(struct link *link, pid_t first)
{
    pid_t killed;
    pid_t crashed;
    pid_t left;
    char path[256];

    check(kill(first, SIGKILL) == 0, "cannot kill the service: %d", errno);
    wait_for(link->error, "the interruption");
    check(link->interrupted == 1 && link->invalid == 0, "kill: %d interruptions, %d invalidations",
          link->interrupted, link->invalid);
    killed = all_answered(link, first, "kill");
    ask_to_end(link, "crash", 2);
    crashed = all_answered(link, killed, "crash");
    ask_to_end(link, "die-next", 3);
    left = all_answered(link, crashed, "an instance that read nothing");
    snprintf(path, sizeof(path), "/private/tmp/die-next-%s-%u", ECHO, (unsigned)getuid());
    check(access(path, F_OK) != 0 && errno == ENOENT, "no instance ended before it read");
    check(link->interrupted == 3 && link->invalid == 0, "%d interruptions, %d invalidations",
          link->interrupted, link->invalid);
    say("restarts: pids %d %d %d %d, 3 interruptions, no message lost", (int)first, (int)killed,
        (int)crashed, (int)left);
    return left;
}

static int64_t look_up_inside(struct link *link, const char *name)
{
    xpc_object_t request = make_request("lookup", 0);
    xpc_object_t answer;
    int64_t result;

    xpc_dictionary_set_string(request, "name", name);
    answer = ask_object(link, request, "lookup");
    check(xpc_get_type(answer) == XPC_TYPE_DICTIONARY, "lookup was answered by an error");
    result = xpc_dictionary_get_int64(answer, "result");
    xpc_release(answer);
    xpc_release(request);
    return result;
}

static void run_pair(const char *me, const char *other)
{
    const struct account *account = strcmp(me, "root") == 0 ? &accounts[0] : &accounts[1];
    struct link link;
    struct link second;
    xpc_object_t answer;
    char marker[64];
    char text[64];
    int client = 0;
    int service = 0;
    pid_t pid;

    link_open(&link, ECHO);
    pid = ask_pid(&link, "bundle");
    check(pid != getpid(), "the client answered itself");
    say("client %d has a reply of its service %d", (int)getpid(), (int)pid);

    answer = ask(&link, "who");
    check_ids(answer);
    check_environment(answer, account);
    check(xpc_dictionary_get_int64(answer, "asid") != audit_session(),
          "the service is in the client's audit session %lld", audit_session());
    say("the service's audit session is new: %lld, the client's %lld",
        xpc_dictionary_get_int64(answer, "asid"), audit_session());
    xpc_release(answer);

    pid = check_restarts(&link, pid);

    link_open(&second, ECHO);
    check(ask_pid(&second, "bundle") == pid, "a second connection went to another instance");
    check(look_up_inside(&link, SYSTEM_NAME) == KERN_SUCCESS, "the service sees no system name");
    check(look_up_inside(&link, ECHO) == BOOTSTRAP_UNKNOWN_SERVICE,
          "the service found a name of its client's domain");

    snprintf(marker, sizeof(marker), "xpc-pair-%s", me);
    snprintf(text, sizeof(text), "%d %d\n", (int)getpid(), (int)pid);
    mark_done_with(marker, text);
    snprintf(marker, sizeof(marker), "xpc-pair-%s", other);
    wait_marker(marker);
    check(marker_read(marker, text, sizeof(text)) == 0 &&
              sscanf(text, "%d %d", &client, &service) == 2,
          "cannot read the other client's marker");
    check(client != getpid() && service != pid, "both clients have the service %d", (int)pid);

    /* The outsider has done its worst by then, and the other client is there still. */
    wait_marker("xpc-outsider");
    answer = ask(&link, "peers");
    check((pid_t)xpc_dictionary_get_int64(answer, "pid") == pid, "another instance answers");
    check(xpc_dictionary_get_int64(answer, "peers") == 2 &&
              xpc_dictionary_get_int64(answer, "strangers") == 0,
          "the service has %lld connections, %lld messages of others",
          xpc_dictionary_get_int64(answer, "peers"), xpc_dictionary_get_int64(answer, "strangers"));
    xpc_release(answer);
    check(link.interrupted == 3 && link.invalid == 0 && second.interrupted == 0 &&
              second.invalid == 0,
          "the connections were disturbed");
    say("service %d has only its client's 2 connections, the other client has %d", (int)pid,
        service);
}

/* ---- outsider ---- */

static void run_outsider(void)
{
    static const char *const clients[] = {"root", "user"};
    struct watch watches[2];
    struct link link;
    mach_port_t service = MACH_PORT_NULL;
    char path[256];
    kern_return_t kr;
    int i;

    for (i = 0; i < 2; i++) {
        char marker[64];
        char text[64];
        int client = 0;
        int pid = 0;

        snprintf(marker, sizeof(marker), "xpc-pair-%s", clients[i]);
        wait_marker(marker);
        check(marker_read(marker, text, sizeof(text)) == 0 &&
                  sscanf(text, "%d %d", &client, &pid) == 2,
              "cannot read %s", marker);
        expect_unknown("a look-up with the client's pid", ECHO, client, BOOTSTRAP_PER_PID_SERVICE);
        expect_unknown("a look-up with the client's pid and no flag", ECHO, client, 0);
        expect_unknown("a look-up with the service's pid", ECHO, pid, BOOTSTRAP_PER_PID_SERVICE);
        watch_open(&watches[i]);
        check(watch_add(&watches[i], pid), "the service of the %s client is gone", clients[i]);
    }
    expect_unknown("a plain look-up", ECHO, 0, 0);
    expect_unknown("a privileged look-up", ECHO, 0, BOOTSTRAP_PRIVILEGED_SERVER);
    expect_unknown("a look-up of its own", ECHO, 0, BOOTSTRAP_PER_PID_SERVICE);
    say("no look-up finds the service of another client");

    bundle_path(ECHO, path, sizeof(path));
    kr = look_up_bundle(ECHO, path, &service);
    check(kr == KERN_SUCCESS, "look_up_bundle gave %d", kr);
    start_and_see_it_refused(service, ECHO);
    (void)mach_port_deallocate(mach_task_self(), service);
    kr = look_up_bundle(ECHO, path, &service);
    check(kr == BOOTSTRAP_UNKNOWN_SERVICE, "look_up_bundle after a refusal gave %d", kr);
    link_open(&link, ECHO);
    wait_for(link.error, "the end of a connection to a bundle of others");
    check(link.invalid == 1 && link.interrupted == 0, "a connection to a bundle of others lives");
    say("the path of another program's bundle is refused");

    mark_done("xpc-outsider");
    for (i = 0; i < 2; i++) {
        watch_all_end(&watches[i], "the service of a client that exited");
        say("the service of the %s client ended with it", clients[i]);
    }
}

/* ---- bad ---- */

static void run_bad(void)
{
    static const char *const names[] = {
        "org.graphyx.bundle.wrong-id", "org.graphyx.bundle.link",   "org.graphyx.bundle.open",
        "org.graphyx.bundle.damaged",  "org.graphyx.bundle.system",
    };
    enum { COUNT = sizeof(names) / sizeof(names[0]) };
    struct link links[COUNT];
    int i;

    for (i = 0; i < COUNT; i++) {
        xpc_object_t request = make_request("echo", 0);

        link_open(&links[i], names[i]);
        xpc_connection_send_message(links[i].connection, request);
        xpc_release(request);
    }
    for (i = 0; i < COUNT; i++) {
        mach_port_t service = MACH_PORT_NULL;
        char path[256];
        kern_return_t kr;

        wait_for(links[i].error, names[i]);
        check(links[i].invalid == 1 && links[i].interrupted == 0,
              "%s: %d invalidations, %d interruptions", names[i], links[i].invalid,
              links[i].interrupted);
        /* When libxpc itself found nothing to run, launchd has not seen the bundle yet. */
        bundle_path(names[i], path, sizeof(path));
        kr = look_up_bundle(names[i], path, &service);
        if (kr == KERN_SUCCESS) {
            start_and_see_it_refused(service, names[i]);
            (void)mach_port_deallocate(mach_task_self(), service);
            kr = look_up_bundle(names[i], path, &service);
        }
        check(kr == BOOTSTRAP_UNKNOWN_SERVICE, "%s: look_up_bundle after the refusal gave %d",
              names[i], kr);
        say("%s is refused for good", names[i]);
    }
}

/* ---- twin ---- */

static void run_twin(void)
{
    struct link plain;
    struct link bundled;
    struct link own;
    struct link privileged;
    xpc_object_t answer;
    pid_t job;
    pid_t service;
    pid_t next;

    /* Nothing private is there yet. */
    link_open_mach(&plain, TWIN, 0);
    job = ask_pid(&plain, "system");
    say("a job named as its Mach service serves with xpc_main");

    link_open(&bundled, TWIN);
    service = ask_pid(&bundled, "bundle");
    check(service != job, "one process has both roles");
    answer = ask(&bundled, "who");
    check(xpc_dictionary_get_int64(answer, "asid") == audit_session(),
          "JoinExistingSession: the service is in session %lld, the client in %lld",
          xpc_dictionary_get_int64(answer, "asid"), audit_session());
    xpc_release(answer);
    say("JoinExistingSession: the service is in the client's session");

    link_open_mach(&own, TWIN, 0);
    check(ask_pid(&own, "bundle") == service, "a plain look-up missed the private name");
    link_open_mach(&privileged, TWIN, XPC_CONNECTION_MACH_SERVICE_PRIVILEGED);
    check(ask_pid(&privileged, "system") == job, "a privileged look-up missed the system's name");
    say("a plain look-up finds the private name, a privileged one the system's");

    ask_to_end(&plain, "crash", 1);
    wait_for(privileged.error, "the interruption of the other connection");
    next = all_answered(&plain, job, "crash");
    check(ask_pid(&privileged, "system") == next, "two instances of one job");
    check(plain.interrupted == 1 && plain.invalid == 0 && privileged.interrupted == 1 &&
              privileged.invalid == 0,
          "the job's end came more than once");
    check(ask_pid(&bundled, "bundle") == service && bundled.interrupted == 0 &&
              own.interrupted == 0,
          "the private service felt the job's end");
    say("a restart of the job interrupts its clients once: pids %d %d", (int)job, (int)next);

    ask_to_end(&bundled, "exit", 1);
    next = all_answered(&bundled, service, "exit");
    wait_for(own.error, "the interruption of the other connection");
    check(ask_pid(&own, "bundle") == next && own.interrupted == 1,
          "two instances of one private service");
    say("a private service that exits is started again: pids %d %d", (int)service, (int)next);
}

/* ---- exec ---- */

static void run_exec(void)
{
    char pid[16];
    char *arguments[] = {"client", "exec-after", pid, NULL};
    struct link link;

    /* Until then ECHO may be told to die by another client of the same user. */
    wait_marker("xpc-pair-root");
    link_open(&link, ECHO);
    snprintf(pid, sizeof(pid), "%d", (int)ask_pid(&link, "bundle"));
    execv(CLIENT, arguments);
    check(false, "exec: %d", errno);
}

static void run_exec_after(pid_t before)
{
    struct watch watch;
    struct link link;
    pid_t pid;

    watch_open(&watch);
    (void)watch_add(&watch, before);
    expect_unknown("a look-up after exec", ECHO, 0, BOOTSTRAP_PER_PID_SERVICE);
    link_open(&link, ECHO);
    pid = ask_pid(&link, "bundle");
    check(pid != before, "the service %d survived its client's exec", (int)pid);
    watch_all_end(&watch, "the service of a client that called exec");
    say("exec: a new domain with service %d, and %d ended", (int)pid, (int)before);
}

/* ---- hand ---- */

/* Runs a program with its output in a pipe, and reads that to the end. */
static pid_t spawn_piped(const char *path, char *const *arguments, char *const *environment,
                         int *from)
{
    posix_spawn_file_actions_t actions;
    int pipes[2];
    pid_t pid = 0;
    int error;

    check(pipe(pipes) == 0, "pipe: %d", errno);
    check(posix_spawn_file_actions_init(&actions) == 0, "no memory for a spawn");
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipes[0]);
    posix_spawn_file_actions_addclose(&actions, pipes[1]);
    error = posix_spawn(&pid, path, &actions, NULL, arguments, environment);
    check(error == 0, "cannot run %s: %d", path, error);
    posix_spawn_file_actions_destroy(&actions);
    close(pipes[1]);
    *from = pipes[0];
    return pid;
}

static int read_and_reap(pid_t pid, int from, char *text, size_t size)
{
    size_t used = 0;
    ssize_t n;
    int status = 0;

    while (used < size - 1 && (n = read(from, text + used, size - 1 - used)) != 0) {
        if (n < 0) {
            check(errno == EINTR, "read: %d", errno);
            continue;
        }
        used += (size_t)n;
    }
    text[used] = '\0';
    close(from);
    while (waitpid(pid, &status, 0) < 0) {
        check(errno == EINTR, "waitpid: %d", errno);
    }
    return status;
}

static void run_by_hand(char *const *environment, const char *what)
{
    char *arguments[] = {"launchd-service", NULL};
    char text[1024];
    int from = -1;
    pid_t pid = spawn_piped(SERVICE_PROGRAM, arguments, environment, &from);
    int status = read_and_reap(pid, from, text, sizeof(text));
    char *end = strchr(text, '\n');

    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "%s: status %#x", what,
          (unsigned)status);
    check(end != NULL && end != text && end[1] == '\0', "%s: not one line: [%s]", what, text);
    *end = '\0';
    say("%s: aborted after [%s]", what, text);
}

static void run_hand(void)
{
    char *none[] = {"PATH=/usr/bin:/bin", NULL};
    char *borrowed[] = {"PATH=/usr/bin:/bin", "XPC_SERVICE_NAME=" ECHO, NULL};
    const char *name = getenv("XPC_SERVICE_NAME");

    check(name != NULL && strcmp(name, "org.graphyx.xpc-hand") == 0,
          "XPC_SERVICE_NAME of a job is %s", name != NULL ? name : "(unset)");
    say("XPC_SERVICE_NAME of a job is its label");
    run_by_hand(none, "xpc_main without a name");
    run_by_hand(borrowed, "xpc_main with the name of others");
}

/* ---- many ---- */

static void run_once(void)
{
    uint64_t before = now_us();
    struct link link;
    pid_t pid;

    link_open(&link, ECHO);
    pid = ask_pid(&link, "bundle");
    printf("%d %llu\n", (int)pid, now_us() - before);
    fflush(stdout);
}

/* Runs clients at the same time until they and their services are gone. Returns
 * the sum of the times to the first answer. */
static uint64_t run_clients(int count)
{
    char *arguments[] = {"client", "once", NULL};
    struct watch watch;
    pid_t clients[BATCH];
    int from[BATCH];
    pid_t services[BATCH];
    uint64_t total = 0;
    int i;
    int k;

    watch_open(&watch);
    for (i = 0; i < count; i++) {
        clients[i] = spawn_piped(CLIENT, arguments, environ, &from[i]);
    }
    for (i = 0; i < count; i++) {
        char text[512];
        unsigned long long us = 0;
        int service = 0;
        int status = read_and_reap(clients[i], from[i], text, sizeof(text));

        check(status == 0 && sscanf(text, "%d %llu", &service, &us) == 2, "a client failed: [%s]",
              text);
        services[i] = service;
        for (k = 0; k < i; k++) {
            check(services[k] != service, "two clients had the service %d", service);
        }
        (void)watch_add(&watch, service);
        total += us;
    }
    watch_all_end(&watch, "the service of a client that exited");
    return total;
}

static void run_batches(int count)
{
    int left;

    for (left = count; left > 0; left -= BATCH) {
        (void)run_clients(left < BATCH ? left : BATCH);
    }
}

static void check_usage(void)
{
    task_t launchd = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), 1, &launchd);
    unsigned ports_before = 0;
    unsigned ports_after = 0;
    uint64_t memory_before = 0;
    uint64_t memory_after = 0;
    bool stable = false;
    int tries;

    check(kr == KERN_SUCCESS, "task_for_pid: %d", kr);
    /* launchd's tables and heap reach the size they need for a batch. */
    run_batches(WARM_UP);
    check(task_usage(launchd, &ports_before, &memory_before) == 0, "cannot measure launchd");
    run_batches(CLIENTS);
    /* The last services have ended, but launchd may not have reaped them yet. */
    for (tries = 0; tries < WAIT_SECONDS && !stable; tries++) {
        if (tries > 0) {
            usleep(100000);
        }
        check(task_usage(launchd, &ports_after, &memory_after) == 0, "cannot measure launchd");
        stable = ports_after <= ports_before + PORT_SLACK &&
                 memory_after <= memory_before + MEMORY_SLACK;
    }
    say("launchd after %d clients: ports %u -> %u, memory %llu -> %llu", CLIENTS, ports_before,
        ports_after, memory_before, memory_after);
    check(stable, "launchd grew");
    say("launchd's ports and memory are back");
    (void)mach_port_deallocate(mach_task_self(), launchd);
}

static void measure(void)
{
    struct link link;
    uint64_t begin;
    uint64_t look_up;
    uint64_t round_trip;
    uint64_t start = 0;
    int i;

    begin = now_us();
    for (i = 0; i < ROUNDS; i++) {
        mach_port_t port = MACH_PORT_NULL;
        kern_return_t kr = bootstrap_look_up(bootstrap_port, TWIN, &port);

        check(kr == KERN_SUCCESS, "look-up: %d", kr);
        (void)mach_port_deallocate(mach_task_self(), port);
    }
    look_up = (now_us() - begin) / ROUNDS;
    for (i = 0; i < STARTS; i++) {
        start += run_clients(1);
    }
    link_open(&link, ECHO);
    (void)ask_pid(&link, "bundle");
    begin = now_us();
    for (i = 0; i < ROUNDS; i++) {
        (void)ask_pid(&link, "bundle");
    }
    round_trip = (now_us() - begin) / ROUNDS;
    say("times: look-up %llu us, first message with start %llu us, round trip %llu us", look_up,
        start / STARTS, round_trip);
}

static void run_many(void)
{
    /* Everything else that makes launchd work, but for the jobs that crash for ever. */
    static const char *const others[] = {
        "xpc-root",     "xpc-user",   "xpc-watch",  "xpc-bad",    "xpc-twin",
        "xpc-exec",     "xpc-hand",   "keys",       "reader",     "mach-start",
        "mach-lookups", "mach-queue", "mach-wrong", "mach-die-2", "mach-register",
    };
    size_t i;

    for (i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        wait_marker(others[i]);
    }
    check_usage();
    measure();
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    static char name[64];

    if (strcmp(mode, "pair") == 0 && argc > 3) {
        snprintf(name, sizeof(name), "xpc-%s", argv[2]);
    }
    else if (strcmp(mode, "outsider") == 0) {
        snprintf(name, sizeof(name), "xpc-watch");
    }
    else if (strcmp(mode, "exec-after") == 0) {
        snprintf(name, sizeof(name), "xpc-exec");
    }
    else {
        snprintf(name, sizeof(name), "xpc-%s", mode);
    }
    tag = name;

    if (strcmp(mode, "once") == 0) {
        run_once();
        return 0;
    }
    if (strcmp(mode, "exec-after") != 0) {
        wait_marker("mach-bad");
    }
    if (strcmp(mode, "pair") == 0 && argc > 3) {
        run_pair(argv[2], argv[3]);
    }
    else if (strcmp(mode, "outsider") == 0) {
        run_outsider();
    }
    else if (strcmp(mode, "bad") == 0) {
        run_bad();
    }
    else if (strcmp(mode, "twin") == 0) {
        run_twin();
    }
    else if (strcmp(mode, "exec") == 0) {
        run_exec();
    }
    else if (strcmp(mode, "exec-after") == 0 && argc > 2) {
        run_exec_after((pid_t)atoi(argv[2]));
    }
    else if (strcmp(mode, "hand") == 0) {
        run_hand();
    }
    else if (strcmp(mode, "many") == 0) {
        run_many();
    }
    else {
        check(false, "unknown mode %s", mode);
    }
    mark_done(name);
    return 0;
}
