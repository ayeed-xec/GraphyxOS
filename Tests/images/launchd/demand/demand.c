/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The test of what starts a job: sockets, paths, queues, times, mounts and other jobs.
 *   demand               the job: makes the property lists, loads them, and makes each of
 *                        the things happen
 *   run <name> <what>    the program of those jobs: writes that it ran, then does <what>:
 *                        exit, crash, stay, echo (answers on its sockets), eat (removes one
 *                        file of its queue)
 * It writes in the file system that the control job has mounted at /private/var/db, and
 * is started by that job when its own measurements are done.
 */

#include "../shared/guest.h"
#include "../shared/test.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <launch.h>
#include <poll.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/activity.h>
#include <xpc/private.h>
#include <xpc/xpc.h>

#define LAUNCHCTL "/bin/launchctl"
#define SELF "/bin/launchd-demand"
#define PLACE "/private/var/db/demand"
#define PREFIX "org.graphyx.demand."
#define USER 1001

#define CROWD 1000
#define CROWD_TIMERS 500
#define CALLS 2000
/* As in the control job: what one thing leaves behind shows a thousand times. */
#define PORT_SLACK 8
#define MEMORY_SLACK 262144

extern char **environ;

static char printed[65536];

/* ---- the jobs ---- */

static void ran(const char *name)
{
    char path[128];
    char line[64];
    int fd;

    snprintf(path, sizeof(path), PLACE "/%s.ran", name);
    snprintf(line, sizeof(line), "%d %llu\n", (int)getpid(), now_us() / 1000);
    fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0666);
    check(fd >= 0 && write(fd, line, strlen(line)) == (ssize_t)strlen(line), "%s: cannot write",
          name);
    close(fd);
}

/* How often the job ran, and the pid and the time in ms of its last run. */
static int runs(const char *name, long *pid, unsigned long long *when)
{
    char path[128];
    char line[64];
    FILE *file;
    int count = 0;

    snprintf(path, sizeof(path), PLACE "/%s.ran", name);
    file = fopen(path, "r");
    if (file == NULL) {
        return 0;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        long p = 0;
        unsigned long long w = 0;

        if (sscanf(line, "%ld %llu", &p, &w) == 2) {
            count++;
            if (pid != NULL) {
                *pid = p;
            }
            if (when != NULL) {
                *when = w;
            }
        }
    }
    fclose(file);
    return count;
}

/* Waits for the run after the first `before`, and returns how many there are. */
static int wait_run(const char *name, int before)
{
    for (int tries = 0; tries < WAIT_SECONDS * 20; tries++) {
        int count = runs(name, NULL, NULL);

        if (count > before) {
            return count;
        }
        usleep(50000);
    }
    check(false, "%s: no run after %d", name, before);
    return 0;
}

static void answer(void)
{
    int *sockets = NULL;
    size_t count = 0;
    int error = launch_activate_socket("Listeners", &sockets, &count);
    int again;
    int *none = NULL;
    size_t nothing = 0;

    check(error == 0 && count > 0, "launch_activate_socket: %d, %zu", error, count);
    again = launch_activate_socket("Listeners", &none, &nothing);
    check(again == EALREADY && none == NULL, "a second time: %d", again);
    again = launch_activate_socket("Nobody", &none, &nothing);
    check(again == ENOENT && none == NULL, "a name that is not there: %d", again);
    for (;;) {
        struct pollfd ready = {.fd = sockets[0], .events = POLLIN};
        char text[64];
        ssize_t n;
        int fd;

        /* What came before it ended starts it again: nothing may be lost. */
        if (poll(&ready, 1, 500) <= 0) {
            break;
        }
        fd = accept(sockets[0], NULL, NULL);
        if (fd < 0) {
            continue;
        }
        n = read(fd, text, sizeof(text));
        if (n > 0) {
            snprintf(text, sizeof(text), "%d", (int)getpid());
            (void)write(fd, text, strlen(text));
        }
        close(fd);
    }
    free(sockets);
}

static void eat(const char *name)
{
    char path[1024];
    struct dirent *entry;
    DIR *directory;

    snprintf(path, sizeof(path), PLACE "/%s", name);
    directory = opendir(path);
    check(directory != NULL, "no queue %s", path);
    while ((entry = readdir(directory)) != NULL) {
        if (entry->d_name[0] != '.') {
            snprintf(path, sizeof(path), PLACE "/%s/%s", name, entry->d_name);
            check(unlink(path) == 0, "cannot remove %s: %d", path, errno);
            break;
        }
    }
    closedir(directory);
}

/* What the handler of the activity saw; it runs on a thread of libxpc. */
static _Atomic int handler_state = -1;

static void wait_state(int state)
{
    for (int tries = 0; tries < WAIT_SECONDS * 100 && handler_state != state; tries++) {
        usleep(10000);
    }
    check(handler_state == state, "the activity is in state %d, not %d", handler_state, state);
}

/* Registers an activity that is due after some seconds, or finds the one that is there. */
static void activity(const char *name, bool find)
{
    xpc_object_t criteria = XPC_ACTIVITY_CHECK_IN;

    if (!find) {
        criteria = xpc_dictionary_create(NULL, NULL, 0);
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_DELAY, 3);
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_GRACE_PERIOD, 1);
        xpc_dictionary_set_bool(criteria, XPC_ACTIVITY_REPEATING, false);
    }
    xpc_activity_register(name, criteria, ^(xpc_activity_t given) {
      int state = (int)xpc_activity_get_state(given);

      if (state == XPC_ACTIVITY_STATE_CHECK_IN && find) {
          xpc_object_t kept = xpc_activity_copy_criteria(given);

          check(kept != NULL && xpc_dictionary_get_int64(kept, XPC_ACTIVITY_DELAY) == 3,
                "the criteria of the activity are lost");
          xpc_release(kept);
      }
      if (state == XPC_ACTIVITY_STATE_RUN) {
          check(xpc_activity_set_state(given, XPC_ACTIVITY_STATE_DONE), "DONE is refused");
      }
      handler_state = state;
    });
    if (!find) {
        xpc_release(criteria);
    }
}

/* The handler hears nothing until the activity is due, so launchd is asked whether it has it. */
static void wait_registered(const char *name)
{
    xpc_pipe_t pipe = xpc_pipe_create_from_port(bootstrap_port, XPC_PIPE_INSIDE);
    xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
    int64_t error = ENOENT;

    xpc_dictionary_set_uint64(request, "version", 1);
    xpc_dictionary_set_string(request, "op", "activity-state");
    xpc_dictionary_set_string(request, "identifier", name);
    for (int tries = 0; tries < WAIT_SECONDS * 100 && error == ENOENT; tries++) {
        xpc_object_t reply = NULL;
        int result = xpc_pipe_routine(pipe, request, &reply);

        check(result == 0, "launchd does not answer: %d", result);
        error = xpc_dictionary_get_int64(reply, "error");
        xpc_release(reply);
        if (error == ENOENT) {
            usleep(10000);
        }
    }
    check(error == 0, "launchd has no activity %s: %lld", name, (long long)error);
    xpc_release(request);
    xpc_release(pipe);
}

/* The first process of the job makes the activity and ends; it brings the second one. */
static void chore(const char *name)
{
    if (runs(name, NULL, NULL) == 1) {
        activity(PREFIX "chore", false);
        wait_registered(PREFIX "chore");
        return;
    }
    activity(PREFIX "chore", true);
    wait_state(XPC_ACTIVITY_STATE_RUN);
    ran("chore.done");
}

static void run(const char *name, const char *what)
{
    if (strcmp(what, "visit") == 0) {
        activity(PREFIX "visit", false);
        wait_state(XPC_ACTIVITY_STATE_RUN);
        return;
    }
    ran(name);
    if (strcmp(what, "chore") == 0) {
        chore(name);
    }
    if (strcmp(what, "crash") == 0) {
        raise(SIGSEGV);
    }
    if (strcmp(what, "stay") == 0) {
        for (;;) {
            pause();
        }
    }
    if (strcmp(what, "echo") == 0) {
        answer();
    }
    if (strcmp(what, "eat") == 0) {
        eat(name);
    }
}

/* ---- loading them ---- */

static int launchctl(const char *command)
{
    char words[512];
    char *arguments[8] = {"launchctl"};
    int count = 1;
    int from = -1;
    int status;
    pid_t pid;

    snprintf(words, sizeof(words), "%s", command);
    for (char *word = strtok(words, " "); word != NULL; word = strtok(NULL, " ")) {
        check(count < 7, "too many words");
        arguments[count++] = word;
    }
    pid = spawn_piped(LAUNCHCTL, arguments, environ, &from);
    status = read_and_reap(pid, from, printed, sizeof(printed));
    check(WIFEXITED(status), "launchctl %s: status %#x", command, (unsigned)status);
    return WEXITSTATUS(status);
}

static void write_plist(const char *path, const char *name, const char *what, const char *keys)
{
    FILE *file = fopen(path, "w");

    check(file != NULL, "cannot write %s: %d", path, errno);
    fprintf(file,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
            "<key>Label</key><string>" PREFIX "%s</string>"
            "<key>ProgramArguments</key><array><string>" SELF "</string><string>run</string>"
            "<string>%s</string><string>%s</string></array>"
            "<key>StandardOutPath</key><string>/dev/console</string>"
            "<key>ThrottleInterval</key><integer>1</integer>%s</dict></plist>\n",
            name, name, what, keys);
    check(fclose(file) == 0, "cannot write %s", path);
}

static void load(const char *name, const char *what, const char *keys)
{
    char path[128];
    char command[256];
    int status;

    snprintf(path, sizeof(path), PLACE "/%s.plist", name);
    write_plist(path, name, what, keys);
    snprintf(command, sizeof(command), "bootstrap system %s", path);
    status = launchctl(command);
    check(status == 0, "launchctl %s: %d [%.300s]", command, status, printed);
}

static void unload(const char *name)
{
    char command[128];
    int status;

    snprintf(command, sizeof(command), "bootout system/" PREFIX "%s", name);
    status = launchctl(command);
    check(status == 0, "launchctl %s: %d [%.300s]", command, status, printed);
}

static void write_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

    check(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text), "cannot write %s: %d",
          path, errno);
    close(fd);
}

/* ---- sockets ---- */

/* The pid of the job that answered. */
static long call(const char *path)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    char text[64];
    ssize_t n;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
    check(fd >= 0 && connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0,
          "cannot connect to %s: %d", path, errno);
    check(write(fd, "hello", 5) == 5, "cannot write to the job: %d", errno);
    n = read(fd, text, sizeof(text) - 1);
    check(n > 0, "the job at %s does not answer: %zd, %d", path, n, errno);
    text[n] = '\0';
    close(fd);
    return strtol(text, NULL, 10);
}

static void test_sockets(void)
{
    static const char path[] = PLACE "/echo.socket";
    struct stat st;
    uint64_t begin;
    long first;
    long second;
    int *none = NULL;
    size_t nothing = 0;
    int error = launch_activate_socket("Listeners", &none, &nothing);

    check(error == ENOENT, "sockets of a job without any: %d", error);
    load("echo", "echo",
         "<key>Sockets</key><dict><key>Listeners</key><dict><key>SockPathName</key>"
         "<string>" PLACE "/echo.socket</string><key>SockPathMode</key><integer>432</integer>"
         "<key>SockPathOwner</key><integer>1001</integer></dict></dict>");
    /* launchctl came back, so it is there. */
    check(lstat(path, &st) == 0 && S_ISSOCK(st.st_mode) && (st.st_mode & 07777) == 0660 &&
              st.st_uid == USER,
          "the socket is mode %o of uid %u", (unsigned)st.st_mode, (unsigned)st.st_uid);
    check(runs("echo", NULL, NULL) == 0, "the job ran before anybody called");
    begin = now_us();
    first = call(path);
    say("times: first connection with start %llu us", now_us() - begin);
    begin = now_us();
    check(call(path) == first, "another job answered while the first one runs");
    say("times: connection to a job that runs %llu us", now_us() - begin);
    for (int tries = 0; tries < WAIT_SECONDS * 20 && kill((pid_t)first, 0) == 0; tries++) {
        usleep(50000);
    }
    second = call(path);
    check(second != first && lstat(path, &st) == 0, "no new job for a new call");
    say("a socket waits for its job, outlives it, and starts it again: pids %ld %ld", first,
        second);
    unload("echo");
    /* Its helper removes the path; launchctl does not wait for that. */
    for (int tries = 0; tries < WAIT_SECONDS * 20 && lstat(path, &st) == 0; tries++) {
        usleep(50000);
    }
    check(lstat(path, &st) != 0 && errno == ENOENT, "the socket is left behind");
}

/* ---- paths and queues ---- */

static void test_paths(void)
{
    static const char path[] = PLACE "/deep/er/watched";
    int count = 0;

    load("paths", "exit",
         "<key>WatchPaths</key><array><string>" PLACE "/deep/er/watched</string></array>");
    check(mkdir(PLACE "/deep", 0755) == 0 && mkdir(PLACE "/deep/er", 0755) == 0, "mkdir: %d",
          errno);
    write_file(path, "one");
    count = wait_run("paths", count);
    write_file(path, "second");
    count = wait_run("paths", count);
    write_file(PLACE "/other", "another file");
    check(rename(PLACE "/other", path) == 0, "rename: %d", errno);
    count = wait_run("paths", count);
    write_file(path, "the new file, written");
    count = wait_run("paths", count);
    check(rename(PLACE "/deep", PLACE "/away") == 0, "rename: %d", errno);
    count = wait_run("paths", count);
    say("a watched path starts its job when it is made, written, replaced and moved away");
    unload("paths");
}

static void test_queue(void)
{
    struct stat st;
    int count;

    check(mkdir(PLACE "/queue", 0755) == 0, "mkdir: %d", errno);
    load("queue", "eat",
         "<key>QueueDirectories</key><array><string>" PLACE "/queue</string></array>");
    check(mkdir(PLACE "/made", 0755) == 0, "mkdir: %d", errno);
    write_file(PLACE "/made/1", "1");
    write_file(PLACE "/made/2", "2");
    write_file(PLACE "/made/3", "3");
    check(rename(PLACE "/made/1", PLACE "/queue/1") == 0 &&
              rename(PLACE "/made/2", PLACE "/queue/2") == 0 &&
              rename(PLACE "/made/3", PLACE "/queue/3") == 0,
          "rename: %d", errno);
    count = wait_run("queue", 2);
    for (int tries = 0; tries < WAIT_SECONDS * 20; tries++) {
        if (stat(PLACE "/queue/1", &st) != 0 && stat(PLACE "/queue/2", &st) != 0 &&
            stat(PLACE "/queue/3", &st) != 0) {
            break;
        }
        usleep(50000);
    }
    /* Three throttle intervals: an empty queue starts nothing. */
    sleep(3);
    check(runs("queue", NULL, NULL) == count && count == 3, "%d runs for three files",
          runs("queue", NULL, NULL));
    say("a queue runs its job until it is empty: 3 runs for 3 files");
    unload("queue");
}

/* ---- times ---- */

static void test_interval(void)
{
    unsigned long long first = 0;
    unsigned long long last = 0;

    load("interval", "exit", "<key>StartInterval</key><integer>2</integer>");
    wait_run("interval", 0);
    runs("interval", NULL, &first);
    wait_run("interval", 3);
    runs("interval", NULL, &last);
    check(last - first >= 5000, "four starts in %llu ms", last - first);
    unload("interval");
    say("StartInterval 2: the fourth start came %llu ms after the first", last - first);
}

/* ---- activities ---- */

static void test_activities(void)
{
    char *arguments[] = {"launchd-demand", "run", "visitor", "visit", NULL};
    unsigned long long made = 0;
    unsigned long long due = 0;
    int from = -1;
    int status;
    pid_t pid;

    load("chore", "chore", "<key>RunAtLoad</key><true/>");
    wait_run("chore", 0);
    runs("chore", NULL, &made);
    /* One of a process that is no job's, at the same time. */
    pid = spawn_piped(SELF, arguments, environ, &from);
    status = read_and_reap(pid, from, printed, sizeof(printed));
    check(status == 0, "the activity of a process: status %#x [%.300s]", (unsigned)status, printed);
    wait_run("chore.done", 0);
    check(runs("chore", NULL, &due) == 2, "the activity started its job %d times",
          runs("chore", NULL, NULL) - 1);
    check(due - made >= 2900, "the activity was due after %llu ms, not 3000", due - made);
    /* It is done, and does not come back. */
    sleep(3);
    check(runs("chore", NULL, NULL) == 2, "an activity that is done came again");
    unload("chore");
    say("an XPC activity starts its job when it is due, once, and runs in a process that is none");
}

static void set_clock(time_t to)
{
    struct timeval now = {.tv_sec = to};

    check(settimeofday(&now, NULL) == 0, "settimeofday: %d", errno);
}

static void test_calendar(void)
{
    /* 2027-03-10 12:00:00, a Wednesday; there is no /etc/localtime, so it is UTC. */
    const time_t noon = 1804680000;
    time_t before = time(NULL);
    uint64_t begin = now_us();

    set_clock(noon);
    load("calendar", "exit",
         "<key>StartCalendarInterval</key><array>"
         "<dict><key>Hour</key><integer>13</integer><key>Minute</key><integer>30</integer></dict>"
         "<dict><key>Weekday</key><integer>4</integer><key>Hour</key><integer>7</integer>"
         "<key>Minute</key><integer>0</integer></dict></array>");
    /* The time comes by itself. */
    set_clock(noon + 90 * 60 - 2);
    wait_run("calendar", 0);
    /* Two times are passed at once: one start. */
    set_clock(noon + 30 * 3600);
    wait_run("calendar", 1);
    sleep(3);
    check(runs("calendar", NULL, NULL) == 2, "%d runs", runs("calendar", NULL, NULL));
    /* Back: the times come again. */
    set_clock(noon + 90 * 60 - 2);
    wait_run("calendar", 2);
    set_clock(before + (time_t)((now_us() - begin) / 1000000));
    unload("calendar");
    say("StartCalendarInterval: at its time, once after a jump of the clock, and again after one "
        "back");
}

/* ---- the other conditions ---- */

static void test_keep_alive(void)
{
    char *mount[] = {"mount_tmpfs", PLACE "/volume", NULL};
    char text[1024];
    int from = -1;
    int status;
    int count;

    load("crashed", "crash",
         "<key>RunAtLoad</key><true/><key>KeepAlive</key><dict><key>Crashed</key><true/></dict>");
    wait_run("crashed", 2);
    unload("crashed");
    load("quiet", "exit",
         "<key>RunAtLoad</key><true/><key>KeepAlive</key><dict><key>Crashed</key><true/></dict>");
    wait_run("quiet", 0);

    load("state", "stay",
         "<key>KeepAlive</key><dict><key>PathState</key><dict><key>" PLACE "/flag</key><true/>"
         "</dict></dict>");
    load("friend", "exit",
         "<key>KeepAlive</key><dict><key>OtherJobEnabled</key><dict><key>" PREFIX
         "guest</key><true/></dict></dict>");
    check(runs("state", NULL, NULL) == 0 && runs("friend", NULL, NULL) == 0,
          "a condition that does not hold started a job");
    write_file(PLACE "/flag", "");
    wait_run("state", 0);
    load("guest", "exit", "");
    count = wait_run("friend", 1);
    unload("guest");

    check(mkdir(PLACE "/volume", 0755) == 0, "mkdir: %d", errno);
    load("mounted", "exit", "<key>StartOnMount</key><true/>");
    check(runs("mounted", NULL, NULL) == 0, "StartOnMount without a mount");
    status = read_and_reap(spawn_piped("/sbin/mount_tmpfs", mount, environ, &from), from, text,
                           sizeof(text));
    check(status == 0, "mount_tmpfs: %#x [%s]", (unsigned)status, text);
    wait_run("mounted", 0);

    check(runs("quiet", NULL, NULL) == 1, "Crashed restarts a job that did not");
    check(runs("friend", NULL, NULL) <= count + 1, "OtherJobEnabled holds without the other job");
    unload("quiet");
    unload("state");
    unload("friend");
    unload("mounted");
    say("KeepAlive: Crashed, PathState and OtherJobEnabled hold and end; a mount starts a job");
}

/* ---- many at once ---- */

/* Changes a directory and calls a socket without a pause until it is killed. */
static pid_t make_noise(void)
{
    pid_t pid = fork();

    check(pid >= 0, "fork: %d", errno);
    if (pid == 0) {
        for (unsigned i = 0;; i++) {
            struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = PLACE "/flood.socket"};
            int fd = socket(AF_UNIX, SOCK_STREAM, 0);

            /* A directory changes when a name comes or goes, not when a file is written. */
            if (i % 2 == 0) {
                write_file(PLACE "/noise/file", "one");
            }
            else {
                (void)unlink(PLACE "/noise/file");
            }
            if (fd >= 0) {
                (void)connect(fd, (struct sockaddr *)&address, sizeof(address));
                close(fd);
            }
        }
    }
    return pid;
}

/* bootstrap or bootout: many jobs for each launchctl, as starting it is what takes long. */
static void command_crowd(char *command)
{
    char *arguments[3 + 64 + 1] = {"launchctl", command, "system"};
    char paths[64][64];
    char name[32];
    char keys[256];
    int at = 0;

    while (at < CROWD) {
        int n = 0;
        int from = -1;
        int status;

        for (; n < 64 && at < CROWD; n++, at++) {
            snprintf(name, sizeof(name), "crowd%d", at);
            snprintf(paths[n], sizeof(paths[n]), PLACE "/crowd/%d.plist", at);
            if (at < CROWD_TIMERS) {
                snprintf(keys, sizeof(keys), "<key>StartInterval</key><integer>%d</integer>",
                         600 + at);
            }
            else {
                snprintf(keys, sizeof(keys),
                         "<key>WatchPaths</key><array><string>" PLACE
                         "/watched/%d</string></array>",
                         at);
            }
            write_plist(paths[n], name, "exit", keys);
            arguments[3 + n] = paths[n];
        }
        arguments[3 + n] = NULL;
        status = read_and_reap(spawn_piped(LAUNCHCTL, arguments, environ, &from), from, printed,
                               sizeof(printed));
        check(status == 0, "%s of the crowd: %#x [%.300s]", command, (unsigned)status, printed);
    }
}

static uint64_t look_up_worst(void)
{
    uint64_t worst = 0;

    for (int i = 0; i < CALLS; i++) {
        mach_port_t port = MACH_PORT_NULL;
        uint64_t begin = now_us();
        kern_return_t kr = bootstrap_look_up(bootstrap_port, "com.graphyx.mach.echo", &port);

        begin = now_us() - begin;
        check(kr == KERN_SUCCESS, "look-up %d: %d", i, kr);
        (void)mach_port_deallocate(mach_task_self(), port);
        worst = begin > worst ? begin : worst;
    }
    return worst;
}

static void test_crowd(void)
{
    task_t launchd = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), 1, &launchd);
    unsigned ports[2] = {0, 0};
    uint64_t memory[2] = {0, 0};
    uint64_t begin;
    uint64_t worst;
    pid_t noise;
    bool stable = false;

    check(kr == KERN_SUCCESS, "task_for_pid: %d", kr);
    check(mkdir(PLACE "/crowd", 0755) == 0 && mkdir(PLACE "/watched", 0755) == 0 &&
              mkdir(PLACE "/noise", 0755) == 0,
          "mkdir: %d", errno);
    for (int round = 0; round < 2; round++) {
        char command[64];
        char path[64];
        int noises = runs("noise", NULL, NULL);
        int floods = runs("flood", NULL, NULL);

        begin = now_us();
        command_crowd("bootstrap");
        say("times: %d jobs with timers and paths loaded in %llu ms", CROWD,
            (now_us() - begin) / 1000);
        load("noise", "exit",
             "<key>WatchPaths</key><array><string>" PLACE "/noise</string></array>");
        load("flood", "echo",
             "<key>Sockets</key><dict><key>Listeners</key><dict><key>SockPathName</key>"
             "<string>" PLACE "/flood.socket</string></dict></dict>");
        noise = make_noise();
        /* Twice: it went on while the first one ran, and the throttle lets the next one come. */
        wait_run("noise", noises + 1);
        wait_run("flood", floods);
        worst = look_up_worst();
        say("times: %d look-ups among them, the slowest %llu us", CALLS, worst);
        /* One of the crowd still hears of its own path. */
        snprintf(path, sizeof(path), PLACE "/watched/%d", CROWD - 1 - round);
        write_file(path, "changed");
        snprintf(command, sizeof(command), "crowd%d", CROWD - 1 - round);
        wait_run(command, 0);
        check(kill(noise, SIGKILL) == 0 && waitpid(noise, NULL, 0) == noise, "the noise: %d",
              errno);
        unload("noise");
        unload("flood");
        command_crowd("bootout");
        mark_done(round == 0 ? "demand-crowd-1" : "demand-crowd-2");
        /* The first round fills the caches of malloc and of the maps. */
        for (int tries = 0; tries < WAIT_SECONDS && !stable; tries++) {
            check(task_usage(launchd, &ports[round], &memory[round]) == 0,
                  "cannot measure launchd");
            stable = round == 0 ||
                     (ports[1] <= ports[0] + PORT_SLACK && memory[1] <= memory[0] + MEMORY_SLACK);
            if (!stable) {
                usleep(100000);
            }
        }
        if (round == 0) {
            stable = false;
        }
    }
    say("launchd after %d jobs, twice: ports %u -> %u, memory %llu -> %llu", CROWD, ports[0],
        ports[1], memory[0], memory[1]);
    check(stable, "launchd grew");
    (void)mach_port_deallocate(mach_task_self(), launchd);
}

int main(int argc, char **argv)
{
    test_name = "demand";
    if (argc > 3 && strcmp(argv[1], "run") == 0) {
        run(argv[2], argv[3]);
        return 0;
    }
    /* A user's jobs write there too. */
    check(mkdir(PLACE, 0755) == 0 && chmod(PLACE, 01777) == 0, "cannot make " PLACE ": %d", errno);
    /* Each marker shows whoever waits for the end that the test still goes on. */
    test_sockets();
    mark_done("demand-sockets");
    test_paths();
    test_queue();
    mark_done("demand-paths");
    test_interval();
    test_activities();
    test_calendar();
    mark_done("demand-timers");
    test_keep_alive();
    mark_done("demand-keep-alive");
    test_crowd();
    mark_done("demand");
    check(launchctl("kickstart system/org.graphyx.leave") == 0,
          "cannot start the next test: %.300s", printed);
    return 0;
}
