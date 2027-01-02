/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * posix.c itself, over a model of what it asks xnu for (include/). The order of the system
 * calls is part of what is checked, so the model writes one letter for each of them. Nothing here
 * reaches a process or the power of the machine that runs the test.
 */

#include "jobwire.h"
#include "launchd.h"
#include "others.h"
#include "platform.h"
#include "suite.h"

#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <poll.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/coalition.h>
#include <sys/event.h>
#include <sys/eventfd.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

const struct platform *posix_platform(void);

#define ZOMBIE 990099
#define CHILDREN 8

struct child {
    pid_t pid;
    bool ended;
    int status;
    uint32_t space; /* 0: the kernel has no reason */
    uint64_t code;
    bool stopped; /* by a signal: xnu tells waitid of it whatever the options */
};

static struct model {
    char calls[256];
    size_t count;

    struct child children[CHILDREN];
    int wait_error;

    int watched[64];
    size_t nwatched;

    uint64_t next_coalition;
    uint32_t coalition_flags;
    int coalition_error;

    int spawn_error;
    pid_t next_pid;
    posix_spawnattr_t attr;
    int proxy;      /* the end of xpcproxy */
    int exec_kq;    /* where launchd waits for the program to be executed */
    pid_t set_up;   /* the process that it waits for */
    pid_t executed; /* an event that was not read yet */

    pid_t continued;

    pid_t processes[64];
    size_t nprocesses;
    int list_error;

    int howto;
    int reboot_error;
    char logged[LOG_LINE_MAX + 1];
    unsigned lines;
} m;

static void called(char what)
{
    if (m.count < sizeof(m.calls) - 1) {
        m.calls[m.count++] = what;
        m.calls[m.count] = '\0';
    }
}

static void forget_calls(void)
{
    m.count = 0;
    m.calls[0] = '\0';
}

static bool calls_were(const char *expected)
{
    bool same = strcmp(m.calls, expected) == 0;

    if (!same) {
        printf("calls \"%s\", expected \"%s\"\n", m.calls, expected);
    }
    forget_calls();
    return same;
}

static int fail(int error)
{
    errno = error;
    return -1;
}

/* ---- the kernel ---- */

int model_open(const char *path, int flags, ...)
{
    if (strcmp(path, "/dev/null") != 0) {
        return fail(ENOENT);
    }
    return open(path, flags);
}

int model_dup2(int from, int to)
{
    (void)from;
    return to;
}

int kqueue(void)
{
    return eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); /* ready only for a program that was executed */
}

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const void *timeout)
{
    int n = 0;

    (void)timeout;
    for (int i = 0; i < nchanges; i++) {
        if (changes[i].filter == EVFILT_PROC && (changes[i].flags & EV_ADD) != 0) {
            CHECK((changes[i].fflags & NOTE_EXEC) != 0);
            m.exec_kq = kq;
            m.set_up = (pid_t)changes[i].ident;
        }
    }
    if (m.exec_kq != 0 && kq == m.exec_kq) {
        eventfd_t count;

        if (nevents == 0 || m.executed == 0) {
            return 0;
        }
        EV_SET(&events[0], (uintptr_t)m.executed, EVFILT_PROC, 0, NOTE_EXEC, 0, NULL);
        m.executed = 0;
        (void)eventfd_read(m.exec_kq, &count); /* not ready any more */
        return 1;
    }
    for (int i = 0; i < nchanges; i++) {
        if (changes[i].filter == EVFILT_READ && (changes[i].flags & EV_ADD) != 0) {
            if (m.nwatched == sizeof(m.watched) / sizeof(m.watched[0])) {
                abort();
            }
            m.watched[m.nwatched++] = (int)changes[i].ident;
        }
    }
    for (size_t i = 0; i < m.nwatched && n < nevents;) {
        struct pollfd p = {m.watched[i], POLLIN, 0};

        (void)poll(&p, 1, 0);
        if ((p.revents & POLLNVAL) != 0) {
            m.watched[i] = m.watched[--m.nwatched]; /* closed */
            continue;
        }
        if (p.revents != 0) {
            EV_SET(&events[n], (uintptr_t)p.fd, EVFILT_READ, 0, 0, 0, NULL);
            n++;
        }
        i++;
    }
    return n;
}

int model_waitid(idtype_t type, id_t id, siginfo_t *info, int options)
{
    bool any = false;

    called(type == P_ALL ? 'i' : 'p');
    CHECK(type == P_ALL || type == P_PID);
    CHECK_INT(options, WEXITED | WNOHANG | WNOWAIT);
    if (m.wait_error != 0) {
        return fail(m.wait_error);
    }
    /*
     * As waitid_nocancel of xnu: its WSTOPPED is 0177 in the kernel, so each option asks for
     * stopped children too, and the first child in the list that has ended or is stopped is
     * the answer. WNOWAIT leaves a stopped one to be told again.
     */
    for (size_t i = 0; i < CHILDREN; i++) {
        const struct child *child = &m.children[i];

        if (child->pid == 0 || (type == P_PID && child->pid != (pid_t)id)) {
            continue;
        }
        any = true;
        if (child->ended || child->stopped) {
            info->si_signo = SIGCHLD;
            info->si_pid = child->pid;
            info->si_code = !child->ended              ? CLD_STOPPED
                            : WIFEXITED(child->status) ? CLD_EXITED
                                                       : CLD_KILLED;
            return 0;
        }
    }
    /* xnu does not write to info when nothing ended. */
    return any ? 0 : fail(ECHILD);
}

pid_t model_waitpid(pid_t pid, int *status, int options)
{
    called('w');
    CHECK_INT(options, WNOHANG);
    for (size_t i = 0; i < CHILDREN; i++) {
        if (m.children[i].pid == pid && m.children[i].ended) {
            *status = m.children[i].status;
            memset(&m.children[i], 0, sizeof(m.children[i]));
            return pid;
        }
    }
    return (pid_t)fail(ECHILD);
}

int proc_name(int pid, void *buffer, uint32_t buffersize)
{
    if (pid == ZOMBIE) {
        errno = ESRCH;
        return 0;
    }
    return snprintf(buffer, buffersize, "p%d", pid);
}

int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize)
{
    struct proc_exitreasonbasicinfo info;

    if (flavor == PROC_PIDT_SHORTBSDINFO) {
        /* Without the argument the kernel does not find a zombie. */
        CHECK_INT(arg, 0);
        if (pid == ZOMBIE) {
            errno = ESRCH;
            return 0;
        }
        memset(buffer, 0, (size_t)buffersize);
        return buffersize;
    }
    called('r');
    CHECK_INT(flavor, PROC_PIDEXITREASONBASICINFO);
    CHECK_INT(arg, 0);
    CHECK_INT(buffersize, 24);
    for (size_t i = 0; i < CHILDREN; i++) {
        const struct child *child = &m.children[i];

        if (child->pid == pid && child->space != 0) {
            memset(&info, 0, sizeof(info));
            info.beri_namespace = child->space;
            info.beri_code = child->code;
            memcpy(buffer, &info, sizeof(info));
            return (int)sizeof(info);
        }
    }
    errno = ENOENT;
    return 0;
}

int proc_listpids(uint32_t type, uint32_t typeinfo, void *buffer, int buffersize)
{
    size_t room = (size_t)buffersize / sizeof(pid_t);
    size_t n = m.nprocesses;

    if (type == PROC_PPID_ONLY) {
        /* The children of launchd, those that have ended too, in the kernel's order. */
        called('L');
        CHECK_INT(typeinfo, (uint32_t)getpid());
        if (m.list_error != 0) {
            errno = m.list_error;
            return -1;
        }
        n = 0;
        for (size_t i = 0; i < CHILDREN; i++) {
            if (m.children[i].pid != 0) {
                if (buffer != NULL && n < room) {
                    ((pid_t *)buffer)[n] = m.children[i].pid;
                }
                n++;
            }
        }
        if (buffer == NULL) {
            return (int)((n + 20) * sizeof(pid_t));
        }
        return (int)((n < room ? n : room) * sizeof(pid_t));
    }
    called('l');
    CHECK_INT(type, PROC_ALL_PIDS);
    CHECK_INT(typeinfo, 0);
    if (m.list_error != 0) {
        errno = m.list_error;
        return 0;
    }
    if (buffer == NULL) {
        return (int)((n + 20) * sizeof(pid_t));
    }
    n = n < room ? n : room;
    memcpy(buffer, m.processes, n * sizeof(pid_t));
    return (int)(n * sizeof(pid_t));
}

int proc_get_dirty(pid_t pid, uint32_t *flags)
{
    if (pid != 77) {
        return ESRCH;
    }
    *flags = 5;
    return 0;
}

int proc_terminate(pid_t pid, int *sig)
{
    if (pid != 77) {
        return ESRCH;
    }
    *sig = SIGKILL;
    return 0;
}

int model_kill(pid_t pid, int sig)
{
    called(sig == SIGCONT ? 'c' : 'k');
    m.continued = pid;
    return 0;
}

int model_reboot(int howto)
{
    m.howto = howto;
    return m.reboot_error != 0 ? fail(m.reboot_error) : 0;
}

int coalition_create(uint64_t *id, uint32_t flags)
{
    called('n');
    m.coalition_flags = flags;
    if (m.coalition_error != 0) {
        return fail(m.coalition_error);
    }
    *id = ++m.next_coalition;
    return 0;
}

int coalition_terminate(uint64_t id, uint32_t flags)
{
    CHECK_INT(flags, 0);
    return id == 9 ? 0 : fail(EALREADY);
}

int coalition_reap(uint64_t id, uint32_t flags)
{
    CHECK_INT(flags, 0);
    return id == 9 ? 0 : fail(EBUSY);
}

int sysctl(int *name, unsigned count, void *old, size_t *old_size, void *new_value, size_t size)
{
    (void)name, (void)count, (void)old, (void)old_size, (void)new_value, (void)size;
    return fail(ENOENT);
}

int sysctlbyname(const char *name, void *old, size_t *old_size, void *new_value, size_t size)
{
    (void)name, (void)old, (void)old_size, (void)new_value, (void)size;
    return fail(ENOENT);
}

int posix_spawnattr_init(posix_spawnattr_t *attr)
{
    memset(attr, 0, sizeof(*attr));
    return 0;
}

int posix_spawnattr_setcoalition_np(posix_spawnattr_t *attr, uint64_t id, int type, int role)
{
    CHECK_INT(role, COALITION_TASKROLE_NONE);
    attr->coalition_set = true;
    attr->coalition = id;
    attr->coalition_type = type;
    return 0;
}

#define ACCEPT(name, ...)                                                                          \
    int name(__VA_ARGS__)                                                                          \
    {                                                                                              \
        return 0;                                                                                  \
    }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
ACCEPT(posix_spawnattr_destroy, posix_spawnattr_t *attr)
ACCEPT(posix_spawnattr_setflags, posix_spawnattr_t *attr, short flags)
ACCEPT(posix_spawnattr_setsigdefault, posix_spawnattr_t *attr, const sigset_t *set)
ACCEPT(posix_spawnattr_setsigmask, posix_spawnattr_t *attr, const sigset_t *set)
ACCEPT(posix_spawnattr_setpgroup, posix_spawnattr_t *attr, pid_t group)
ACCEPT(posix_spawnattr_setprocesstype_np, posix_spawnattr_t *attr, int type)
ACCEPT(posix_spawnattr_setspecialport_np, posix_spawnattr_t *attr, uint32_t port, int which)
ACCEPT(posix_spawn_file_actions_init, posix_spawn_file_actions_t *actions)
ACCEPT(posix_spawn_file_actions_destroy, posix_spawn_file_actions_t *actions)
ACCEPT(posix_spawn_file_actions_addclose, posix_spawn_file_actions_t *actions, int descriptor)
#pragma GCC diagnostic pop

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *actions, int from, int to)
{
    CHECK_INT(to, JOBWIRE_FD);
    actions->request = from;
    return 0;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    called('s');
    (void)argv;
    (void)envp;
    CHECK(strcmp(path, "/usr/libexec/xpcproxy") == 0);
    m.attr = *attr;
    m.proxy = -1;
    if (m.spawn_error != 0) {
        return m.spawn_error;
    }
    m.proxy = dup(actions->request);
    *pid = ++m.next_pid;
    return 0;
}

/* ---- the tests ---- */

static const struct platform *p;
static struct log job_log;
static struct platform log_platform;

static void log_line(void *ctx, enum log_level level, const char *line, size_t length)
{
    (void)ctx;
    (void)level;
    memcpy(m.logged, line, length);
    m.logged[length] = '\0';
    m.lines++;
}

static void *wire_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *wire_realloc(void *ctx, void *old, size_t size)
{
    (void)ctx;
    return realloc(old, size);
}

static void wire_free(void *ctx, void *old)
{
    (void)ctx;
    free(old);
}

static struct spawn_request request(void)
{
    static char program[] = "/bin/job";
    static char *argv[] = {program, NULL};
    static char *envp[] = {NULL};
    struct spawn_request req;

    memset(&req, 0, sizeof(req));
    req.program = program;
    req.argv = argv;
    req.envp = envp;
    req.new_session = true;
    return req;
}

static int descriptors(void)
{
    int count = 0;

    for (int fd = 0; fd < 256; fd++) {
        count += fcntl(fd, F_GETFD) >= 0;
    }
    return count;
}

/* What xpcproxy reads, as it reads it. */
static void read_request(struct jobwire_spec *spec)
{
    const struct jobwire_alloc mem = {NULL, wire_alloc, wire_realloc, wire_free};
    unsigned char *bytes = NULL;
    size_t length = 0;

    memset(spec, 0, sizeof(*spec));
    CHECK_INT(jobwire_read_fd(m.proxy, &mem, &bytes, &length), 0);
    CHECK_INT(jobwire_decode(&mem, bytes, length, spec), 0);
    free(bytes);
}

static void free_request(struct jobwire_spec *spec)
{
    const struct jobwire_alloc mem = {NULL, wire_alloc, wire_realloc, wire_free};

    jobwire_spec_free(&mem, spec);
}

/* The program runs: the kernel says that it was executed, and its end of the channel closes. */
static void close_proxy(void)
{
    uint32_t woken = 0;

    m.executed = m.set_up;
    (void)eventfd_write(m.exec_kq, 1);
    (void)close(m.proxy);
    p->wait_events(p->ctx, 0, 0, &woken);
    CHECK((woken & WAKE_SOCKET) != 0);
}

static void test_spawn(void)
{
    struct spawn_request req = request();
    struct jobwire_spec spec;
    int before = descriptors();
    pid_t pid = 0;
    pid_t up = 0;

    /* A coalition of its own, and nothing else asked for. */
    req.coalition = 40;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    CHECK(calls_were("s"));
    CHECK(m.attr.coalition_set && m.attr.coalition == 40);
    CHECK_INT(m.attr.coalition_type, COALITION_TYPE_RESOURCE);
    read_request(&spec);
    CHECK(spec.track_flags == 0 && !spec.low_priority_io && !spec.low_priority_background_io);
    free_request(&spec);
    CHECK_INT(p->next_set_up(p->ctx, &up), 0);
    close_proxy();
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    CHECK_INT(up, pid);
    CHECK(calls_were(""));

    req.low_priority_io = true;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    read_request(&spec);
    CHECK(spec.track_flags == 0 && spec.low_priority_io && !spec.low_priority_background_io);
    free_request(&spec);
    close_proxy();
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    req.low_priority_io = false;
    req.low_priority_background_io = true;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    read_request(&spec);
    CHECK(spec.track_flags == 0 && !spec.low_priority_io && spec.low_priority_background_io);
    free_request(&spec);
    close_proxy();
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    CHECK_INT(descriptors(), before);
    forget_calls();
}

/* xpcproxy tells libxpc in the program; launchd itself has nothing more to do. */
static void test_transactions(void)
{
    struct spawn_request req = request();
    struct jobwire_spec spec;
    pid_t pid = 0;
    pid_t up = 0;

    req.coalition = 40;
    req.track_flags = 3;
    req.idle_s = 45;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    read_request(&spec);
    CHECK_INT(spec.track_flags, 3);
    CHECK_INT(spec.idle_s, 45);
    free_request(&spec);
    close_proxy();
    CHECK(calls_were("s"));
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    CHECK_INT(up, pid);
}

static void test_shared_coalition(void)
{
    struct spawn_request req = request();
    int before = descriptors();
    pid_t pid = 0;
    pid_t up = 0;
    uint64_t shared;

    /* No memory in the kernel: the job does not go into launchd's coalition instead. */
    m.coalition_error = ENOMEM;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), ENOMEM);
    CHECK(calls_were("n"));
    m.coalition_error = 0;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    CHECK(calls_were("ns"));
    CHECK_INT(m.coalition_flags, 0); /* resource, and not privileged */
    shared = m.next_coalition;
    CHECK(m.attr.coalition_set && m.attr.coalition == shared);
    close_proxy();
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
    CHECK(calls_were("s"));
    CHECK(m.attr.coalition_set && m.attr.coalition == shared);
    close_proxy();
    CHECK_INT(p->next_set_up(p->ctx, &up), 1);

    m.spawn_error = EAGAIN;
    req.track_flags = 1;
    CHECK_INT(p->spawn_job(p->ctx, &req, &pid), EAGAIN);
    CHECK(calls_were("s"));
    CHECK_INT(p->next_set_up(p->ctx, &up), 0);
    m.spawn_error = 0;
    CHECK_INT(descriptors(), before);
}

/* A kernel without coalitions, or a launchd that may not make one. */
static void test_no_coalitions(void)
{
    struct spawn_request req = request();
    pid_t pid = 0;
    pid_t up = 0;

    m.coalition_error = EPERM;
    for (int i = 0; i < 2; i++) {
        CHECK_INT(p->spawn_job(p->ctx, &req, &pid), 0);
        CHECK(calls_were(i == 0 ? "ns" : "s"));
        CHECK(!m.attr.coalition_set);
        close_proxy();
        CHECK_INT(p->next_set_up(p->ctx, &up), 1);
    }
}

static void test_reap(void)
{
    struct exit_reason reason = {7, 7};
    pid_t pid = 0;
    int status = 0;

    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(calls_were("i"));
    m.children[0].pid = 100;
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(calls_were("i"));
    CHECK_INT(p->exit_reason(p->ctx, 100, &reason), ESRCH);

    m.children[1] = (struct child){101, true, SIGKILL, 1, 3, false};
    m.children[2] = (struct child){102, true, 3 << 8, 0, 0, false};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK(calls_were("irw"));
    CHECK_INT(pid, 101);
    CHECK_INT(status, SIGKILL);
    CHECK_INT(p->exit_reason(p->ctx, 101, &reason), 0);
    CHECK(reason.space == 1 && reason.code == 3);
    CHECK_INT(p->exit_reason(p->ctx, 102, &reason), ESRCH);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 102);
    CHECK_INT(status, 3 << 8);
    CHECK_INT(p->exit_reason(p->ctx, 101, &reason), ESRCH);
    CHECK_INT(p->exit_reason(p->ctx, 102, &reason), 0);
    CHECK(reason.space == 0 && reason.code == 0);
    forget_calls();

    /* The end of launchd's own program is not told. */
    others.state_program = 103;
    m.children[1] = (struct child){103, true, 0, 0, 0, false};
    m.children[2] = (struct child){104, true, 0, 5, 1, false};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK(calls_were("irwirw"));
    CHECK_INT(pid, 104);
    CHECK_INT(p->exit_reason(p->ctx, 104, &reason), 0);
    CHECK_INT(reason.space, 5);
    m.children[1] = (struct child){103, true, 0, 0, 0, false};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(calls_were("irwi"));

    m.wait_error = EINVAL;
    CHECK(p->reap(p->ctx, &pid, &status) < 0);
    CHECK(calls_were("i"));
    m.wait_error = 0;
    m.children[0].pid = 0;
}

/*
 * A job that is stopped has not ended. The kernel tells waitid of it first, each time, and
 * those that have ended stand behind it.
 */
static void test_stopped_child(void)
{
    pid_t pid = 0;
    int status = 0;

    forget_calls();
    m.children[0] = (struct child){.pid = 200, .stopped = true};
    CHECK_INT(p->ended(p->ctx, &pid), 0);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(m.children[0].pid == 200);
    forget_calls();

    /* Two that ended behind it are found, in their order, and it stays. */
    m.children[1] = (struct child){.pid = 201};
    m.children[2] = (struct child){.pid = 202, .ended = true, .status = 2 << 8};
    m.children[3] = (struct child){.pid = 203, .ended = true, .status = SIGKILL};
    CHECK_INT(p->ended(p->ctx, &pid), 1);
    CHECK_INT(pid, 202);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 202);
    CHECK_INT(status, 2 << 8);
    CHECK_INT(p->ended(p->ctx, &pid), 1);
    CHECK_INT(pid, 203);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 203);
    CHECK_INT(status, SIGKILL);
    CHECK_INT(p->ended(p->ctx, &pid), 0);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(m.children[0].pid == 200 && m.children[1].pid == 201);
    forget_calls();

    /*
     * A list that was not gone through to its end is worth nothing later. Two have ended behind
     * the stopped one and the first is taken; the stopped one goes on, so the second is named
     * without the list. It stops again and another ends: that one is found.
     */
    m.children[2] = (struct child){.pid = 206, .ended = true};
    m.children[3] = (struct child){.pid = 207, .ended = true};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 206);
    m.children[0].stopped = false;
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 207);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    m.children[0].stopped = true;
    m.children[1] = (struct child){.pid = 208, .ended = true};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 208);
    m.children[1] = (struct child){.pid = 201};
    /* The same when the caller took one and did not ask on. */
    m.children[2] = (struct child){.pid = 209, .ended = true};
    m.children[3] = (struct child){.pid = 210, .ended = true};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 209);
    m.children[3] = (struct child){0};
    m.children[1] = (struct child){.pid = 211, .ended = true};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 211);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    m.children[1] = (struct child){.pid = 201};
    forget_calls();

    /* Without ended(), as for the first in a turn. */
    m.children[2] = (struct child){.pid = 204, .ended = true, .status = 0};
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 204);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    forget_calls();

    /* Many behind it cost one list, not one list each. */
    for (size_t i = 2; i < CHILDREN; i++) {
        m.children[i] = (struct child){.pid = (pid_t)(300 + i), .ended = true};
    }
    for (size_t i = 2; i < CHILDREN; i++) {
        CHECK_INT(p->ended(p->ctx, &pid), 1);
        CHECK_INT(pid, (pid_t)(300 + i));
        CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    }
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    {
        size_t lists = 0;

        for (size_t i = 0; i < m.count; i++) {
            lists += m.calls[i] == 'L';
        }
        /* Taken twice, at the start and at the end, each time its length and itself. */
        CHECK(lists <= 4);
    }
    forget_calls();

    /* The list cannot be had: nothing is taken for ended, and the next turn asks again. */
    m.children[2] = (struct child){.pid = 205, .ended = true};
    m.list_error = ENOMEM;
    CHECK_INT(p->ended(p->ctx, &pid), 0);
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    m.list_error = 0;
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 205);

    forget_calls();

    /* It goes on, and ends as any other. */
    m.children[0].stopped = false;
    CHECK_INT(p->reap(p->ctx, &pid, &status), 0);
    CHECK(calls_were("i"));
    m.children[0].ended = true;
    CHECK_INT(p->reap(p->ctx, &pid, &status), 1);
    CHECK_INT(pid, 200);
    m.children[1].pid = 0;
    forget_calls();
}

static void test_process_list(void)
{
    pid_t pids[64];
    size_t count = 99;

    /* The kernel, some, launchd, some, and one that has ended. */
    m.nprocesses = 0;
    m.processes[m.nprocesses++] = 0;
    for (pid_t pid = 900001; pid < 900006; pid++) {
        m.processes[m.nprocesses++] = pid;
    }
    m.processes[m.nprocesses++] = getpid();
    for (pid_t pid = 900006; pid < 900011; pid++) {
        m.processes[m.nprocesses++] = pid;
    }
    m.processes[m.nprocesses++] = ZOMBIE;
    CHECK_INT(p->process_list(p->ctx, pids, 64, &count), 0);
    CHECK_INT(count, 10);
    for (int i = 0; i < 10; i++) {
        CHECK_INT(pids[i], 900001 + i);
    }
    m.nprocesses--;
    CHECK_INT(p->process_list(p->ctx, pids, 10, &count), 0);
    CHECK_INT(count, 10);
    CHECK_INT(pids[9], 900010);
    for (size_t cap = 0; cap < 10; cap++) {
        memset(pids, 0, sizeof(pids));
        CHECK_INT(p->process_list(p->ctx, pids, cap, &count), 0);
        CHECK(count > cap && count <= 40);
        for (size_t i = 0; i < 64; i++) {
            CHECK((pids[i] != 0) == (i < cap));
        }
    }
    m.list_error = ENOSYS;
    CHECK_INT(p->process_list(p->ctx, pids, 64, &count), ENOTSUP);
    m.list_error = ENOMEM;
    CHECK_INT(p->process_list(p->ctx, pids, 64, &count), ENOMEM);
    m.list_error = 0;
    forget_calls();
}

static void test_small_calls(void)
{
    uint64_t id = 0;
    uint32_t flags = 0;
    int sig = 0;
    char name[33];

    CHECK_INT(p->process_name(p->ctx, 77, name, sizeof(name)), 0);
    CHECK(strcmp(name, "p77") == 0);
    CHECK_INT(p->process_name(p->ctx, ZOMBIE, name, sizeof(name)), ESRCH);
    CHECK_INT(p->process_end(p->ctx, 77, &sig), 0);
    CHECK_INT(sig, SIGKILL);
    CHECK_INT(p->process_end(p->ctx, 78, &sig), ESRCH);
    CHECK_INT(p->process_dirty(p->ctx, 77, &flags), 0);
    CHECK_INT(flags, 5);
    CHECK_INT(p->process_dirty(p->ctx, 78, &flags), ESRCH);

    CHECK_INT(p->coalition_create(p->ctx, &id), 0);
    CHECK_INT(id, m.next_coalition);
    CHECK_INT(m.coalition_flags, 0);
    m.coalition_error = EPERM;
    CHECK_INT(p->coalition_create(p->ctx, &id), EPERM);
    m.coalition_error = 0;
    CHECK_INT(p->coalition_close(p->ctx, 9), 0);
    CHECK_INT(p->coalition_close(p->ctx, 8), EALREADY);
    CHECK_INT(p->coalition_reap(p->ctx, 9), 0);
    CHECK_INT(p->coalition_reap(p->ctx, 8), EBUSY);

    CHECK_INT(p->machine_end(p->ctx, false, false), 0);
    CHECK_INT(m.howto, RB_AUTOBOOT);
    CHECK_INT(p->machine_end(p->ctx, true, false), 0);
    CHECK_INT(m.howto, RB_HALT);
    CHECK_INT(p->machine_end(p->ctx, false, true), 0);
    CHECK_INT(m.howto, RB_QUICK | RB_NOSYNC);
    CHECK_INT(p->machine_end(p->ctx, true, true), 0);
    CHECK_INT(m.howto, RB_HALT | RB_QUICK | RB_NOSYNC);
    m.reboot_error = EBUSY;
    CHECK_INT(p->machine_end(p->ctx, true, false), EBUSY);
    forget_calls();
}

static void test_request_build(void)
{
    struct platform build;
    struct alloc mem = {NULL, wire_alloc, wire_realloc, wire_free};
    struct service svc;
    struct spawn_request req;

    memset(&build, 0, sizeof(build));
    build.alloc = wire_alloc;
    build.realloc = wire_realloc;
    build.free = wire_free;
    memset(&svc, 0, sizeof(svc));
    (void)strcpy(svc.def.label, "com.example.job");
    CHECK_INT(spawn_request_build(&build, &svc, &req), 0);
    CHECK(req.track_flags == 0 && req.coalition == 0);
    CHECK(!req.low_priority_io && !req.low_priority_background_io);
    spawn_request_free(&mem, &req);
    svc.coalition = 12;
    svc.def.transactions.enabled = true;
    svc.def.low_priority_io = true;
    CHECK_INT(spawn_request_build(&build, &svc, &req), 0);
    CHECK(req.track_flags == 1 && req.coalition == 12);
    CHECK(req.low_priority_io && !req.low_priority_background_io);
    spawn_request_free(&mem, &req);
    svc.def.low_priority_io = false;
    svc.def.low_priority_background_io = true;
    CHECK_INT(spawn_request_build(&build, &svc, &req), 0);
    CHECK(!req.low_priority_io && req.low_priority_background_io);
    spawn_request_free(&mem, &req);
}

/* What launchd finds out once stays so: a process of its own for each. */
static void in_child(void (*test)(void))
{
    int status = 0;
    pid_t pid;

    (void)fflush(stdout);
    pid = fork();
    if (pid == 0) {
        checks = 0;
        failures = 0;
        test();
        (void)fflush(stdout);
        _exit(failures == 0 && checks > 0 ? 0 : 1);
    }
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid);
    CHECK_INT(status, 0);
}

void run_posix_tests(void)
{
    memset(&m, 0, sizeof(m));
    m.next_pid = 500;
    m.proxy = -1;
    p = posix_platform();
    CHECK(p != NULL);
    if (p == NULL) {
        return;
    }
    log_platform.log_write = log_line;
    log_init(&job_log, &log_platform);
    p->bootstrap_set_log(p->ctx, &job_log);
    CHECK(others.mach_log == &job_log);

    in_child(test_no_coalitions);
    test_spawn();
    test_transactions();
    test_shared_coalition();
    test_reap();
    test_stopped_child();
    test_process_list();
    test_small_calls();
    test_request_build();
}
