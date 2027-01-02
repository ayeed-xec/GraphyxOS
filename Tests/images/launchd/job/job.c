/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A job launchd starts in the L1 test image. Each tag exercises one part of
 * the L1 contract:
 *   ok / fail        argument, environment and umask report; fail exits 3
 *   keys             everything xpcproxy applied: ids, groups, cwd, umask,
 *                    nice, limits, stdin, argv, environment
 *   reader           copies /private/tmp/keys.out and keys.err to the console
 *   orphan <tag>     forks a child that writes after two seconds; launchd
 *                    kills it with its process group unless AbandonProcessGroup
 *   crash            kills itself with SIGSEGV so the throttle can be observed
 *   stopped          stops itself with SIGSTOP: launchd leaves it alone, and it goes on
 *                    when it is continued
 *   stopped-peer     while that job is stopped: an orphan that ends is reaped, and so is
 *                    this job; then it continues the stopped one
 *   stubborn         ignores SIGTERM until ExitTimeOut's SIGKILL
 *   stopper          waits for every marker, or for one that says a check of the
 *                    XPC services failed, checks kill(1, SIGTERM) is EPERM,
 *                    then becomes shutdown -h now. With launchd-restarts=1 in the
 *                    boot arguments it restarts the machine a moment after the start,
 *                    whatever the other jobs do by then */

#include "../shared/guest.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <mach/mach.h>
#include <mach/mach_traps.h>
#include <mach/mig_errors.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Counts the starts of a job that launchd restarts, up to three: <tag>-1 to <tag>-3. */
static void mark_start(const char *tag)
{
    char name[64];
    int start;

    for (start = 1; start <= 3; start++) {
        snprintf(name, sizeof(name), "%s-%d", tag, start);
        if (!marker_exists(name)) {
            mark_done(name);
            return;
        }
    }
}

static int group_cmp(const void *a, const void *b)
{
    gid_t x = *(const gid_t *)a;
    gid_t y = *(const gid_t *)b;

    return (x > y) - (x < y);
}

static void run_keys(int argc, char **argv)
{
    char cwd[512];
    char stdin_line[128];
    const char *env = getenv("GRAPH_TEST");
    const char *second = getenv("GRAPH_SECOND");
    const char *path = getenv("PATH");
    struct rlimit rl;
    gid_t gids[64];
    int ngroups = getgroups(64, gids);
    int i;
    mode_t mask;
    int nice;

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        snprintf(cwd, sizeof(cwd), "(error)");
    }
    mask = umask(0);
    (void)umask(mask);
    errno = 0;
    nice = getpriority(PRIO_PROCESS, 0);
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
        rl.rlim_cur = rl.rlim_max = 0;
    }
    if (ngroups < 0) {
        ngroups = 0;
    }
    qsort(gids, (size_t)ngroups, sizeof(gids[0]), group_cmp);
    stdin_line[0] = '\0';
    if (fgets(stdin_line, sizeof(stdin_line), stdin) == NULL) {
        strcpy(stdin_line, "(eof)");
    }
    stdin_line[strcspn(stdin_line, "\r\n")] = '\0';

    printf("keys: pid=%d\n", (int)getpid());
    printf("keys: uid=%u gid=%u egid=%u\n", (unsigned)getuid(), (unsigned)getgid(),
           (unsigned)getegid());
    printf("keys: groups=");
    for (i = 0; i < ngroups; i++) {
        printf("%s%u", i > 0 ? "," : "", (unsigned)gids[i]);
    }
    printf("\n");
    printf("keys: cwd=%s\n", cwd);
    printf("keys: umask=%03o\n", (unsigned)mask);
    printf("keys: nice=%d\n", nice);
    printf("keys: nofile=%llu/%llu\n", (unsigned long long)rl.rlim_cur,
           (unsigned long long)rl.rlim_max);
    printf("keys: argv0=%s argc=%d\n", argv[0], argc);
    printf("keys: env=%s second=%s path=%s\n", env != NULL ? env : "(unset)",
           second != NULL ? second : "(unset)", path != NULL ? path : "(unset)");
    printf("keys: stdin=%s\n", stdin_line);
    fprintf(stderr, "keys: err-marker\n");
    printf("keys: done\n");
    fflush(stdout);
    fflush(stderr);
    mark_done("keys");
}

static void run_reader(void)
{
    char line[512];
    FILE *f;
    int tries;
    int ready = 0;

    for (tries = 0; tries < 1200 && !ready; tries++) {
        int saw_err = 0;

        f = fopen(MARKER_DIR "/keys.err", "r");
        if (f != NULL) {
            while (fgets(line, sizeof(line), f) != NULL) {
                if (strstr(line, "keys: err-marker") != NULL) {
                    saw_err = 1;
                }
            }
            fclose(f);
        }
        f = fopen(MARKER_DIR "/keys.out", "r");
        if (f != NULL) {
            int saw_done = 0;

            while (fgets(line, sizeof(line), f) != NULL) {
                if (strstr(line, "keys: done") != NULL) {
                    saw_done = 1;
                }
            }
            fclose(f);
            if (saw_done && saw_err) {
                ready = 1;
                break;
            }
        }
        usleep(100000);
    }
    if (!ready) {
        printf("reader: timeout\n");
        fflush(stdout);
        mark_done("reader");
        return;
    }
    f = fopen(MARKER_DIR "/keys.out", "r");
    if (f != NULL) {
        while (fgets(line, sizeof(line), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            printf("reader: out-line: %s\n", line);
        }
        fclose(f);
    }
    f = fopen(MARKER_DIR "/keys.err", "r");
    if (f != NULL) {
        while (fgets(line, sizeof(line), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            printf("reader: err-line: %s\n", line);
        }
        fclose(f);
    }
    fflush(stdout);
    mark_done("reader");
}

static void run_stopped(void)
{
    printf("stopped: begin pid=%d\n", (int)getpid());
    fflush(stdout);
    raise(SIGSTOP);
    printf("stopped: went on pid=%d\n", (int)getpid());
    fflush(stdout);
    mark_done("stopped");
}

/* The child of launchd that a signal has stopped, or 0. */
static pid_t stopped_child_of_launchd(void)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0};
    struct kinfo_proc *all;
    size_t size = 0;
    pid_t found = 0;

    if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0) {
        return 0;
    }
    size += 64 * sizeof(*all);
    all = malloc(size);
    if (all == NULL) {
        return 0;
    }
    if (sysctl(mib, 4, all, &size, NULL, 0) == 0) {
        for (size_t i = 0; i < size / sizeof(*all); i++) {
            if (all[i].kp_eproc.e_ppid == 1 && all[i].kp_proc.p_stat == SSTOP) {
                found = all[i].kp_proc.p_pid;
                break;
            }
        }
    }
    free(all);
    return found;
}

/* Waits until its parent has reaped the process: an ended one that waits for that still is. */
static bool reaped(pid_t pid)
{
    for (int i = 0; i < 6000; i++) {
        if (kill(pid, 0) != 0 && errno == ESRCH) {
            return true;
        }
        usleep(10000);
    }
    return false;
}

static void run_stopped_peer(void)
{
    const pid_t self = getpid();
    pid_t stopped = 0;
    pid_t orphan = 0;
    pid_t child;
    int fds[2];
    int status;

    for (int i = 0; i < 6000 && stopped == 0; i++) {
        stopped = stopped_child_of_launchd();
        if (stopped == 0) {
            usleep(10000);
        }
    }
    if (stopped == 0 || pipe(fds) != 0) {
        printf("stopped-peer: FAIL no stopped job\n");
        fflush(stdout);
        return;
    }
    /* An orphan that ends: its parent is gone first, so launchd is the one that reaps it. */
    child = fork();
    if (child == 0) {
        const pid_t parent = getpid();
        pid_t grandchild = fork();

        if (grandchild == 0) {
            while (getppid() == parent) {
                usleep(1000);
            }
            _exit(0);
        }
        (void)write(fds[1], &grandchild, sizeof(grandchild));
        _exit(0);
    }
    if (child < 0 || read(fds[0], &orphan, sizeof(orphan)) != (ssize_t)sizeof(orphan) ||
        orphan <= 0 || waitpid(child, &status, 0) != child) {
        printf("stopped-peer: FAIL no orphan\n");
        fflush(stdout);
        return;
    }
    if (!reaped(orphan) || stopped_child_of_launchd() != stopped) {
        printf("stopped-peer: FAIL orphan=%d not reaped, or pid=%d not stopped\n", (int)orphan,
               (int)stopped);
        fflush(stdout);
        return;
    }
    printf("stopped-peer: orphan reaped while pid=%d is stopped\n", (int)stopped);
    fflush(stdout);
    /* This job ends now. What it leaves behind sees it reaped, and continues the other. */
    child = fork();
    if (child == 0) {
        (void)setsid();
        if (!reaped(self) || stopped_child_of_launchd() != stopped) {
            printf("stopped-peer: FAIL job not reaped, or pid=%d not stopped\n", (int)stopped);
            fflush(stdout);
            _exit(1);
        }
        printf("stopped-peer: job reaped while pid=%d is stopped\n", (int)stopped);
        fflush(stdout);
        (void)kill(stopped, SIGCONT);
        _exit(0);
    }
}

static void run_orphan(const char *tag)
{
    pid_t parent = getpid();
    pid_t child = fork();

    if (child == 0) {
        /* The parent exits once /tmp is mounted; launchd acts on that exit. */
        while (getppid() == parent) {
            usleep(10000);
        }
        usleep(2000000);
        printf("orphan: survived tag=%s pid=%d\n", tag, (int)getpid());
        fflush(stdout);
        mark_done(tag);
        _exit(0);
    }
    printf("job: orphan parent tag=%s child=%d\n", tag, (int)child);
    fflush(stdout);
    mark_done(tag);
    _exit(0);
}

static void restart_soon(void)
{
    static const char *const words[][4] = {{"/sbin/shutdown", "shutdown", "-r", "now"},
                                           {"/sbin/reboot", "reboot", NULL, NULL},
                                           {"/bin/launchctl", "launchctl", "reboot", NULL}};
    const char *const *w = words[arc4random_uniform(3)];
    unsigned wait_ms = arc4random_uniform(4000);

    printf("job: stopper running %s in %u ms\n", w[0], wait_ms);
    fflush(stdout);
    usleep(wait_ms * 1000);
    execl(w[0], w[1], w[2], w[3], NULL);
    printf("job: stopper has no %s: %d\n", w[0], errno);
    fflush(stdout);
}

static void run_stopper(void)
{
    static const char *const wait_for[] = {
        "keys",       "reader",       "abandon-true",  "crash-3",         "fail-3",
        "mach-start", "mach-lookups", "mach-echo-2",   "mach-queue",      "mach-wrong",
        "mach-bad",   "mach-die-2",   "mach-register", "xpc-many",        "control",
        "demand",     "leave",        "events",        "events-outsider", "events-dynamic",
        "stopped",
    };
    char boot_arguments[1024] = "";
    size_t size = sizeof(boot_arguments) - 1;
    const int count = (int)(sizeof(wait_for) / sizeof(wait_for[0]));
    struct timespec last = {0, 0};
    int missing = count;
    int quiet = 0;
    int i;

    if (sysctlbyname("kern.bootargs", boot_arguments, &size, NULL, 0) == 0 &&
        strstr(boot_arguments, "launchd-restarts=1") != NULL) {
        restart_soon();
        return;
    }

    /* A slow machine may take long for the whole. But when nobody has made a marker for ten
     * minutes, the test stands still: say which parts are missing, and end the machine all the
     * same. */
    while (missing != 0 && quiet < 6000 && !marker_exists("xpc-failed")) {
        struct stat st;
        bool made = stat(MARKER_DIR, &st) == 0 && (st.st_mtimespec.tv_sec != last.tv_sec ||
                                                   st.st_mtimespec.tv_nsec != last.tv_nsec);

        if (made) {
            last = st.st_mtimespec;
        }
        missing = 0;
        for (i = 0; i < count; i++) {
            missing += marker_exists(wait_for[i]) ? 0 : 1;
        }
        quiet = made ? 0 : quiet + 1;
        if (missing != 0) {
            usleep(100000);
        }
    }
    if (missing != 0 && !marker_exists("xpc-failed")) {
        for (i = 0; i < count; i++) {
            if (!marker_exists(wait_for[i])) {
                printf("job: stopper still waits for %s\n", wait_for[i]);
            }
        }
        fflush(stdout);
        execl("/sbin/shutdown", "shutdown", "-h", "now", NULL);
        printf("job: stopper has no shutdown: %d\n", errno);
    }
    else {
        sleep(3);
        errno = 0;
        if (kill(1, SIGTERM) == 0 || errno != EPERM) {
            printf("job: stopper kill(1, SIGTERM) did not fail with EPERM: %d\n", errno);
        }
        else {
            printf("job: stopper kill(1, SIGTERM) failed with EPERM\n");
            printf("job: stopper running shutdown -h now\n");
            fflush(stdout);
            execl("/sbin/shutdown", "shutdown", "-h", "now", NULL);
            printf("job: stopper has no shutdown: %d\n", errno);
        }
    }
    fflush(stdout);
    for (;;) {
        pause();
    }
}

#define MACH_ECHO_SERVICE "com.graphyx.mach.echo"
#define MACH_DIE_SERVICE "com.graphyx.mach.die"
#define MACH_REGISTER_SERVICE "com.graphyx.mach.register"
#define MACH_REGISTERED_NAME "com.graphyx.mach.registered"
#define MACH_ALIAS_NAME "com.graphyx.mach.alias"
#define MACH_TEST_MSG 4101

static void mach_wait_marker(const char *tag, int seconds)
{
    int tries;

    for (tries = 0; tries < seconds * 10; tries++) {
        if (marker_exists(tag)) {
            return;
        }
        usleep(100000);
    }
    printf("mach: timeout waiting for %s\n", tag);
    fflush(stdout);
}

static kern_return_t mach_send_raw(mach_port_t to, mach_msg_id_t id, int complex, mach_port_t reply)
{
    struct {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t desc;
    } m;

    memset(&m, 0, sizeof(m));
    m.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,
                                      reply != MACH_PORT_NULL ? MACH_MSG_TYPE_MAKE_SEND_ONCE : 0);
    m.head.msgh_size = (mach_msg_size_t)sizeof(m.head);
    m.head.msgh_remote_port = to;
    m.head.msgh_local_port = reply;
    m.head.msgh_id = id;
    if (complex) {
        m.head.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        m.head.msgh_size = (mach_msg_size_t)sizeof(m);
        m.body.msgh_descriptor_count = 1;
        m.desc.name = bootstrap_port;
        m.desc.disposition = MACH_MSG_TYPE_COPY_SEND;
        m.desc.type = MACH_MSG_PORT_DESCRIPTOR;
    }
    return mach_msg(&m.head, MACH_SEND_MSG, m.head.msgh_size, 0, MACH_PORT_NULL,
                    MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
}

static void mach_expect_reply(const char *what, mach_port_t reply)
{
    unsigned char buf[64];
    mach_msg_header_t *h = (mach_msg_header_t *)(void *)buf;
    mach_msg_return_t mr;
    kern_return_t code = 0;

    memset(buf, 0, sizeof(buf));
    mr = mach_msg(h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, (mach_msg_size_t)sizeof(buf), reply, 10000,
                  MACH_PORT_NULL);
    if (mr != MACH_MSG_SUCCESS) {
        printf("%s: no reply from bootstrap (%d)\n", what, (int)mr);
        fflush(stdout);
        return;
    }
    if (h->msgh_size >= sizeof(mach_msg_header_t) + sizeof(kern_return_t)) {
        memcpy(&code, buf + h->msgh_size - sizeof(kern_return_t), sizeof(code));
    }
    printf("%s: bootstrap replied %d\n", what, (int)code);
    fflush(stdout);
}

static mach_msg_id_t mach_receive(mach_port_t port, int seconds)
{
    unsigned char buf[128];
    mach_msg_header_t *h = (mach_msg_header_t *)(void *)buf;
    mach_msg_return_t mr;

    memset(buf, 0, sizeof(buf));
    mr = mach_msg(h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, (mach_msg_size_t)sizeof(buf), port,
                  (mach_msg_timeout_t)(seconds * 1000), MACH_PORT_NULL);
    if (mr != MACH_MSG_SUCCESS) {
        return -1;
    }
    return h->msgh_id;
}

static void mach_echo_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_check_in(bootstrap_port, MACH_ECHO_SERVICE, &sp);
    mach_msg_id_t id;

    if (kr != KERN_SUCCESS) {
        printf("mach-echo: check-in failed: %s\n", bootstrap_strerror(kr));
        fflush(stdout);
        _exit(1);
    }
    id = mach_receive(sp, 30);
    if (id < 0) {
        printf("mach-echo: receive failed\n");
        fflush(stdout);
        _exit(1);
    }
    printf("mach-echo: got msg id=%d\n", (int)id);
    fflush(stdout);
    mark_start("mach-echo");
    _exit(0);
}

/* Its first run exits without reading the message that started it; the message
 * comes back to launchd with the receive right and starts the second run. */
static void mach_die_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_check_in(bootstrap_port, MACH_DIE_SERVICE, &sp);
    mach_msg_id_t id;

    if (kr != KERN_SUCCESS) {
        printf("mach-die: check-in failed: %s\n", bootstrap_strerror(kr));
        fflush(stdout);
        _exit(1);
    }
    if (!marker_exists("mach-die-1")) {
        mark_done("mach-die-1");
        printf("mach-die: died holding the port\n");
        fflush(stdout);
        _exit(0);
    }
    id = mach_receive(sp, 30);
    if (id < 0) {
        printf("mach-die: receive failed\n");
        fflush(stdout);
        _exit(1);
    }
    printf("mach-die: restart got msg id=%d\n", (int)id);
    fflush(stdout);
    mark_done("mach-die-2");
    _exit(0);
}

static void mach_start_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_look_up(bootstrap_port, MACH_ECHO_SERVICE, &sp);

    if (kr != KERN_SUCCESS) {
        printf("mach-start: lookup failed: %s\n", bootstrap_strerror(kr));
        fflush(stdout);
        _exit(1);
    }
    kr = mach_send_raw(sp, MACH_TEST_MSG, 0, MACH_PORT_NULL);
    if (kr != KERN_SUCCESS) {
        printf("mach-start: send failed: %d\n", (int)kr);
        fflush(stdout);
        _exit(1);
    }
    printf("mach-start: sent id=%d\n", MACH_TEST_MSG);
    fflush(stdout);
    (void)mach_port_deallocate(mach_task_self(), sp);
    mark_done("mach-start");
}

static void mach_lookup_main(void)
{
    int i;
    int ok = 0;

    for (i = 0; i < 100; i++) {
        mach_port_t sp = MACH_PORT_NULL;

        if (bootstrap_look_up(bootstrap_port, MACH_ECHO_SERVICE, &sp) != KERN_SUCCESS) {
            printf("mach-lookup: lookup %d failed\n", i);
            break;
        }
        (void)mach_port_deallocate(mach_task_self(), sp);
        ok++;
    }
    printf("mach-lookup: %d lookups ok\n", ok);
    fflush(stdout);
    if (ok != 100) {
        _exit(1);
    }
    mark_done("mach-lookups");
}

static void mach_queue_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr;

    mach_wait_marker("mach-echo-1", 60);
    kr = bootstrap_look_up(bootstrap_port, MACH_ECHO_SERVICE, &sp);
    if (kr != KERN_SUCCESS) {
        printf("mach-queue: lookup failed: %s\n", bootstrap_strerror(kr));
        fflush(stdout);
        _exit(1);
    }
    kr = mach_send_raw(sp, MACH_TEST_MSG, 0, MACH_PORT_NULL);
    (void)mach_port_deallocate(mach_task_self(), sp);
    if (kr != KERN_SUCCESS) {
        printf("mach-queue: send failed: %d\n", (int)kr);
        fflush(stdout);
        _exit(1);
    }
    printf("mach-queue: sent id=%d\n", MACH_TEST_MSG);
    fflush(stdout);
    mach_wait_marker("mach-echo-2", 60);
    if (!marker_exists("mach-echo-2")) {
        _exit(1);
    }
    printf("mach-queue: restart received queued message\n");
    fflush(stdout);
    mark_done("mach-queue");
}

static void mach_wrong_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_check_in(bootstrap_port, MACH_ECHO_SERVICE, &sp);

    if (kr == KERN_SUCCESS) {
        printf("mach-wrong: check-in succeeded; FAIL\n");
        fflush(stdout);
        _exit(1);
    }
    printf("mach-wrong: check-in refused: %s\n", bootstrap_strerror(kr));
    fflush(stdout);
    mark_done("mach-wrong");
}

static mach_msg_return_t mach_send_bad_complex(mach_port_t to, mach_msg_id_t id)
{
    struct {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t desc;
    } m;

    memset(&m, 0, sizeof(m));
    m.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX;
    m.head.msgh_size = (mach_msg_size_t)sizeof(m);
    m.head.msgh_remote_port = to;
    m.head.msgh_id = id;
    m.body.msgh_descriptor_count = 1;
    m.desc.name = bootstrap_port;
    m.desc.disposition = MACH_MSG_TYPE_COPY_SEND;
    m.desc.type = MACH_MSG_PORT_DESCRIPTOR;
    return mach_msg(&m.head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, m.head.msgh_size, 0, MACH_PORT_NULL,
                    1000, MACH_PORT_NULL);
}

static int mach_wait_reply_code(mach_port_t reply, kern_return_t *code)
{
    unsigned char buf[64];
    mach_msg_header_t *h = (mach_msg_header_t *)(void *)buf;
    mach_msg_return_t mr;

    memset(buf, 0, sizeof(buf));
    mr = mach_msg(h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, (mach_msg_size_t)sizeof(buf), reply, 10000,
                  MACH_PORT_NULL);
    if (mr != MACH_MSG_SUCCESS) {
        return -1;
    }
    *code = 0;
    if (h->msgh_size >= sizeof(mach_msg_header_t) + sizeof(kern_return_t)) {
        memcpy(code, buf + h->msgh_size - sizeof(kern_return_t), sizeof(*code));
    }
    return 0;
}

static void mach_bad_main(void)
{
    mach_port_t reply;
    kern_return_t kr;

    reply = make_reply_port();
    if (reply == MACH_PORT_NULL) {
        printf("mach-bad: no reply port\n");
        fflush(stdout);
        _exit(1);
    }
    kr = mach_send_raw(bootstrap_port, 999, 1, reply);
    if (kr != KERN_SUCCESS) {
        printf("mach-bad: send failed: %d\n", (int)kr);
        fflush(stdout);
        _exit(1);
    }
    mach_expect_reply("mach-bad", reply);
    (void)mach_port_destruct(mach_task_self(), reply, 0, 0);

    reply = make_reply_port();
    if (reply == MACH_PORT_NULL) {
        printf("mach-bad: no reply port\n");
        fflush(stdout);
        _exit(1);
    }
    kr = mach_send_raw(bootstrap_port, 401, 0, reply);
    if (kr != KERN_SUCCESS) {
        printf("mach-bad: short send failed: %d\n", (int)kr);
        fflush(stdout);
        _exit(1);
    }
    mach_expect_reply("mach-bad", reply);
    (void)mach_port_destruct(mach_task_self(), reply, 0, 0);

    {
        task_t ltask = MACH_PORT_NULL;
        unsigned ports_before = 0;
        unsigned ports_after = 0;
        uint64_t mem_before = 0;
        uint64_t mem_after = 0;
        kern_return_t code = 0;
        int sent = 0;
        int i;

        kr = task_for_pid(mach_task_self(), 1, &ltask);
        if (kr != KERN_SUCCESS) {
            printf("mach-bad: task_for_pid failed: %d\n", (int)kr);
            fflush(stdout);
            _exit(1);
        }
        if (task_usage(ltask, &ports_before, &mem_before) != 0) {
            printf("mach-bad: launchd stats failed\n");
            fflush(stdout);
            _exit(1);
        }
        for (i = 0; i < 10000; i++) {
            mach_msg_return_t mr;

            while (((mr = mach_send_bad_complex(bootstrap_port, (mach_msg_id_t)(900 + (i % 50)))) ==
                    MACH_SEND_TIMED_OUT) ||
                   mr == MACH_SEND_NO_BUFFER) {
                (void)usleep(1000);
            }
            if (mr != MACH_MSG_SUCCESS) {
                printf("mach-bad: malformed send %d failed: %d\n", i, (int)mr);
                fflush(stdout);
                _exit(1);
            }
            sent++;
        }
        reply = make_reply_port();
        if (reply == MACH_PORT_NULL) {
            printf("mach-bad: no sentinel reply port\n");
            fflush(stdout);
            _exit(1);
        }
        kr = mach_send_raw(bootstrap_port, 999, 1, reply);
        if (kr != KERN_SUCCESS || mach_wait_reply_code(reply, &code) != 0 || code == 0) {
            printf("mach-bad: sentinel failed: %d\n", (int)kr);
            fflush(stdout);
            _exit(1);
        }
        (void)mach_port_destruct(mach_task_self(), reply, 0, 0);
        if (task_usage(ltask, &ports_after, &mem_after) != 0) {
            printf("mach-bad: launchd stats failed\n");
            fflush(stdout);
            _exit(1);
        }
        (void)mach_port_deallocate(mach_task_self(), ltask);
        printf("mach-bad: sent %d malformed complex messages\n", sent);
        printf("mach-bad: launchd ports %u -> %u\n", ports_before, ports_after);
        printf("mach-bad: launchd memory %llu -> %llu\n", (unsigned long long)mem_before,
               (unsigned long long)mem_after);
        fflush(stdout);
        if (ports_after > ports_before + 8 || mem_after > mem_before + 65536) {
            printf("mach-bad: launchd grew; FAIL\n");
            fflush(stdout);
            _exit(1);
        }
        printf("mach-bad: launchd ports and memory stable\n");
        fflush(stdout);
    }
    mark_done("mach-bad");
}

static void mach_register_check(int ok, const char *what)
{
    if (ok) {
        return;
    }
    printf("mach-register: %s; FAIL\n", what);
    fflush(stdout);
    _exit(1);
}

/* Looks a name up, expects the port, and drops the right it was given. */
static int mach_name_is(const char *name, mach_port_t port)
{
    mach_port_t found = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_look_up(bootstrap_port, (char *)(uintptr_t)name, &found);

    if (kr != KERN_SUCCESS) {
        printf("mach-register: look-up of %s failed: %s\n", name, bootstrap_strerror(kr));
        return 0;
    }
    (void)mach_port_deallocate(mach_task_self(), found);
    return found == port;
}

/*
 * The first run registers a port of its own and a second name for its service
 * port, then exits with a message waiting in the service. launchd has to take
 * the service port back under the name it always had (xnu panics otherwise),
 * drop both registered names and start the job again for the message.
 */
static void mach_register_main(void)
{
    mach_port_t service = MACH_PORT_NULL;
    mach_port_t port = MACH_PORT_NULL;
    mach_port_t gone = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_check_in(bootstrap_port, MACH_REGISTER_SERVICE, &service);
    int i;

    mach_register_check(kr == KERN_SUCCESS, "check-in");
    if (marker_exists("mach-register-1")) {
        kr = bootstrap_look_up(bootstrap_port, MACH_REGISTERED_NAME, &gone);
        mach_register_check(kr == BOOTSTRAP_UNKNOWN_SERVICE, "registered name outlived its job");
        kr = bootstrap_look_up(bootstrap_port, MACH_ALIAS_NAME, &gone);
        mach_register_check(kr == BOOTSTRAP_UNKNOWN_SERVICE, "second name outlived its job");
        mach_register_check(mach_receive(service, 30) == MACH_TEST_MSG, "queued message");
        printf("mach-register: restart got msg id=%d, names gone\n", MACH_TEST_MSG);
        fflush(stdout);
        mark_done("mach-register");
        return;
    }

    kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
    mach_register_check(kr == KERN_SUCCESS, "allocate");
    kr = mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
    mach_register_check(kr == KERN_SUCCESS, "send right");
    kr = bootstrap_register(bootstrap_port, MACH_REGISTERED_NAME, port);
    mach_register_check(kr == KERN_SUCCESS, "register");
    for (i = 0; i < 10; i++) {
        mach_register_check(mach_name_is(MACH_REGISTERED_NAME, port), "look-up");
    }
    kr = bootstrap_register(bootstrap_port, MACH_REGISTERED_NAME, port);
    mach_register_check(kr == BOOTSTRAP_SERVICE_ACTIVE, "second register of one name");
    mach_register_check(mach_send_raw(port, MACH_TEST_MSG, 0, MACH_PORT_NULL) == KERN_SUCCESS,
                        "send");
    mach_register_check(mach_receive(port, 10) == MACH_TEST_MSG, "receive");
    printf("mach-register: registered port answers\n");

    kr = mach_port_insert_right(mach_task_self(), service, service, MACH_MSG_TYPE_MAKE_SEND);
    mach_register_check(kr == KERN_SUCCESS, "service send right");
    kr = bootstrap_register(bootstrap_port, MACH_ALIAS_NAME, service);
    mach_register_check(kr == KERN_SUCCESS, "register the service port");
    mach_register_check(mach_name_is(MACH_ALIAS_NAME, service), "look-up of the second name");
    mach_register_check(mach_send_raw(service, MACH_TEST_MSG, 0, MACH_PORT_NULL) == KERN_SUCCESS,
                        "send to the service");
    printf("mach-register: exiting with a message queued\n");
    fflush(stdout);
    mark_done("mach-register-1");
}

static void mach_die_client_main(void)
{
    mach_port_t sp = MACH_PORT_NULL;
    kern_return_t kr = bootstrap_look_up(bootstrap_port, MACH_DIE_SERVICE, &sp);

    if (kr != KERN_SUCCESS) {
        printf("mach-die: client lookup failed: %s\n", bootstrap_strerror(kr));
        fflush(stdout);
        _exit(1);
    }
    kr = mach_send_raw(sp, MACH_TEST_MSG, 0, MACH_PORT_NULL);
    (void)mach_port_deallocate(mach_task_self(), sp);
    if (kr != KERN_SUCCESS) {
        printf("mach-die: client send failed: %d\n", (int)kr);
        fflush(stdout);
        _exit(1);
    }
    mach_wait_marker("mach-die-2", 60);
    if (!marker_exists("mach-die-2")) {
        _exit(1);
    }
    printf("mach-die: client ok\n");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    const char *tag = argc > 1 ? argv[1] : "none";
    const char *env = getenv("GRAPH_TEST");
    mode_t mask;
    int i;

    if (strcmp(tag, "keys") == 0) {
        run_keys(argc, argv);
        return 0;
    }
    if (strcmp(tag, "reader") == 0) {
        run_reader();
        return 0;
    }
    if (strcmp(tag, "orphan") == 0) {
        run_orphan(argc > 2 ? argv[2] : "none");
        return 0;
    }
    if (strcmp(tag, "stopped") == 0) {
        run_stopped();
        return 0;
    }
    if (strcmp(tag, "stopped-peer") == 0) {
        run_stopped_peer();
        return 0;
    }
    if (strcmp(tag, "crash") == 0) {
        printf("job: crash pid=%d\n", (int)getpid());
        fflush(stdout);
        mark_start(tag);
        raise(SIGSEGV);
        return 0;
    }
    if (strcmp(tag, "stubborn") == 0) {
        signal(SIGTERM, SIG_IGN);
        signal(SIGINT, SIG_IGN);
        printf("job: stubborn pid=%d ignoring SIGTERM\n", (int)getpid());
        fflush(stdout);
        for (;;) {
            pause();
        }
    }
    if (strcmp(tag, "stopper") == 0) {
        run_stopper();
        return 0;
    }
    if (strcmp(tag, "mach-echo") == 0) {
        mach_echo_main();
        return 0;
    }
    if (strcmp(tag, "mach-die") == 0) {
        mach_die_main();
        return 0;
    }
    if (strcmp(tag, "mach-start") == 0) {
        mach_start_main();
        return 0;
    }
    if (strcmp(tag, "mach-lookup") == 0) {
        mach_lookup_main();
        return 0;
    }
    if (strcmp(tag, "mach-queue") == 0) {
        mach_queue_main();
        return 0;
    }
    if (strcmp(tag, "mach-wrong") == 0) {
        mach_wrong_main();
        return 0;
    }
    if (strcmp(tag, "mach-bad") == 0) {
        mach_bad_main();
        return 0;
    }
    if (strcmp(tag, "mach-register") == 0) {
        mach_register_main();
        return 0;
    }
    if (strcmp(tag, "mach-die-client") == 0) {
        mach_die_client_main();
        return 0;
    }

    mask = umask(0);
    (void)umask(mask);
    printf("job: %s argc=%d umask=%03o env=%s\n", tag, argc, (unsigned)mask,
           env != NULL ? env : "(unset)");
    for (i = 1; i < argc; i++) {
        printf("job: arg %d [%s]\n", i, argv[i]);
    }
    fflush(stdout);
    if (strcmp(tag, "stdio") == 0) {
        struct stat s1;
        struct stat s2;

        printf("job: stdio-leak stdout\n");
        fflush(stdout);
        fprintf(stderr, "job: stdio-leak stderr\n");
        fflush(stderr);
        if (fstat(STDOUT_FILENO, &s1) != 0 || fstat(STDERR_FILENO, &s2) != 0) {
            return 1;
        }
        if (!S_ISCHR(s1.st_mode) || !S_ISCHR(s2.st_mode)) {
            return 1;
        }
        if (s1.st_rdev != makedev(3, 2) || s2.st_rdev != makedev(3, 2)) {
            return 1;
        }
        return 0;
    }
    if (strcmp(tag, "session") == 0) {
        pid_t self = getpid();
        pid_t sid = getsid(0);
        pid_t pgrp = getpgrp();

        if (sid == self && pgrp == self) {
            struct rlimit files = {0, 0};

            /* What launchd was started with, not what it takes for itself. */
            (void)getrlimit(RLIMIT_NOFILE, &files);
            printf("job: session nofile=%llu\n", (unsigned long long)files.rlim_cur);
            printf("job: session sid=self pgrp=self\n");
            fflush(stdout);
            return 0;
        }
        printf("job: session sid=%d pgrp=%d pid=%d mismatch\n", (int)sid, (int)pgrp, (int)self);
        fflush(stdout);
        return 1;
    }
    if (strcmp(tag, "refused") == 0) {
        printf("job: refused ran\n");
        fflush(stdout);
        return 0;
    }
    if (strcmp(tag, "fail") == 0) {
        mark_start(tag);
        return 3;
    }
    return 0;
}
