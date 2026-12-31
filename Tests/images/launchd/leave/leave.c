/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The test of how jobs and the machine end.
 *   leave                the job: ends jobs that are busy, clean and idle, has the shutdown
 *                        refused to an ordinary user, and loads the jobs that the shutdown at
 *                        the end of the whole test will meet
 *   run <what>           the program of those jobs:
 *                        idle   answers messages, and ends when there are none
 *                        clean  is not busy: it never sees a SIGTERM
 *                        busy   finishes its work after SIGTERM
 *                        after  has a service that the busy one asks for during the shutdown
 *   user <program> ...   runs the program as an ordinary user
 * It writes in the file system that the control job has mounted at /private/var/db, and
 * is started by the demand job.
 */

#include "../shared/guest.h"
#include "../shared/test.h"

#include <errno.h>
#include <fcntl.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

#define LAUNCHCTL "/bin/launchctl"
#define SELF "/bin/launchd-leave"
#define PLACE "/private/var/db/leave"
#define PREFIX "org.graphyx.leave."
#define USER 1001

/* Around TimeOut of the idle job: some find it, some meet it as it leaves, some start it. */
#define ROUNDS 12

extern char **environ;

static char printed[16384];

/* ---- the jobs ---- */

static void answer_messages(xpc_connection_t peer)
{
    xpc_connection_set_event_handler(peer, ^(xpc_object_t event) {
      xpc_object_t reply;

      if (xpc_get_type(event) != XPC_TYPE_DICTIONARY) {
          return;
      }
      reply = xpc_dictionary_create_reply(event);
      check(reply != NULL, "idle: no reply");
      xpc_dictionary_set_int64(reply, "pid", getpid());
      xpc_connection_send_message(peer, reply);
      xpc_release(reply);
    });
    xpc_connection_resume(peer);
}

/* The pid of the job, for the others. */
static void write_pid(const char *what)
{
    char path[128];
    char text[32];
    int fd;

    snprintf(path, sizeof(path), PLACE "/%s.pid", what);
    snprintf(text, sizeof(text), "%d\n", (int)getpid());
    fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    check(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text), "%s: cannot write",
          what);
    close(fd);
}

static void see_term(const char *what)
{
    dispatch_source_t source =
        dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());

    signal(SIGTERM, SIG_IGN);
    dispatch_source_set_event_handler(source, ^{
      mach_port_t port = MACH_PORT_NULL;

      if (strcmp(what, "busy") != 0) {
          check(false, "%s: SIGTERM came to a clean job", what);
      }
      /* More work than a process gets that nobody waits for; and a start that is refused. */
      if (bootstrap_look_up(bootstrap_port, (char *)(uintptr_t)PREFIX "after", &port) ==
          KERN_SUCCESS) {
          mach_msg_header_t message = {
              .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
              .msgh_size = sizeof(message),
              .msgh_remote_port = port,
              .msgh_id = 1,
          };

          (void)mach_msg(&message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(message), 0,
                         MACH_PORT_NULL, 1000, MACH_PORT_NULL);
      }
      sleep(2);
      write_pid("work");
      say("busy: %d has finished its work after SIGTERM", (int)getpid());
      /* The kernel ends it here. */
      xpc_transaction_end();
      sleep(5);
      check(false, "busy: still there after its last transaction");
    });
    dispatch_resume(source);
}

static void run(const char *what)
{
    if (strcmp(what, "idle") == 0) {
        xpc_main(answer_messages);
    }
    if (strcmp(what, "after") == 0) {
        check(false, "a job was started during the shutdown");
    }
    if (strcmp(what, "busy") == 0) {
        xpc_transaction_begin();
    }
    see_term(what);
    write_pid(what);
    dispatch_main();
}

/* ---- the test ---- */

static int run_program(const char *path, char *const *arguments)
{
    int from = -1;
    pid_t pid = spawn_piped(path, arguments, environ, &from);
    int status = read_and_reap(pid, from, printed, sizeof(printed));

    check(WIFEXITED(status), "%s: status %#x [%.300s]", path, (unsigned)status, printed);
    return WEXITSTATUS(status);
}

static void launchctl(const char *command, const char *target)
{
    char *arguments[] = {"launchctl", (char *)(uintptr_t)command, NULL, NULL, NULL};
    int status;

    if (strcmp(command, "bootstrap") == 0) {
        arguments[2] = "system";
    }
    else if (strcmp(command, "kickstart") == 0) {
        arguments[2] = "-k";
    }
    arguments[arguments[2] != NULL ? 3 : 2] = (char *)(uintptr_t)target;
    status = run_program(LAUNCHCTL, arguments);
    check(status == 0, "launchctl %s %s: %d [%.300s]", command, target, status, printed);
}

static void load(const char *what, const char *keys)
{
    char path[128];
    FILE *file;

    snprintf(path, sizeof(path), PLACE "/%s.plist", what);
    file = fopen(path, "w");
    check(file != NULL, "cannot write %s: %d", path, errno);
    fprintf(file,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
            "<key>Label</key><string>" PREFIX "%s</string>"
            "<key>ProgramArguments</key><array><string>" SELF "</string><string>run</string>"
            "<string>%s</string></array>"
            "<key>StandardOutPath</key><string>/dev/console</string>"
            "<key>ThrottleInterval</key><integer>1</integer>%s</dict></plist>\n",
            what, what, keys);
    check(fclose(file) == 0, "cannot write %s", path);
    launchctl("bootstrap", path);
}

/* The last pid that the job wrote, once it wrote `count` of them. */
static pid_t wait_pid(const char *what, int count)
{
    char path[128];

    snprintf(path, sizeof(path), PLACE "/%s.pid", what);
    for (int tries = 0; tries < WAIT_SECONDS * 20; tries++) {
        FILE *file = fopen(path, "r");
        char line[32];
        int lines = 0;
        int pid = 0;

        while (file != NULL && fgets(line, sizeof(line), file) != NULL) {
            lines++;
            pid = atoi(line);
        }
        if (file != NULL) {
            fclose(file);
        }
        check(lines <= count, "%s: %d runs, not %d", what, lines, count);
        if (lines == count) {
            return pid;
        }
        usleep(50000);
    }
    check(false, "%s: no run %d", what, count);
    return 0;
}

/* The pid of the job that answers a new client. */
static pid_t ask_idle(void)
{
    xpc_connection_t connection =
        xpc_connection_create_mach_service(PREFIX "idle", dispatch_get_global_queue(0, 0), 0);
    xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t reply;
    pid_t pid;

    xpc_connection_set_event_handler(connection, ^(xpc_object_t event) {
      (void)event;
    });
    xpc_connection_resume(connection);
    reply = xpc_connection_send_message_with_reply_sync(connection, message);
    check(xpc_get_type(reply) == XPC_TYPE_DICTIONARY, "idle: a message was lost: %s",
          xpc_get_type(reply) == XPC_TYPE_ERROR
              ? xpc_dictionary_get_string(reply, XPC_ERROR_KEY_DESCRIPTION)
              : "?");
    pid = (pid_t)xpc_dictionary_get_int64(reply, "pid");
    xpc_release(reply);
    xpc_release(message);
    xpc_connection_cancel(connection);
    xpc_release(connection);
    return pid;
}

static void wait_gone(pid_t pid)
{
    for (int tries = 0; tries < WAIT_SECONDS * 20; tries++) {
        if (kill(pid, 0) != 0) {
            check(errno == ESRCH, "kill(%d, 0): %d", (int)pid, errno);
            return;
        }
        usleep(50000);
    }
    check(false, "%d is still there", (int)pid);
}

static void test_idle(void)
{
    pid_t first;
    pid_t pid;
    int starts = 0;

    load("idle", "<key>EnableTransactions</key><true/><key>TimeOut</key><integer>1</integer>"
                 "<key>MachServices</key><dict><key>" PREFIX "idle</key><true/></dict>");
    first = ask_idle();
    wait_gone(first);
    launchctl("print", "system/" PREFIX "idle");
    check(strstr(printed, "exited with status 0") != NULL, "idle: it did not end by itself: %.900s",
          printed);
    pid = ask_idle();
    check(pid != first, "idle: the pid is the old one");
    for (int i = 0; i < ROUNDS; i++) {
        pid_t now;

        usleep(800000 + arc4random_uniform(400000));
        now = ask_idle();
        starts += now != pid;
        pid = now;
    }
    wait_gone(pid);
    launchctl("bootout", "system/" PREFIX "idle");
    say("an idle job ends after TimeOut, and the next message starts it: pids %d %d, %d starts for "
        "%d late messages",
        (int)first, (int)pid, starts, ROUNDS);
}

static void test_busy(void)
{
    pid_t clean;
    pid_t busy;
    pid_t next;

    load("clean", "<key>EnableTransactions</key><true/><key>RunAtLoad</key><true/>");
    clean = wait_pid("clean", 1);
    launchctl("kickstart", "system/" PREFIX "clean");
    next = wait_pid("clean", 2);
    check(kill(clean, 0) != 0 && errno == ESRCH, "clean: %d is still there", (int)clean);
    launchctl("print", "system/" PREFIX "clean");
    check(strstr(printed, "SIGKILL") != NULL, "clean: not ended by SIGKILL: %.900s", printed);
    say("a clean job is ended at once: pids %d %d", (int)clean, (int)next);

    load("busy", "<key>EnableTransactions</key><true/><key>RunAtLoad</key><true/>");
    busy = wait_pid("busy", 1);
    launchctl("kickstart", "system/" PREFIX "busy");
    next = wait_pid("busy", 2);
    check(wait_pid("work", 1) == busy, "busy: another one worked");
    check(kill(busy, 0) != 0 && errno == ESRCH, "busy: %d is still there", (int)busy);
    say("a busy job finishes its work first: pids %d %d", (int)busy, (int)next);
}

static void test_user(void)
{
    char *shutdown[] = {"launchd-leave", "user", "/sbin/shutdown", "-h", "now", NULL};
    char *reboot[] = {"launchd-leave", "user", "/sbin/reboot", NULL};
    char *halt[] = {"launchd-leave", "user", "/sbin/halt", NULL};
    char *control[] = {"launchd-leave", "user", LAUNCHCTL, "reboot", NULL};
    char *const *const programs[] = {shutdown, reboot, halt, control};

    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        int status = run_program(SELF, programs[i]);

        check(status != 0 && status != 127 && printed[0] != '\0', "%s as a user: %d [%.300s]",
              programs[i][2], status, printed);
    }
    launchctl("print", "system/org.graphyx.leave");
    say("an ordinary user ends the machine with none of 4 programs");
}

int main(int argc, char **argv)
{
    test_name = "leave";
    if (argc > 2 && strcmp(argv[1], "run") == 0) {
        run(argv[2]);
        return 0;
    }
    if (argc > 2 && strcmp(argv[1], "user") == 0) {
        if (setgid(USER) != 0 || setgroups(0, NULL) != 0 || setuid(USER) != 0) {
            _exit(127);
        }
        execv(argv[2], argv + 2);
        _exit(127);
    }
    check(mkdir(PLACE, 0755) == 0, "cannot make " PLACE ": %d", errno);
    test_idle();
    test_busy();
    test_user();
    /* The clean and the busy job go on, and the shutdown ends them. */
    load("after", "<key>MachServices</key><dict><key>" PREFIX "after</key><true/></dict>");
    mark_done("leave");
    return 0;
}
