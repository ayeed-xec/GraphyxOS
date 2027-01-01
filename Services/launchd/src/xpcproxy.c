/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/xpcproxy: the child-side half of launchd's job setup.
 * launchd spawns xpcproxy as root with the job's descriptor inherited at
 * JOBWIRE_FD (close-on-exec) and with the coalition, ports, process type,
 * session and process group and signal attributes of the job already
 * applied. xpcproxy
 * reads the request, applies the attributes that xnu does not expose to
 * posix_spawn, and replaces itself with the job through
 * POSIX_SPAWN_SETEXEC so the process id never changes.
 *
 * Setup order (Docs/spec/launchd.md): things that need root first, the user
 * drop last:
 *   RootDirectory, WorkingDirectory, resource limits, Nice, Umask, standard
 *   streams, groups, user, the priority of reads and writes, then exec.
 * A job of a user's domain takes on its account at once, right after the hard limits.
 * A failed step writes "JOBFAIL <step> <errno>\n" to the descriptor and exits
 * without running the job. On a successful exec the descriptor is still
 * close-on-exec, so launchd sees EOF and no record: the exit status launchd
 * later reaps is the job's own.
 *
 * An XPC service comes as a bundle and the audit token of its client
 * ("Checks of xpcproxy"). After the standard streams xpcproxy takes on the
 * client's groups, gid and uid as effective ids, so that the kernel opens files
 * for it as for the client, reads the bundle, goes back to root for the audit
 * session, and then drops root for good.
 */

#include "bundle.h"
#include "jobwire.h"
#include "launchd.h"

#include <bsm/audit.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libproc.h>
#include <mach/message.h>
#include <pwd.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef POSIX_SPAWN_SETEXEC
#define POSIX_SPAWN_SETEXEC 0x0040
#endif

/* The words of an audit token, as set_security_token of xnu fills them. */
#define TOKEN_AUDIT_USER 0
#define TOKEN_AUDIT_SESSION 6

static void *proxy_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *proxy_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void proxy_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static const struct jobwire_alloc proxy_mem = {
    NULL,
    proxy_alloc,
    proxy_realloc,
    proxy_free,
};

static const struct alloc bundle_mem = {
    NULL,
    proxy_alloc,
    proxy_realloc,
    proxy_free,
};

static void __attribute__((noreturn)) report_refusal(int fd, enum jobwire_step step, int error,
                                                     const char *reason)
{
    char record[JOBWIRE_FAILURE_MAX];
    int n = jobwire_format_failure(step, error, reason, record, sizeof(record));

    if (n > 0) {
        (void)jobwire_write_all(fd, (const unsigned char *)record, (size_t)n);
    }
    _exit(127);
}

static void __attribute__((noreturn)) report_failure(int fd, enum jobwire_step step, int error)
{
    report_refusal(fd, step, error, NULL);
}

static int limit_resource(int key)
{
    switch (key) {
    case JOBWIRE_LIMIT_CORE:
        return RLIMIT_CORE;
    case JOBWIRE_LIMIT_CPU:
        return RLIMIT_CPU;
    case JOBWIRE_LIMIT_DATA:
        return RLIMIT_DATA;
    case JOBWIRE_LIMIT_FSIZE:
        return RLIMIT_FSIZE;
    case JOBWIRE_LIMIT_MEMLOCK:
        return RLIMIT_MEMLOCK;
    case JOBWIRE_LIMIT_NOFILE:
        return RLIMIT_NOFILE;
    case JOBWIRE_LIMIT_NPROC:
        return RLIMIT_NPROC;
    case JOBWIRE_LIMIT_RSS:
        return RLIMIT_RSS;
    case JOBWIRE_LIMIT_STACK:
        return RLIMIT_STACK;
    default:
        return -1;
    }
}

static rlim_t limit_value(int64_t value)
{
    return value < 0 ? RLIM_INFINITY : (rlim_t)value;
}

/* What is to be changed, with the values it has now. */
static int current_limit(int fd, int key, struct rlimit *limit)
{
    int resource = limit_resource(key);

    if (resource < 0) {
        report_failure(fd, JOBWIRE_STEP_LIMITS, EINVAL);
    }
    if (getrlimit(resource, limit) != 0) {
        report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
    }
    return resource;
}

static void apply_hard_limits(int fd, const struct jobwire_spec *spec)
{
    int i;

    for (i = 0; i < JOBWIRE_LIMIT_COUNT; i++) {
        struct rlimit limit;
        int resource;

        if (!spec->limits[i].have_hard) {
            continue;
        }
        resource = current_limit(fd, i, &limit);
        if (spec->limits[i].hard_lowers && limit_value(spec->limits[i].hard) >= limit.rlim_max) {
            continue;
        }
        limit.rlim_max = limit_value(spec->limits[i].hard);
        if (limit.rlim_cur > limit.rlim_max) {
            limit.rlim_cur = limit.rlim_max;
        }
        if (setrlimit(resource, &limit) != 0) {
            report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
        }
    }
}

static void apply_soft_limits(int fd, const struct jobwire_spec *spec)
{
    int i;

    for (i = 0; i < JOBWIRE_LIMIT_COUNT; i++) {
        struct rlimit limit;
        int resource;

        if (!spec->limits[i].have_soft) {
            continue;
        }
        resource = current_limit(fd, i, &limit);
        limit.rlim_cur = limit_value(spec->limits[i].soft);
        if (spec->limits[i].hard_lowers && limit.rlim_cur > limit.rlim_max) {
            /* launchd fitted the pair to the hard limit that was asked for, not to this one. */
            limit.rlim_cur = limit.rlim_max;
        }
        if (setrlimit(resource, &limit) != 0) {
            report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
        }
    }
}

/*
 * xnu keeps the effective gid in the first place of the list, so the list has
 * to start with it: setgid would write over another group there.
 */
static void set_exact_groups(int fd, const struct jobwire_spec *spec, gid_t gid)
{
    gid_t groups[JOBWIRE_MAX_GROUPS + 1];
    size_t count = 1;
    bool seen = false;
    size_t i;

    groups[0] = gid;
    for (i = 0; i < spec->ngroups; i++) {
        if (!seen && spec->groups[i] == gid) {
            seen = true;
            continue;
        }
        groups[count++] = spec->groups[i];
    }
    if (setgroups((int)count, groups) != 0) {
        report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
    }
}

/*
 * A job without InitGroups has its own group and no other. It is never given an
 * empty list: xnu keeps the effective gid in the first place of the list and
 * makes that place 0, the group of root, when the list is empty.
 */
static void apply_groups_and_user(int fd, const struct jobwire_spec *spec)
{
    if (spec->group_set) {
        if (setgid((gid_t)spec->gid) != 0) {
            report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
        }
    }
    if (spec->user_set && !spec->groups_set && spec->init_groups && spec->user_name != NULL) {
        if (initgroups(spec->user_name, (gid_t)spec->gid) != 0) {
            report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
        }
    }
    else if (spec->user_set || spec->groups_set) {
        set_exact_groups(fd, spec, spec->group_set ? (gid_t)spec->gid : getegid());
    }
    if (spec->user_set) {
        if (setuid((uid_t)spec->uid) != 0) {
            report_failure(fd, JOBWIRE_STEP_USER, errno);
        }
    }
}

static void lift_stdio(int fd, int *source, enum jobwire_step step)
{
    int moved;

    if (*source < 0 || *source > STDERR_FILENO) {
        return;
    }
    moved = fcntl(*source, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (moved < 0) {
        report_failure(fd, step, errno);
    }
    (void)close(*source);
    *source = moved;
}

/*
 * Opens a stream that the property list names. The open does not wait: a pipe with nobody at
 * its other end is an error of the step, not a proxy that stands still before launchd. The
 * job gets the descriptor as an ordinary one that waits.
 */
static int open_stream(const char *path, int flags)
{
    int stream = open(path, flags | O_NONBLOCK | O_NOCTTY | O_CLOEXEC, 0644);
    int status;
    int error;

    if (stream < 0) {
        return -1;
    }
    status = fcntl(stream, F_GETFL);
    if (status < 0 || fcntl(stream, F_SETFL, status & ~O_NONBLOCK) != 0) {
        error = errno;
        (void)close(stream);
        errno = error;
        return -1;
    }
    return stream;
}

static void apply_stdio(int fd, const struct jobwire_spec *spec, int default_stdin,
                        int default_stdout, int default_stderr)
{
    int in_fd = default_stdin;
    int out_fd = default_stdout;
    int err_fd = default_stderr;

    if (spec->stdin_path != NULL) {
        in_fd = open_stream(spec->stdin_path, O_RDONLY);
        if (in_fd < 0) {
            report_failure(fd, JOBWIRE_STEP_STDIN, errno);
        }
    }
    if (spec->stdout_path != NULL) {
        out_fd = open_stream(spec->stdout_path, O_WRONLY | O_CREAT | O_APPEND);
    }
    if (out_fd < 0) {
        report_failure(fd, JOBWIRE_STEP_STDOUT, errno);
    }
    if (spec->stderr_path != NULL) {
        err_fd = open_stream(spec->stderr_path, O_WRONLY | O_CREAT | O_APPEND);
    }
    if (err_fd < 0) {
        report_failure(fd, JOBWIRE_STEP_STDERR, errno);
    }
    /* dup2(fd, fd) succeeds without clearing FD_CLOEXEC, and two opens can
     * land on the same low number as a target; move every source above 2
     * first so each dup2 replaces a different descriptor. */
    lift_stdio(fd, &in_fd, JOBWIRE_STEP_STDIN);
    lift_stdio(fd, &out_fd, JOBWIRE_STEP_STDOUT);
    lift_stdio(fd, &err_fd, JOBWIRE_STEP_STDERR);
    if (dup2(in_fd, STDIN_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDIN, errno);
    }
    if (dup2(out_fd, STDOUT_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDOUT, errno);
    }
    if (dup2(err_fd, STDERR_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDERR, errno);
    }
    (void)close(in_fd);
    (void)close(out_fd);
    (void)close(err_fd);
}

/* ---- XPC services ---- */

static int node_open(void *ctx, int directory, const char *component, int *handle,
                     struct bundle_node *node)
{
    const int root = *(const int *)ctx;
    int flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;
    struct stat st;
    int fd;

    for (;;) {
        fd = openat(directory < 0 ? root : directory, component, flags);
        if (fd >= 0) {
            break;
        }
        if (errno == EACCES && (flags & O_EXEC) == 0) {
            /* The right to search a directory or run a program is enough. */
            flags |= O_EXEC;
        }
        else if (errno != EINTR) {
            return errno;
        }
    }
    if (fstat(fd, &st) != 0) {
        int error = errno;

        (void)close(fd);
        return error;
    }
    if (S_ISLNK(st.st_mode)) {
        (void)close(fd);
        return ELOOP;
    }
    node->type = S_ISREG(st.st_mode)   ? BUNDLE_NODE_FILE
                 : S_ISDIR(st.st_mode) ? BUNDLE_NODE_DIRECTORY
                                       : BUNDLE_NODE_OTHER;
    node->uid = st.st_uid;
    node->gid = st.st_gid;
    node->mode = st.st_mode & 07777;
    node->size = st.st_size > 0 ? (uint64_t)st.st_size : 0;
    *handle = fd;
    return 0;
}

static int node_read(void *ctx, int handle, size_t cap, unsigned char **bytes, size_t *length)
{
    unsigned char *buffer;
    struct stat st;
    size_t size;
    size_t used = 0;

    (void)ctx;
    if (fstat(handle, &st) != 0) {
        return errno;
    }
    if (!S_ISREG(st.st_mode)) {
        return EINVAL;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > cap) {
        return EFBIG;
    }
    size = (size_t)st.st_size + 1; /* one more shows that the file has grown */
    buffer = malloc(size);
    if (buffer == NULL) {
        return ENOMEM;
    }
    while (used < size) {
        ssize_t n = read(handle, buffer + used, size - used);

        if (n == 0) {
            break;
        }
        if (n < 0) {
            int error = errno;

            if (error == EINTR) {
                continue;
            }
            free(buffer);
            return error;
        }
        used += (size_t)n;
    }
    if (used == size) {
        free(buffer);
        return EBUSY;
    }
    *bytes = buffer;
    *length = used;
    return 0;
}

static void node_close(void *ctx, int handle)
{
    (void)ctx;
    (void)close(handle);
}

/* The real and saved ids stay root's, so that the way back is open. */
static void take_client_rights(int fd, const struct jobwire_spec *spec)
{
    set_exact_groups(fd, spec, (gid_t)spec->gid);
    if (setegid((gid_t)spec->gid) != 0) {
        report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
    }
    if (seteuid((uid_t)spec->uid) != 0) {
        report_failure(fd, JOBWIRE_STEP_USER, errno);
    }
}

/* Whether nothing of root is left, and no way back to it. */
static void check_dropped(int fd, uid_t uid, gid_t gid)
{
    if (getgid() != gid || getegid() != gid ||
        (uid != 0 && gid != 0 && (setgid(0) == 0 || setegid(0) == 0))) {
        report_failure(fd, JOBWIRE_STEP_GROUPS, EPERM);
    }
    if (getuid() != uid || geteuid() != uid || (uid != 0 && (setuid(0) == 0 || seteuid(0) == 0))) {
        report_failure(fd, JOBWIRE_STEP_USER, EPERM);
    }
}

static void drop_rights(int fd, const struct jobwire_spec *spec)
{
    apply_groups_and_user(fd, spec);
    check_dropped(fd, (uid_t)spec->uid, (gid_t)spec->gid);
}

static void read_bundle(int fd, const struct jobwire_spec *spec, struct bundle *bundle)
{
    char client_program[PROC_PIDPATHINFO_MAXSIZE];
    struct bundle_request request;
    struct bundle_files files;
    const char *why = NULL;
    audit_token_t token;
    int root;
    int error;

    memcpy(&token, spec->client_token, sizeof(token));
    errno = 0;
    if (proc_pidpath_audittoken(&token, client_program, sizeof(client_program)) <= 0) {
        report_refusal(fd, JOBWIRE_STEP_BUNDLE, errno != 0 ? errno : ESRCH,
                       "the client's program cannot be found");
    }
    root = open("/", O_EXEC | O_DIRECTORY | O_CLOEXEC);
    if (root < 0) {
        report_refusal(fd, JOBWIRE_STEP_BUNDLE, errno, "/ cannot be opened");
    }
    request.path = spec->bundle_path;
    request.name = spec->service_name;
    request.client_program = client_program;
    request.client_uid = (uid_t)spec->uid;
    request.client_changed_ids = spec->client_changed_ids;
    files.ctx = &root;
    files.open = node_open;
    files.read = node_read;
    files.close = node_close;

    take_client_rights(fd, spec);
    error = bundle_read(&bundle_mem, &files, &request, bundle, &why);
    if (error != 0) {
        report_refusal(fd, JOBWIRE_STEP_BUNDLE, error, why);
    }
    if (seteuid(0) != 0) {
        report_failure(fd, JOBWIRE_STEP_USER, errno);
    }
    (void)close(root);
}

static int new_session(const struct jobwire_spec *spec)
{
    struct auditinfo_addr info;

    memset(&info, 0, sizeof(info));
    info.ai_auid = spec->client_token[TOKEN_AUDIT_USER];
    info.ai_termid.at_type = AU_IPv4;
    info.ai_asid = AU_ASSIGN_ASID;
    return setaudit_addr(&info, sizeof(info)) != 0 ? errno : 0;
}

/*
 * Through the session's port: setaudit_addr with the id of a session wants its
 * user, terminal and flags repeated, and makes a new session under the old id
 * when the last process has just left it.
 */
static int join_client_session(const struct jobwire_spec *spec)
{
    au_asid_t session = (au_asid_t)spec->client_token[TOKEN_AUDIT_SESSION];
    struct auditinfo_addr own;
    mach_port_name_t port = MACH_PORT_NULL;

    if (getaudit_addr(&own, sizeof(own)) != 0) {
        return errno;
    }
    if (own.ai_asid == session) {
        return 0;
    }
    if (audit_session_port(session, &port) != 0) {
        return errno;
    }
    errno = 0;
    if (audit_session_join(port) != session) {
        return errno != 0 ? errno : EINVAL;
    }
    return 0;
}

#define ACCOUNT_VARIABLES 4

struct program_environment {
    const char **entries; /* then NULL */
    size_t count;
};

static void set_variable(struct program_environment *env, const char *entry)
{
    size_t n = strcspn(entry, "=") + 1;
    size_t i;

    for (i = 0; i < env->count; i++) {
        if (strncmp(env->entries[i], entry, n) == 0) {
            env->entries[i] = entry;
            return;
        }
    }
    env->entries[env->count++] = entry;
}

static void set_value(int fd, struct program_environment *env, const char *name, const char *value)
{
    char *entry;

    if (asprintf(&entry, "%s=%s", name, value) < 0) {
        report_failure(fd, JOBWIRE_STEP_EXEC, ENOMEM);
    }
    set_variable(env, entry);
}

static void set_account(int fd, struct program_environment *env, const struct passwd *account)
{
    set_value(fd, env, "HOME", account->pw_dir);
    set_value(fd, env, "USER", account->pw_name);
    set_value(fd, env, "LOGNAME", account->pw_name);
    /* passwd(5): an empty field is the Bourne shell. */
    set_value(fd, env, "SHELL", account->pw_shell[0] != '\0' ? account->pw_shell : "/bin/sh");
}

/*
 * Takes on the account of a job of a user's domain, for good, and returns the job's
 * environment: what launchd gave wins, as it has what the property list says.
 */
static const char *const *become_user(int fd, const struct jobwire_spec *spec)
{
    struct program_environment env = {NULL, 0};
    const struct passwd *account;
    char *name;
    gid_t gid;
    size_t nbase = 0;
    size_t i;

    errno = 0;
    account = getpwuid((uid_t)spec->uid);
    if (account == NULL) {
        report_refusal(fd, JOBWIRE_STEP_USER, errno != 0 ? errno : ENOENT,
                       "no account has the uid");
    }
    while (spec->envp[nbase] != NULL) {
        nbase++;
    }
    env.entries = calloc(nbase + ACCOUNT_VARIABLES + 1, sizeof(*env.entries));
    /* The library may use the storage of the account again. */
    name = strdup(account->pw_name);
    gid = account->pw_gid;
    if (env.entries == NULL || name == NULL) {
        report_failure(fd, JOBWIRE_STEP_USER, ENOMEM);
    }
    set_account(fd, &env, account);
    for (i = 0; i < nbase; i++) {
        set_variable(&env, spec->envp[i]);
    }
    if (setgid(gid) != 0 || initgroups(name, gid) != 0) {
        report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
    }
    /* The name is the whole session's, and only root sets it. launchd gave the job its own. */
    if (setlogin(name) != 0) {
        report_failure(fd, JOBWIRE_STEP_USER, errno);
    }
    if (setuid((uid_t)spec->uid) != 0) {
        report_failure(fd, JOBWIRE_STEP_USER, errno);
    }
    check_dropped(fd, (uid_t)spec->uid, gid);
    free(name);
    endpwent();
    return env.entries;
}

/* What launchd gave, then the account, then the bundle, then the service's name. */
static const char *const *build_environment(int fd, const struct jobwire_spec *spec,
                                            const struct bundle *bundle)
{
    struct program_environment env = {NULL, 0};
    const struct passwd *account;
    size_t nbase = 0;
    size_t i;

    while (spec->envp[nbase] != NULL) {
        nbase++;
    }
    env.entries = calloc(nbase + ACCOUNT_VARIABLES + 1 + bundle->nenvp + 1, sizeof(*env.entries));
    if (env.entries == NULL) {
        report_failure(fd, JOBWIRE_STEP_EXEC, ENOMEM);
    }
    for (i = 0; i < nbase; i++) {
        set_variable(&env, spec->envp[i]);
    }
    account = getpwuid((uid_t)spec->uid);
    if (account != NULL) {
        set_account(fd, &env, account);
    }
    endpwent();
    for (i = 0; i < bundle->nenvp; i++) {
        set_variable(&env, bundle->envp[i]);
    }
    set_value(fd, &env, "XPC_SERVICE_NAME", spec->service_name);
    return env.entries;
}

/*
 * Last, so that only the program is slow. A failure ends the job as one of Nice does: a kernel
 * for macOS refuses neither, and the job may not take the disk from others unseen.
 */
static void apply_io_policy(int fd, const struct jobwire_spec *spec)
{
    if ((spec->low_priority_io &&
         setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_PROCESS, IOPOL_THROTTLE) != 0) ||
        (spec->low_priority_background_io &&
         setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_DARWIN_BG, IOPOL_THROTTLE) != 0)) {
        report_failure(fd, JOBWIRE_STEP_IO, errno);
    }
}

/*
 * The kernel makes a new entry for the process at the exec and does not take over that it was
 * tracked (forkproc of xnu). So libxpc turns that on, before any code of the program runs, and
 * has to be told (Libraries/libxpc/src/transaction.h). Until then the process is as good as not
 * tracked, and SIGTERM ends it. This is set last: nothing in a property list gets around it.
 */
static const char *const *with_transactions(int fd, const struct jobwire_spec *spec,
                                            const char *const *envp)
{
    struct program_environment env = {NULL, 0};
    char value[64];
    size_t n = 0;

    while (envp[n] != NULL) {
        n++;
    }
    env.entries = calloc(n + 2, sizeof(*env.entries));
    if (env.entries == NULL) {
        report_failure(fd, JOBWIRE_STEP_EXEC, ENOMEM);
    }
    for (size_t i = 0; i < n; i++) {
        set_variable(&env, envp[i]);
    }
    (void)snprintf(value, sizeof(value), "%d:%u:%u", (int)getpid(), (unsigned)spec->track_flags,
                   (unsigned)spec->idle_s);
    set_value(fd, &env, "XPC_TRANSACTIONS", value);
    return env.entries;
}

static void __attribute__((noreturn)) run_program(int fd, const struct jobwire_spec *spec,
                                                  const char *program, const char *const *argv,
                                                  const char *const *envp, bool only_stdio)
{
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    short flags = POSIX_SPAWN_SETEXEC;
    pid_t pid = 0;
    int r;
    int i;

    apply_io_policy(fd, spec);
    if (spec->track_flags != 0) {
        envp = with_transactions(fd, spec, envp);
    }
    r = posix_spawnattr_init(&attr);
    if (r == 0 && only_stdio) {
        /* Whatever a library has left open does not reach the service. */
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
        r = posix_spawn_file_actions_init(&actions);
        for (i = STDIN_FILENO; r == 0 && i <= STDERR_FILENO; i++) {
            r = posix_spawn_file_actions_addinherit_np(&actions, i);
        }
    }
    if (r == 0) {
        r = posix_spawnattr_setflags(&attr, flags);
    }
    if (r == 0) {
        r = posix_spawn(&pid, program, only_stdio ? &actions : NULL, &attr, (char *const *)argv,
                        (char *const *)envp);
    }
    report_failure(fd, JOBWIRE_STEP_EXEC, r != 0 ? r : EIO);
}

static void __attribute__((noreturn)) run_service(int fd, const struct jobwire_spec *spec)
{
    struct bundle bundle;
    const char *argv[2];
    int error;

    read_bundle(fd, spec, &bundle);
    error = bundle.join_existing_session ? join_client_session(spec) : new_session(spec);
    /* A kernel without audit has one session for everybody. */
    if (error != 0 && error != ENOSYS) {
        report_failure(fd, JOBWIRE_STEP_SESSION, error);
    }
    drop_rights(fd, spec);
    argv[0] = bundle.program;
    argv[1] = NULL;
    run_program(fd, spec, bundle.program, argv, build_environment(fd, spec, &bundle), true);
}

int main(int argc, char **argv)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    struct jobwire_spec spec;
    int error;
    int default_stdin = -1;
    int default_stdout = -1;
    int default_stderr = -1;

    (void)argc;
    (void)argv;
    if (fcntl(JOBWIRE_FD, F_SETFD, FD_CLOEXEC) != 0) {
        _exit(127);
    }
    error = jobwire_read_fd(JOBWIRE_FD, &proxy_mem, &bytes, &length);
    if (error != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_REQUEST, error);
    }
    error = jobwire_decode(&proxy_mem, bytes, length, &spec);
    proxy_mem.free(proxy_mem.ctx, bytes);
    if (error != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_REQUEST, error);
    }

    if (spec.stdin_path == NULL) {
        default_stdin = open("/dev/null", O_RDONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stdin < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDIN, errno);
        }
    }
    if (spec.stdout_path == NULL) {
        default_stdout = open("/dev/null", O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stdout < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDOUT, errno);
        }
    }
    if (spec.stderr_path == NULL) {
        default_stderr = open("/dev/null", O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stderr < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDERR, errno);
        }
    }
    if (spec.for_user) {
        /*
         * Only root can raise a hard limit, so the hard limits are set here. One that the
         * user wrote is marked and only lowers: the job gets no hard limit that a process of
         * the user could not have set. The soft ones are the user's too: the kernel gives
         * them no more than it gives the user, which is less than root for NumberOfProcesses.
         * After this nothing that the user named is opened or entered with the rights of root.
         */
        apply_hard_limits(JOBWIRE_FD, &spec);
        spec.envp = become_user(JOBWIRE_FD, &spec);
        apply_soft_limits(JOBWIRE_FD, &spec);
    }
    if (spec.root_directory != NULL) {
        if (chroot(spec.root_directory) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_ROOT, errno);
        }
        if (chdir("/") != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_ROOT, errno);
        }
    }
    if (!spec.for_user) {
        apply_hard_limits(JOBWIRE_FD, &spec);
        apply_soft_limits(JOBWIRE_FD, &spec);
    }
    if (spec.nice_set) {
        errno = 0;
        if (setpriority(PRIO_PROCESS, 0, spec.nice_value) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_NICE, errno);
        }
    }
    if (spec.umask_set) {
        (void)umask((mode_t)spec.umask_value);
    }
    if (!spec.for_user && spec.bundle_path == NULL) {
        /*
         * What needs root is done: the root directory, the limits and the priority. The job
         * is its user from here on, so the kernel checks its directory and its streams for
         * that user, as it will check everything the job opens itself. A service of a bundle
         * takes on its client in run_service, and has no paths of its own here.
         */
        apply_groups_and_user(JOBWIRE_FD, &spec);
        if (spec.user_set) {
            check_dropped(JOBWIRE_FD, (uid_t)spec.uid, getegid());
        }
    }
    if (spec.working_directory != NULL) {
        if (chdir(spec.working_directory) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_WORKING, errno);
        }
    }
    else if (spec.bundle_path != NULL && chdir("/") != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_WORKING, errno);
    }
    apply_stdio(JOBWIRE_FD, &spec, default_stdin, default_stdout, default_stderr);
    if (spec.bundle_path != NULL) {
        run_service(JOBWIRE_FD, &spec);
    }
    run_program(JOBWIRE_FD, &spec, spec.program, spec.argv, spec.envp, false);
}
