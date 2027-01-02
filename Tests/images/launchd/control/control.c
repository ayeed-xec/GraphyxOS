/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The test of domains and launchctl in the launchd test image.
 *   control         the job: every command, an ordinary user's rights, hostile clients
 *   agent           the program of the agents in /System/Library/LaunchAgents
 *   report <name>   writes its limit of open files into a marker
 *   processes       writes its limit of processes into a marker
 *   as, hostile     goes on as an ordinary user: launchctl, or a bad client of launchd
 * It measures launchd, so the last of the clients of the XPC services starts it, with
 * launchctl kickstart, and it starts the demand job in the same way.
 */

#include "../shared/guest.h"
#include "../shared/test.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <mach/mach.h>
#include <mach/semaphore.h>
#include <poll.h>
#include <sched.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define LAUNCHCTL "/bin/launchctl"
#define USER 1001
#define GUI "gui/1001"
#define AGENT "org.graphyx.agent"
#define AGENT_PORT "org.graphyx.agent.port"
#define AGENTS "/System/Library/LaunchAgents/"
#define SYSTEM_NAME "com.graphyx.mach.echo"
#define LOUD_DIRECTORY "/private/var/db/loud"
#define MADE_PLIST "/private/var/db/made.plist"
#define DISABLED "/private/var/db/com.apple.xpc.launchd/disabled.1001.plist"

/* What launchctl exits with: launchd's number (Docs/spec/launchd.md). */
#define NO_DOMAIN 112
#define NO_SERVICE 113
#define SERVICE_DISABLED 119
#define WRONG_SESSION 134

#define FLOOD 10000
#define SILENT 100
#define DYING 16
#define WARM_UP 200
/* As in the mach-bad check: what one request leaves behind shows 10,000 times. */
#define PORT_SLACK 8
#define MEMORY_SLACK 65536

/* Docs/spec/launchd.md, "The control protocol"; Docs/spec/libxpc.md, "Wire format". */
#define CONTROL_MESSAGE 0x58504331
#define WIRE_MAGIC 0x57435058u
#define WIRE_REQUEST 0x10002u
#define WIRE_HEADER 24
#define WIRE_INT64 2
#define WIRE_UINT64 3
#define WIRE_STRING 6
#define WIRE_DICTIONARY 10

extern char **environ;
extern mach_port_name_t mk_timer_create(void);

/* What the last command printed. */
static char printed[65536];

/* ---- launchctl ---- */

/* Runs "launchctl <arguments>" with the rights of uid, and returns its exit status. */
static int launchctl_as(uid_t uid, const char *command)
{
    char words[1024];
    char number[16];
    char *arguments[16] = {"launchd-control", "as", number, "launchctl"};
    int count = 4;
    int from = -1;
    int status;
    pid_t pid;

    snprintf(words, sizeof(words), "%s", command);
    snprintf(number, sizeof(number), "%u", (unsigned)uid);
    for (char *word = strtok(words, " "); word != NULL; word = strtok(NULL, " ")) {
        check(count < 15, "too many words");
        arguments[count++] = word;
    }
    pid = spawn_piped(uid == 0 ? LAUNCHCTL : "/bin/launchd-control",
                      uid == 0 ? arguments + 3 : arguments, environ, &from);
    status = read_and_reap(pid, from, printed, sizeof(printed));
    check(WIFEXITED(status), "launchctl %s: status %#x", command, (unsigned)status);
    return WEXITSTATUS(status);
}

/* Goes on as another user, for ever, and then as the program. */
static void run_as(uid_t uid, char **arguments)
{
    if (setgid(uid) != 0 || setgroups(0, NULL) != 0 || setuid(uid) != 0) {
        check(false, "cannot become %u: %d", (unsigned)uid, errno);
    }
    execv(LAUNCHCTL, arguments);
    check(false, "cannot run " LAUNCHCTL ": %d", errno);
}

static void expect(uid_t uid, int want, const char *command, const char *text)
{
    int status = launchctl_as(uid, command);

    check(status == want, "launchctl %s as %u: exit %d, not %d [%.400s]", command, (unsigned)uid,
          status, want, printed);
    check(text == NULL || strstr(printed, text) != NULL, "launchctl %s: no \"%s\" in [%.800s]",
          command, text, printed);
}

static pid_t kickstart(const char *command)
{
    long pid;

    expect(0, 0, command, NULL);
    pid = strtol(printed, NULL, 10);
    check(pid > 1, "launchctl %s: no pid in [%.200s]", command, printed);
    return (pid_t)pid;
}

/* ---- agent and report ---- */

static void run_agent(void)
{
    char marker[64];
    char text[256];
    const char *home = getenv("HOME");
    const char *variable = getenv("CONTROL_VARIABLE");
    const char *login = getlogin();
    mach_port_t own = MACH_PORT_NULL;
    mach_port_t system = MACH_PORT_NULL;
    char *set[] = {"launchctl", "setenv", "CONTROL_VARIABLE", "set", NULL};
    char output[256];
    int from = -1;
    int status;

    /* From inside of the domain a short command is about the domain. */
    status =
        read_and_reap(spawn_piped(LAUNCHCTL, set, environ, &from), from, output, sizeof(output));
    snprintf(
        text, sizeof(text), "uid=%u gid=%u login=%s home=%s own=%d system=%d variable=%s setenv=%d",
        (unsigned)getuid(), (unsigned)getgid(), login != NULL ? login : "(unset)",
        home != NULL ? home : "(unset)", (int)bootstrap_look_up(bootstrap_port, AGENT_PORT, &own),
        (int)bootstrap_look_up(bootstrap_port, SYSTEM_NAME, &system),
        variable != NULL ? variable : "(unset)", status);
    snprintf(marker, sizeof(marker), "agent-%d", (int)getpid());
    mark_done_with(marker, text);
    for (;;) {
        pause();
    }
}

static void check_agent(pid_t pid, const char *variable)
{
    char marker[64];
    char text[256];
    char want[256];

    snprintf(marker, sizeof(marker), "agent-%d", (int)pid);
    wait_marker(marker);
    check(marker_read(marker, text, sizeof(text)) == 0, "no text in %s", marker);
    snprintf(
        want, sizeof(want),
        "uid=1001 gid=1001 login=graphyx home=/private/tmp own=0 system=0 variable=%s setenv=0",
        variable);
    check(strcmp(text, want) == 0, "the agent says [%s], not [%s]", text, want);
}

static void run_report(const char *name)
{
    struct rlimit limit = {0, 0};
    char text[64];

    (void)getrlimit(RLIMIT_NOFILE, &limit);
    snprintf(text, sizeof(text), "%llu/%llu", (unsigned long long)limit.rlim_cur,
             (unsigned long long)limit.rlim_max);
    mark_done_with(name, text);
}

static void run_processes(void)
{
    struct rlimit limit = {0, 0};
    char text[64];

    (void)getrlimit(RLIMIT_NPROC, &limit);
    snprintf(text, sizeof(text), "%llu", (unsigned long long)limit.rlim_cur);
    mark_done_with("processes", text);
}

/* ---- every command ---- */

/*
 * dyld makes this file when a program starts with the job's variables. The first one that
 * does is the job's, as its user: xpcproxy runs as root before it, and must not have them.
 */
static void test_loud(void)
{
    struct stat st;

    check(mkdir(LOUD_DIRECTORY, 0777) == 0 && chmod(LOUD_DIRECTORY, 0777) == 0,
          "cannot make " LOUD_DIRECTORY);
    expect(0, 0, "kickstart " GUI "/" AGENT ".loud", NULL);
    wait_marker("loud");
    check(stat(LOUD_DIRECTORY "/log", &st) == 0, "dyld made no file");
    check(st.st_uid == USER, "the variables of a user's job reached a program of uid %u",
          (unsigned)st.st_uid);
    say("the variables of a user's job reach no program of root");
}

/* Loads an agent with these keys. /private/var/db has to be there. */
static void load_agent(const char *name, const char *argument, const char *keys)
{
    FILE *file = fopen(MADE_PLIST, "w");

    check(file != NULL, "cannot make " MADE_PLIST ": %d", errno);
    fprintf(file,
            "<plist version=\"1.0\"><dict><key>Label</key><string>" AGENT ".%s</string>"
            "<key>ProgramArguments</key><array><string>/bin/launchd-control</string>"
            "<string>%s</string></array>%s</dict></plist>\n",
            name, argument, keys);
    check(fclose(file) == 0 && chmod(MADE_PLIST, 0644) == 0, "cannot write " MADE_PLIST);
    expect(0, 0, "bootstrap " GUI " " MADE_PLIST, NULL);
}

/* A user's property list asks for as many processes as root may have. */
static void test_process_limit(void)
{
    struct rlimit limit = {0, 0};
    char keys[256];
    char text[64];
    char want[64];
    int most = 0;
    size_t size = sizeof(most);

    check(getrlimit(RLIMIT_NPROC, &limit) == 0 &&
              sysctlbyname("kern.maxprocperuid", &most, &size, NULL, 0) == 0,
          "no limit of processes: %d", errno);
    check(limit.rlim_max > (rlim_t)most, "root may have no more processes than a user");
    snprintf(keys, sizeof(keys),
             "<key>SoftResourceLimits</key><dict><key>NumberOfProcesses</key>"
             "<integer>%llu</integer></dict>",
             (unsigned long long)limit.rlim_max);
    load_agent("processes", "processes", keys);
    expect(0, 0, "kickstart " GUI "/" AGENT ".processes", NULL);
    wait_marker("processes");
    snprintf(want, sizeof(want), "%d", most);
    check(marker_read("processes", text, sizeof(text)) == 0 && strcmp(text, want) == 0,
          "an agent may have [%s] processes, not %s", text, want);
    say("an agent gets no more processes than a user may have");
}

/* ---- a set-up that is killed ---- */

#define PROXIES 64
#define SET_UP_TRIES 100

struct process {
    pid_t pid;
    bool stopped;
    bool proxy; /* it still runs xpcproxy, and is a child of launchd */
};

/* The processes of the system, or those of them that are xpcproxy under launchd. */
static size_t processes(struct process *all, size_t room, bool proxies_only)
{
    static struct kinfo_proc table[1024];
    int name[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t length = sizeof(table);
    size_t count = 0;

    check(sysctl(name, 3, table, &length, NULL, 0) == 0, "the processes cannot be listed: %d",
          errno);
    for (size_t i = 0; i < length / sizeof(table[0]) && count < room; i++) {
        bool proxy =
            table[i].kp_eproc.e_ppid == 1 && strcmp(table[i].kp_proc.p_comm, "xpcproxy") == 0;

        if (proxy || !proxies_only) {
            all[count].pid = table[i].kp_proc.p_pid;
            all[count].stopped = table[i].kp_proc.p_stat == SSTOP;
            all[count].proxy = proxy;
            count++;
        }
    }
    return count;
}

static const struct process *process_of(const struct process *all, size_t count, pid_t pid)
{
    for (size_t i = 0; i < count; i++) {
        if (all[i].pid == pid) {
            return &all[i];
        }
    }
    return NULL;
}

/* Whether the program that was started through a pipe has said all that it says. */
static bool has_ended(int from)
{
    struct pollfd fd = {.fd = from, .events = POLLIN};

    return poll(&fd, 1, 0) > 0;
}

/* The process that launchd has for the job now, or 0. */
static pid_t job_process(void)
{
    const char *at;

    expect(0, 0, "print " GUI "/" AGENT ".set-up", "state");
    at = strstr(printed, "\tpid = ");
    return at != NULL ? (pid_t)strtol(at + strlen("\tpid = "), NULL, 10) : 0;
}

/*
 * One start of the job, whose xpcproxy is stopped as soon as it is there. True when it was
 * stopped before it ran the program: it is then killed, and launchd has to call that a failure.
 * False when the program ran first, which says nothing: the start was a true one.
 */
static bool kill_set_up(bool late)
{
    static struct process before[PROXIES];
    static struct process now[1024];
    char *arguments[] = {"launchctl", "kickstart", "-p", GUI "/" AGENT ".set-up", NULL};
    char text[1024];
    pid_t held[PROXIES];
    size_t nheld = 0;
    size_t nbefore = processes(before, PROXIES, true);
    pid_t target = 0;
    bool caught = false;
    int from = -1;
    int status;
    pid_t pid = spawn_piped(LAUNCHCTL, arguments, environ, &from);

    if (late) {
        /* The other order, made on purpose: the program runs before anybody looks. */
        while (!has_ended(from)) {
            usleep(1000);
        }
    }
    while (target == 0 && !has_ended(from)) {
        size_t count = processes(now, PROXIES, true);

        for (size_t i = 0; i < count && nheld < PROXIES; i++) {
            if (process_of(before, nbefore, now[i].pid) == NULL && !now[i].stopped) {
                /* Gone already is as good as not seen. */
                if (kill(now[i].pid, SIGSTOP) == 0) {
                    held[nheld++] = now[i].pid;
                }
            }
        }
        if (nheld == 0) {
            sched_yield();
            continue;
        }
        target = job_process();
        for (size_t i = 0; i < nheld; i++) {
            if (held[i] != target) {
                /* The proxy of another job: it goes on, and is not looked at again. */
                (void)kill(held[i], SIGCONT);
                if (nbefore < PROXIES) {
                    before[nbefore++].pid = held[i];
                }
            }
        }
        nheld = 0;
    }
    if (target != 0) {
        const struct process *found = NULL;

        /* Stopped for good before it is asked what it runs: the answer cannot change then. */
        for (int tries = 0; tries < WAIT_SECONDS * 1000; tries++) {
            found = process_of(now, processes(now, 1024, false), target);
            if (found == NULL || found->stopped) {
                break;
            }
            usleep(1000);
        }
        check(found == NULL || found->stopped, "process %d does not stop", (int)target);
        caught = found != NULL && found->proxy;
        (void)kill(target, SIGKILL);
    }
    status = read_and_reap(pid, from, text, sizeof(text));
    if (caught) {
        check(WIFEXITED(status) && WEXITSTATUS(status) == EPIPE,
              "kickstart of a job whose set-up was killed: %#x [%.400s]", (unsigned)status, text);
        return true;
    }
    /* The program ran: the start succeeded, and what runs is ended before the next try. */
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "kickstart of a job whose program ran: %#x [%.400s]", (unsigned)status, text);
    if (target == 0) {
        target = (pid_t)strtol(text, NULL, 10);
        check(target > 1, "kickstart: no pid in [%.200s]", text);
        (void)kill(target, SIGKILL);
    }
    for (int tries = 0; tries < WAIT_SECONDS * 100 && job_process() != 0; tries++) {
        usleep(10000);
    }
    return false;
}

/*
 * xpcproxy is killed before it runs the program. Nothing holds it there, so it is stopped
 * in the time that it needs to load, and a try in which the program was faster is repeated.
 */
static void test_killed_set_up(void)
{
    int tries = 1;

    load_agent("set-up", "stay", "");
    /* First the order that is no failure, so that both are seen in every run. */
    check(!kill_set_up(true), "a program that ran was taken for a set-up");
    while (!kill_set_up(false)) {
        check(tries++ < SET_UP_TRIES, "xpcproxy was never stopped before it ran the program");
    }
    say("a set-up that is killed is a failure");
}

static void test_state(void)
{
    char *mount[] = {"mount_tmpfs", "/private/var/db", NULL};
    char text[4096];
    struct stat st;
    FILE *file;
    size_t length;
    int from = -1;
    int status;

    /* The root is read-only: the setting holds, and the output says that it will be lost. */
    expect(0, 1, "disable system/org.graphyx.nobody", "not saved");
    expect(0, 0, "print-disabled system", "\"org.graphyx.nobody\" => disabled");
    status = read_and_reap(spawn_piped("/sbin/mount_tmpfs", mount, environ, &from), from, text,
                           sizeof(text));
    check(status == 0, "mount_tmpfs: %#x [%s]", (unsigned)status, text);
    expect(USER, 0, "disable " GUI "/" AGENT, NULL);
    check(stat(DISABLED, &st) == 0 && st.st_uid == 0 && (st.st_mode & 07777) == 0644,
          "the file of the user is not there, or not root's");
    file = fopen(DISABLED, "r");
    check(file != NULL, "cannot open the file of the user");
    length = fread(text, 1, sizeof(text) - 1, file);
    text[length] = '\0';
    fclose(file);
    check(strstr(text, "<key>" AGENT "</key>") != NULL, "no label in [%s]", text);
    say("a setting is on the disk, and one that cannot be is said to be lost");
}

static void test_commands(void)
{
    char marker[64];
    char text[64];
    pid_t first;
    pid_t second;
    pid_t third;

    expect(0, NO_DOMAIN, "print " GUI, NULL);
    expect(0, 0, "bootstrap " GUI, NULL);
    expect(0, 0, "print " GUI, AGENT);
    check(strstr(printed, "background") == NULL, "an agent of another session: [%s]", printed);
    first = kickstart("kickstart -p " GUI "/" AGENT);
    check_agent(first, "(unset)");
    say("an agent runs as its user, in its own domain");
    second = kickstart("kickstart -kp " GUI "/" AGENT);
    check(second != first && kill(first, 0) != 0, "-k did not replace %d", (int)first);
    check_agent(second, "set");
    expect(0, 0, "blame " GUI "/" AGENT, "non-ipc demand");
    say("kickstart -k replaced %d by %d, with the domain's variable", (int)first, (int)second);

    expect(0, 0, "kill SIGKILL " GUI "/" AGENT, NULL);
    for (int tries = 0; tries < WAIT_SECONDS * 10; tries++) {
        expect(0, 0, "print " GUI "/" AGENT, "state");
        if (strstr(printed, "last exit signal = 9") != NULL) {
            break;
        }
        usleep(100000);
    }
    expect(0, 0, "print " GUI "/" AGENT, "last exit signal = 9");
    expect(0, NO_SERVICE, "kickstart " GUI "/org.graphyx.nobody", NULL);

    test_state();
    test_loud();
    test_process_limit();
    test_killed_set_up();
    expect(0, SERVICE_DISABLED, "kickstart " GUI "/" AGENT, NULL);
    expect(USER, 0, "print-disabled user/1001", "\"" AGENT "\" => disabled");
    expect(USER, 0, "enable user/1001/" AGENT, NULL);
    third = kickstart("kickstart -p " GUI "/" AGENT);
    check_agent(third, "set");

    /* The domain of the user came with that of the session. */
    expect(0, EALREADY, "bootstrap user/1001", NULL);
    expect(0, WRONG_SESSION, "bootstrap " GUI " " AGENTS AGENT ".background.plist", NULL);
    expect(0, 0, "bootstrap user/1001 " AGENTS AGENT ".background.plist", NULL);
    expect(0, 0, "print user/1001/" AGENT ".background", "state");
    expect(0, EALREADY, "bootstrap " GUI " " AGENTS AGENT ".plist", NULL);

    expect(0, 0, "limit maxfiles 333 444", NULL);
    expect(0, 0, "limit maxfiles", "444");
    expect(0, 0, "submit -l org.graphyx.submitted -- /bin/launchd-control report submitted", NULL);
    wait_marker("submitted");
    check(marker_read("submitted", text, sizeof(text)) == 0 && strcmp(text, "333/444") == 0,
          "the limits of a job are [%s]", text);
    expect(0, 0, "limit maxfiles 256 unlimited", NULL);
    expect(0, 0, "list org.graphyx.submitted", "org.graphyx.submitted");
    expect(0, 0, "remove org.graphyx.submitted", NULL);
    expect(0, NO_SERVICE, "list org.graphyx.submitted", NULL);
    expect(0, ENOTSUP, "reboot userspace", "not supported");
    say("every command answers");

    /* What an ordinary user may not do. */
    expect(USER, 0, "print system", "org.graphyx.control");
    expect(USER, 0, "print " GUI "/" AGENT, "state");
    expect(USER, EPERM, "kickstart -k system/org.graphyx.mach", NULL);
    expect(USER, EPERM, "bootout system/org.graphyx.control", NULL);
    expect(USER, EPERM, "disable system/org.graphyx.control", NULL);
    expect(USER, EPERM, "disable user/1002/" AGENT, NULL);
    expect(USER, EPERM, "bootstrap user/1002", NULL);
    expect(USER, EPERM, "bootstrap system " AGENTS AGENT ".plist", NULL);
    expect(USER, EPERM, "setenv CONTROL_VARIABLE stolen", NULL);
    expect(USER, EPERM, "limit maxfiles 1 1", NULL);
    expect(USER, EPERM, "reboot", NULL);
    expect(USER, 0, "kickstart -k " GUI "/" AGENT, NULL);
    snprintf(marker, sizeof(marker), "kill 1 pid/%d/none", (int)getpid());
    expect(USER, EPERM, marker, NULL);
    say("an ordinary user changes its own domains and no others");
}

/* ---- requests made by hand ---- */

struct wire {
    mach_msg_header_t header;
    unsigned char bytes[8192];
};

static void put_u32(unsigned char *to, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        to[i] = (unsigned char)(value >> (8 * i));
    }
}

static size_t put_text(unsigned char *to, const char *text)
{
    put_u32(to, (uint32_t)strlen(text));
    memcpy(to + 4, text, strlen(text));
    return 4 + strlen(text);
}

/* A request that launchd accepts. */
static size_t make_request(unsigned char *bytes, const char *op, const char *target)
{
    size_t at = WIRE_HEADER;

    memset(bytes, 0, WIRE_HEADER);
    bytes[at++] = WIRE_DICTIONARY;
    put_u32(bytes + at, 3);
    at += 4;
    at += put_text(bytes + at, "version");
    bytes[at++] = WIRE_UINT64;
    put_u32(bytes + at, 1);
    put_u32(bytes + at + 4, 0);
    at += 8;
    at += put_text(bytes + at, "op");
    bytes[at++] = WIRE_STRING;
    at += put_text(bytes + at, op);
    at += put_text(bytes + at, "target");
    bytes[at++] = WIRE_STRING;
    at += put_text(bytes + at, target);
    put_u32(bytes, WIRE_MAGIC);
    put_u32(bytes + 4, WIRE_REQUEST);
    put_u32(bytes + 8, (uint32_t)(at - WIRE_HEADER));
    return at;
}

static mach_msg_return_t send_request(struct wire *message, size_t length, mach_port_t reply)
{
    message->header.msgh_bits = MACH_MSGH_BITS(
        MACH_MSG_TYPE_COPY_SEND, reply != MACH_PORT_NULL ? MACH_MSG_TYPE_MAKE_SEND_ONCE : 0);
    message->header.msgh_size =
        (mach_msg_size_t)((sizeof(message->header) + length + 3) & ~(size_t)3);
    message->header.msgh_remote_port = bootstrap_port;
    message->header.msgh_local_port = reply;
    message->header.msgh_voucher_port = MACH_PORT_NULL;
    message->header.msgh_id = CONTROL_MESSAGE;
    return mach_msg(&message->header, MACH_SEND_MSG, message->header.msgh_size, 0, MACH_PORT_NULL,
                    MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
}

/* The int64 of an answer, whose keys are all different. */
static int64_t answer_number(const unsigned char *bytes, size_t size, const char *key)
{
    unsigned char want[64];
    size_t length = put_text(want, key);

    want[length++] = WIRE_INT64;
    for (size_t at = 0; at + length + 8 <= size; at++) {
        if (memcmp(bytes + at, want, length) == 0) {
            uint64_t value = 0;

            for (int i = 7; i >= 0; i--) {
                value = value << 8 | bytes[at + length + (size_t)i];
            }
            return (int64_t)value;
        }
    }
    check(false, "the answer has no %s", key);
    return 0;
}

/* A job that goes with its process, and who asked before its start hears how it ended. */
static void test_wait_exit(void)
{
    static struct wire message;
    static struct {
        mach_msg_header_t header;
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t payload;
        mach_msg_max_trailer_t trailer;
    } answer;
    const unsigned char *bytes;
    size_t length = make_request(message.bytes, "wait-exit", GUI "/" AGENT ".ended");
    mach_port_t reply = make_reply_port();
    mach_msg_return_t mr;

    load_agent("ended", "three", "<key>RemoveAfterExit</key><true/>");
    check(send_request(&message, length, reply) == MACH_MSG_SUCCESS, "cannot ask");
    expect(0, 0, "kickstart " GUI "/" AGENT ".ended", NULL);
    mr = mach_msg(&answer.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), reply,
                  WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(mr == MACH_MSG_SUCCESS, "nobody says how the job ended: %#x", (unsigned)mr);
    check((answer.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 &&
              answer.body.msgh_descriptor_count == 1 &&
              answer.payload.type == MACH_MSG_OOL_DESCRIPTOR,
          "the answer has another form");
    bytes = answer.payload.address;
    length = answer.payload.size;
    check(answer_number(bytes, length, "error") == 0, "the wait failed");
    check(answer_number(bytes, length, "status") == 3, "not its status");
    check(answer_number(bytes, length, "signal") == 0, "not its signal");
    check(answer_number(bytes, length, "pid") > 0, "no pid");
    check(vm_deallocate(mach_task_self(), (vm_address_t)bytes, length) == KERN_SUCCESS,
          "cannot give the answer back");
    expect(0, NO_SERVICE, "print " GUI "/" AGENT ".ended", NULL);
    say("a job goes with its process, and its end is told");
}

/* ---- hostile clients ---- */

static uint32_t next_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

/* Bad ones of every kind. Each comes from an ordinary user and none may change a thing. */
static void flood(int count)
{
    static struct wire message;
    static struct {
        mach_msg_header_t header;
        unsigned char bytes[65536];
    } answer;
    mach_port_t reply = make_reply_port();
    uint32_t seed = 12345;

    check(reply != MACH_PORT_NULL, "no reply port");
    for (int i = 0; i < count; i++) {
        size_t length = make_request(message.bytes, "print", "system");
        mach_port_t to = i % 10 == 9 ? MACH_PORT_NULL : reply;
        mach_msg_return_t mr;

        switch (i % 5) {
        case 0:
            length = next_random(&seed) % length;
            break;
        case 1:
            for (int k = 0; k < 4; k++) {
                message.bytes[WIRE_HEADER + next_random(&seed) % (length - WIRE_HEADER)] =
                    (unsigned char)next_random(&seed);
            }
            break;
        case 2:
            length = sizeof(message.bytes);
            for (size_t k = WIRE_HEADER; k < length; k++) {
                message.bytes[k] = (unsigned char)next_random(&seed);
            }
            put_u32(message.bytes + 8, (uint32_t)(length - WIRE_HEADER));
            break;
        case 3:
            put_u32(message.bytes + WIRE_HEADER + 1, next_random(&seed));
            break;
        default:
            length = make_request(message.bytes, "bootout", "system/org.graphyx.control");
            break;
        }
        mr = send_request(&message, length, to);
        check(mr == MACH_MSG_SUCCESS, "bad request %d: %#x", i, (unsigned)mr);
        if (to != MACH_PORT_NULL) {
            /* An answer, or the kernel's word that there will be none. */
            mr = mach_msg(&answer.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), reply,
                          WAIT_SECONDS * 1000, MACH_PORT_NULL);
            check(mr == MACH_MSG_SUCCESS, "no answer to %d: %#x", i, (unsigned)mr);
        }
    }
}

/* Asks for much and reads nothing. */
static void ask_and_stay_silent(void)
{
    static struct wire message;

    for (int i = 0; i < SILENT; i++) {
        size_t length = make_request(message.bytes, "print", "system");
        mach_port_t reply = make_reply_port();

        check(reply != MACH_PORT_NULL, "no reply port");
        check(send_request(&message, length, reply) == MACH_MSG_SUCCESS, "request %d", i);
    }
}

/* Asks for what takes a while, and is gone before the answer. */
static void ask_and_die(void)
{
    static struct wire message;
    size_t length = make_request(message.bytes, "kickstart", GUI "/" AGENT);

    check(send_request(&message, length, make_reply_port()) == MACH_MSG_SUCCESS, "kickstart");
    length = make_request(message.bytes, "disable", GUI "/org.graphyx.nobody");
    check(send_request(&message, length, make_reply_port()) == MACH_MSG_SUCCESS, "disable");
    length = make_request(message.bytes, "enable", GUI "/org.graphyx.nobody");
    check(send_request(&message, length, make_reply_port()) == MACH_MSG_SUCCESS, "enable");
}

/*
 * Names a send right for the answer. launchd cannot know what is behind one, so it sends
 * nothing there (ADR-418). Here it is a port that would show a message; the kernel lets a
 * platform program name no other kind.
 */
static void ask_with_send_right(void)
{
    static struct wire message;
    static struct {
        mach_msg_header_t header;
        unsigned char bytes[65536];
    } answer;
    mach_port_options_t options = {.flags = MPO_WEAK_REPLY_PORT | MPO_INSERT_SEND_RIGHT};
    mach_port_t named = MACH_PORT_NULL;
    mach_port_t reply = make_reply_port();
    kern_return_t kr = mach_port_construct(mach_task_self(), &options, 0, &named);
    size_t length = make_request(message.bytes, "print", "system");
    mach_msg_return_t mr;

    check(kr == KERN_SUCCESS && reply != MACH_PORT_NULL, "no port to name: %d", kr);
    for (int i = 0; i < 6; i++) {
        message.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_COPY_SEND);
        message.header.msgh_size =
            (mach_msg_size_t)((sizeof(message.header) + length + 3) & ~(size_t)3);
        message.header.msgh_remote_port = bootstrap_port;
        message.header.msgh_local_port = named;
        message.header.msgh_voucher_port = MACH_PORT_NULL;
        /* A control request, one of no routine and a look-up of the wrong size. */
        message.header.msgh_id = i % 3 == 0 ? CONTROL_MESSAGE : i % 3 == 1 ? 9999 : 403;
        mr = mach_msg(&message.header, MACH_SEND_MSG, message.header.msgh_size, 0, MACH_PORT_NULL,
                      MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        check(mr == MACH_MSG_SUCCESS, "request %d with a send right: %#x", i, (unsigned)mr);
    }
    /* launchd reads in order: with this answer it is through with those. */
    check(send_request(&message, length, reply) == MACH_MSG_SUCCESS, "cannot ask");
    mr = mach_msg(&answer.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), reply,
                  WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(mr == MACH_MSG_SUCCESS, "no answer to a good request: %#x", (unsigned)mr);
    mr = mach_msg(&answer.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), named, 0,
                  MACH_PORT_NULL);
    check(mr == MACH_RCV_TIMED_OUT, "launchd sent %d to a send right: %#x", answer.header.msgh_id,
          (unsigned)mr);
}

#define OBJECT_MADE "made "

/*
 * Names what is no message queue as the port for the answer: a semaphore, to which a client
 * holds a send right, or a timer's port, to which it can make a send-once right. This kernel
 * ends the sender inside mach_msg for either, so such a request never reaches launchd; the
 * test says so, and that launchd lives. Were the kernel to let one through, this client would
 * stay until launchd is through with it, and the test would fail and show what ADR-418 has to
 * hold against then.
 */
static void ask_with_object(bool timer)
{
    static struct wire message;
    static struct {
        mach_msg_header_t header;
        unsigned char bytes[65536];
    } answer;
    mach_msg_header_t header;
    mach_port_t object = MACH_PORT_NULL;
    mach_port_t reply = make_reply_port();
    size_t length = make_request(message.bytes, "print", "system");
    mach_msg_return_t mr;

    if (timer) {
        object = mk_timer_create();
    }
    else {
        (void)semaphore_create(mach_task_self(), &object, SYNC_POLICY_FIFO, 0);
    }
    check(object != MACH_PORT_NULL && reply != MACH_PORT_NULL, "no object to name");
    memset(&header, 0, sizeof(header));
    header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, timer ? MACH_MSG_TYPE_MAKE_SEND_ONCE
                                                                     : MACH_MSG_TYPE_COPY_SEND);
    header.msgh_size = sizeof(header);
    header.msgh_remote_port = bootstrap_port;
    header.msgh_local_port = object;
    header.msgh_id = 9999;
    (void)write(STDOUT_FILENO, OBJECT_MADE, sizeof(OBJECT_MADE) - 1);
    mr = mach_msg(&header, MACH_SEND_MSG, sizeof(header), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE,
                  MACH_PORT_NULL);
    printf("the send returned %#x", (unsigned)mr);
    fflush(stdout);
    /* launchd reads in order: with this answer it is through with that one. */
    check(send_request(&message, length, reply) == MACH_MSG_SUCCESS, "cannot ask");
    mr = mach_msg(&answer.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), reply,
                  WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(mr == MACH_MSG_SUCCESS, "no answer to a good request: %#x", (unsigned)mr);
}

/* The other end of hostile: one client, which is an ordinary user. */
static void run_hostile(const char *kind, int count)
{
    if (setgid(USER) != 0 || setuid(USER) != 0) {
        check(false, "cannot become the user: %d", errno);
    }
    if (strcmp(kind, "flood") == 0) {
        flood(count);
    }
    else if (strcmp(kind, "silent") == 0) {
        ask_and_stay_silent();
    }
    else if (strcmp(kind, "send-right") == 0) {
        ask_with_send_right();
    }
    else if (strcmp(kind, "timer") == 0 || strcmp(kind, "semaphore") == 0) {
        ask_with_object(strcmp(kind, "timer") == 0);
    }
    else {
        ask_and_die();
    }
}

static int hostile_status(const char *kind, int count)
{
    char number[16];
    char *arguments[] = {"launchd-control", "hostile", (char *)(uintptr_t)kind, number, NULL};
    int from = -1;
    pid_t pid;

    snprintf(number, sizeof(number), "%d", count);
    pid = spawn_piped("/bin/launchd-control", arguments, environ, &from);
    return read_and_reap(pid, from, printed, sizeof(printed));
}

static void hostile(const char *kind, int count)
{
    int status = hostile_status(kind, count);

    check(status == 0, "the hostile client %s ended with %#x [%.400s]", kind, (unsigned)status,
          printed);
}

static void hostile_round(int requests)
{
    hostile("flood", requests);
    hostile("silent", 0);
    for (int i = 0; i < DYING; i++) {
        hostile("dying", 0);
    }
    /* launchd has read all of it once it answers this. */
    expect(0, 0, "print system/org.graphyx.control", "state");
}

static void test_hostile(void)
{
    task_t launchd = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), 1, &launchd);
    unsigned ports_before = 0;
    unsigned ports_after = 0;
    uint64_t memory_before = 0;
    uint64_t memory_after = 0;
    uint64_t begin;
    bool stable = false;

    check(kr == KERN_SUCCESS, "task_for_pid: %d", kr);
    hostile_round(WARM_UP);
    check(task_usage(launchd, &ports_before, &memory_before) == 0, "cannot measure launchd");
    begin = now_us();
    hostile_round(FLOOD);
    begin = now_us() - begin;
    for (int tries = 0; tries < WAIT_SECONDS && !stable; tries++) {
        if (tries > 0) {
            usleep(100000);
        }
        check(task_usage(launchd, &ports_after, &memory_after) == 0, "cannot measure launchd");
        stable = ports_after <= ports_before + PORT_SLACK &&
                 memory_after <= memory_before + MEMORY_SLACK;
    }
    say("launchd after %d bad requests, %d unread answers and %d dead clients: "
        "ports %u -> %u, memory %llu -> %llu, %llu ms",
        FLOOD, SILENT, DYING, ports_before, ports_after, memory_before, memory_after, begin / 1000);
    check(stable, "launchd grew");
    (void)mach_port_deallocate(mach_task_self(), launchd);
}

/* What bootstrap_register sends, but with a right made from the receive right. */
static int register_made_right(const char *name, mach_port_t port)
{
    struct {
        mach_msg_header_t header;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t service;
        NDR_record_t NDR;
        char name[128];
        uint64_t flags;
    } __attribute__((packed, aligned(4))) request;
    struct {
        mig_reply_error_t error;
        mach_msg_max_trailer_t trailer;
    } answer;
    mach_port_t reply = make_reply_port();
    mach_msg_return_t mr;

    memset(&request, 0, sizeof(request));
    request.header.msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) |
        MACH_MSGH_BITS_COMPLEX;
    request.header.msgh_size = sizeof(request);
    request.header.msgh_remote_port = bootstrap_port;
    request.header.msgh_local_port = reply;
    request.header.msgh_id = 402;
    request.body.msgh_descriptor_count = 1;
    request.service.name = port;
    request.service.disposition = MACH_MSG_TYPE_MAKE_SEND;
    request.service.type = MACH_MSG_PORT_DESCRIPTOR;
    request.NDR = NDR_record;
    snprintf(request.name, sizeof(request.name), "%s", name);
    mr = mach_msg(&request.header, MACH_SEND_MSG, sizeof(request), 0, MACH_PORT_NULL,
                  MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    check(mr == MACH_MSG_SUCCESS, "cannot ask to register: %#x", (unsigned)mr);
    mr = mach_msg(&answer.error.Head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(answer), reply,
                  WAIT_SECONDS * 1000, MACH_PORT_NULL);
    check(mr == MACH_MSG_SUCCESS, "no answer to register: %#x", (unsigned)mr);
    return answer.error.RetCode;
}

/* launchd could not hand out a right that the kernel lets nobody send on. */
static void test_immovable_right(void)
{
    mach_port_options_t options = {.flags = MPO_NOTIFICATION_PORT};
    mach_port_t port = MACH_PORT_NULL;
    mach_port_t found = MACH_PORT_NULL;
    kern_return_t kr = mach_port_construct(mach_task_self(), &options, 0, &port);
    int error;

    check(kr == KERN_SUCCESS, "no notification port: %d", kr);
    error = register_made_right("org.graphyx.immovable", port);
    check(error == KERN_INVALID_RIGHT, "register of an immovable right: %d", error);
    error = (int)bootstrap_look_up(bootstrap_port, "org.graphyx.immovable", &found);
    check(error == BOOTSTRAP_UNKNOWN_SERVICE, "look-up of an immovable right: %d", error);
    options.flags = 0;
    kr = mach_port_construct(mach_task_self(), &options, 0, &port);
    check(kr == KERN_SUCCESS, "no port: %d", kr);
    error = register_made_right("org.graphyx.movable", port);
    check(error == KERN_SUCCESS, "register of a movable right: %d", error);
    error = (int)bootstrap_look_up(bootstrap_port, "org.graphyx.movable", &found);
    check(error == KERN_SUCCESS && found == port, "look-up of a movable right: %d", error);
    say("a right that cannot be sent on is refused");
}

/* Ports that end whoever sends the wrong thing there. */
static void test_hostile_ports(void)
{
    hostile("send-right", 0);
    say("launchd sends nothing to a port that came as a send right");
    for (int i = 0; i < 2; i++) {
        const char *kind = i == 0 ? "semaphore" : "timer";
        int status = hostile_status(kind, 0);

        check(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL &&
                  strcmp(printed, OBJECT_MADE) == 0,
              "the client that names a %s: status %#x [%.200s]", kind, (unsigned)status, printed);
    }
    expect(0, 0, "print system/org.graphyx.control", "state");
    say("the kernel ends a client that names a semaphore or a timer, and launchd lives");
    test_immovable_right();
}

/* ---- the end ---- */

static void test_end(void)
{
    pid_t agent = kickstart("kickstart -p " GUI "/" AGENT);
    uint64_t begin = now_us();

    for (int i = 0; i < 10; i++) {
        expect(0, 0, "print system", "org.graphyx.control");
    }
    say("times: launchctl print system %llu us", (now_us() - begin) / 10);
    expect(0, EBUSY, "bootout user/1001", NULL);
    expect(USER, 0, "bootout " GUI, NULL);
    check(kill(agent, 0) != 0 && errno == ESRCH, "the agent %d outlives its domain", (int)agent);
    expect(0, 0, "bootout user/1001", NULL);
    expect(0, NO_DOMAIN, "print " GUI, NULL);
    expect(0, NO_DOMAIN, "print user/1001", NULL);
    say("a domain ends with its agents");
}

int main(int argc, char **argv)
{
    test_name = "control";
    if (argc > 1 && strcmp(argv[1], "agent") == 0) {
        run_agent();
    }
    if (argc > 2 && strcmp(argv[1], "report") == 0) {
        run_report(argv[2]);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "processes") == 0) {
        run_processes();
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "three") == 0) {
        return 3;
    }
    if (argc > 1 && strcmp(argv[1], "stay") == 0) {
        /* A job that does nothing until it is ended. */
        for (;;) {
            (void)pause();
        }
    }
    if (argc > 3 && strcmp(argv[1], "as") == 0) {
        run_as((uid_t)strtoul(argv[2], NULL, 10), argv + 3);
    }
    if (argc > 3 && strcmp(argv[1], "hostile") == 0) {
        run_hostile(argv[2], atoi(argv[3]));
        return 0;
    }
    test_commands();
    test_wait_exit();
    test_hostile();
    test_hostile_ports();
    test_end();
    mark_done("control");
    /* It makes a thousand jobs, so it waits until launchd was measured. */
    expect(0, 0, "kickstart system/org.graphyx.demand", NULL);
    return 0;
}
