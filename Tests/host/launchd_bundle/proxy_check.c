/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * src/xpcproxy.c as a process of root, with real users, groups and files. Only
 * what Linux does not have is a model: the client behind an audit token, audit
 * sessions, posix_spawn with POSIX_SPAWN_SETEXEC, the login name of a session, and
 * the limit of processes, which xnu cuts to another number for root than for a user.
 */

#include "bundle.h"
#include "jobwire.h"
#include "launchd.h"
#include "suite.h"

#include <bsm/audit.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libproc.h>
#include <pwd.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int xpcproxy_main(int argc, char **argv);

#define CLIENT_UID 43210
#define CLIENT_GID 43211
#define CLIENT_AUDIT_USER 43212
#define CLIENT_SESSION 100007
#define CLIENT_VERSION 77
#define OTHER_UID 43999
#define NAME "com.example.worker"
#define TREE_PATH_MAX 512
#define ROOT_PROCESSES 4000 /* kern.maxproc */
#define USER_PROCESSES 2666 /* kern.maxprocperuid */

static rlim_t start_hard = ROOT_PROCESSES; /* the hard limit of processes launchd has */

/* Shared with the process that runs xpcproxy. */
/* Moments at which another process can act. */
enum { AFTER_PROGRAM_PATH, AFTER_CHECKS, SWAPS };

/* `old` is kept as `kept`, and `new` takes its place. */
struct rename {
    char old[TREE_PATH_MAX * 2];
    char new[TREE_PATH_MAX * 2];
    char kept[TREE_PATH_MAX * 2];
};

struct model {
    char client_program[TREE_PATH_MAX + 64];
    int audit_error;
    au_asid_t session; /* of xpcproxy */

    unsigned sessions_made;
    unsigned sessions_joined;
    struct auditinfo_addr made;
    bool root_for_session;
    uid_t uids[3]; /* real, effective and saved, when the program starts */
    gid_t gids[3];
    short flags;
    unsigned policies; /* one bit for each scope whose disk policy is IOPOL_THROTTLE */
    int policy_error;
    uid_t policy_user;
    unsigned inherited;
    int leaked;                 /* a descriptor that is not closed on exec, or -1 */
    struct rename swaps[SWAPS]; /* by another process, at each of these moments */
    struct rlimit processes;
    int login_error;
    char login[64];
};

static struct model *model;

int setiopolicy_np(int type, int scope, int policy)
{
    if (model->policy_error != 0) {
        errno = model->policy_error;
        return -1;
    }
    if (type != IOPOL_TYPE_DISK || policy != IOPOL_THROTTLE) {
        errno = EINVAL;
        return -1;
    }
    model->policies |= 1u << scope;
    model->policy_user = geteuid();
    return 0;
}

static void swap_now(int moment)
{
    const struct rename *swap = &model->swaps[moment];
    uid_t euid = geteuid();

    if (swap->old[0] == '\0') {
        return;
    }
    if (seteuid(0) != 0 || rename(swap->old, swap->kept) != 0 ||
        rename(swap->new, swap->old) != 0 || seteuid(euid) != 0) {
        abort();
    }
}

/* ---- Darwin ---- */

int proc_pidpath_audittoken(audit_token_t *token, void *buffer, uint32_t size)
{
    int length;

    if (token->val[7] != CLIENT_VERSION) {
        errno = ESRCH;
        return 0;
    }
    length = snprintf(buffer, size, "%s", model->client_program);
    swap_now(AFTER_PROGRAM_PATH);
    return length;
}

static bool audit_refuses(void)
{
    model->root_for_session = geteuid() == 0;
    errno = geteuid() != 0 ? EPERM : model->audit_error;
    return errno != 0;
}

int getaudit_addr(struct auditinfo_addr *info, int length)
{
    if (audit_refuses()) {
        return -1;
    }
    memset(info, 0, (size_t)length);
    info->ai_asid = model->session;
    return 0;
}

int setaudit_addr(const struct auditinfo_addr *info, int length)
{
    if (audit_refuses()) {
        return -1;
    }
    if ((size_t)length != sizeof(*info) || info->ai_termid.at_type != AU_IPv4) {
        errno = EINVAL;
        return -1;
    }
    model->made = *info;
    model->sessions_made++;
    swap_now(AFTER_CHECKS);
    return 0;
}

int audit_session_port(au_asid_t session, mach_port_name_t *port)
{
    if (audit_refuses()) {
        return -1;
    }
    if (session != CLIENT_SESSION) {
        errno = EINVAL;
        return -1;
    }
    *port = 0x707;
    return 0;
}

au_asid_t audit_session_join(mach_port_name_t port)
{
    if (port != 0x707) {
        errno = EINVAL;
        return -1;
    }
    model->sessions_joined++;
    return CLIENT_SESSION;
}

int getrlimit(__rlimit_resource_t resource, struct rlimit *limit)
{
    if (resource == RLIMIT_NPROC && model != NULL) {
        *limit = model->processes;
        return 0;
    }
    return (int)syscall(SYS_prlimit64, 0, resource, NULL, limit);
}

/* As dosetrlimit of xnu. */
int setrlimit(__rlimit_resource_t resource, const struct rlimit *limit)
{
    rlim_t most = geteuid() == 0 ? ROOT_PROCESSES : USER_PROCESSES;

    if (resource != RLIMIT_NPROC || model == NULL) {
        return (int)syscall(SYS_prlimit64, 0, resource, limit, NULL);
    }
    if (limit->rlim_cur > limit->rlim_max) {
        errno = EINVAL;
        return -1;
    }
    if (limit->rlim_max > model->processes.rlim_max && geteuid() != 0) {
        errno = EPERM;
        return -1;
    }
    model->processes.rlim_cur = limit->rlim_cur < most ? limit->rlim_cur : most;
    model->processes.rlim_max = limit->rlim_max < most ? limit->rlim_max : most;
    return 0;
}

int setlogin(const char *name)
{
    if (geteuid() != 0 || model->login_error != 0) {
        errno = geteuid() != 0 ? EPERM : model->login_error;
        return -1;
    }
    snprintf(model->login, sizeof(model->login), "%s", name);
    return 0;
}

int posix_spawnattr_init(posix_spawnattr_t *attr)
{
    attr->flags = 0;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags)
{
    attr->flags = flags;
    return 0;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions)
{
    actions->inherited = 0;
    return 0;
}

int posix_spawn_file_actions_addinherit_np(posix_spawn_file_actions_t *actions, int fd)
{
    actions->inherited |= 1u << fd;
    return 0;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    int i;

    (void)pid;
    (void)getresuid(&model->uids[0], &model->uids[1], &model->uids[2]);
    (void)getresgid(&model->gids[0], &model->gids[1], &model->gids[2]);
    model->flags = attr->flags;
    model->inherited = actions != NULL ? actions->inherited : 0;
    for (i = STDERR_FILENO + 1; i < 256; i++) {
        int flags = fcntl(i, F_GETFD);

        if (flags >= 0 && (flags & FD_CLOEXEC) == 0) {
            model->leaked = i;
        }
    }
    (void)execve(path, argv, envp);
    return errno;
}

/* ---- one run of xpcproxy ---- */

struct result {
    bool failed; /* xpcproxy reported a failure */
    enum jobwire_step step;
    int error;
    char reason[JOBWIRE_REASON_MAX];
    int status;
    char report[16384]; /* what service.c wrote */
    pid_t pid;
};

static void *plain_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *plain_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void plain_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static const struct jobwire_alloc wire_mem = {NULL, plain_alloc, plain_realloc, plain_free};
static const char *directory;
static const char *service;

static void run(const struct jobwire_spec *request, struct result *result)
{
    static unsigned runs;
    char made[TREE_PATH_MAX];
    const char *output = made;
    struct jobwire_spec spec = *request;
    unsigned char *bytes = NULL;
    unsigned char record[JOBWIRE_FAILURE_MAX];
    size_t length = 0;
    size_t used = 0;
    ssize_t n;
    int sv[2];
    int fd;
    pid_t pid;

    memset(result, 0, sizeof(*result));
    snprintf(made, sizeof(made), "%s/report.%u", directory, runs++);
    if (spec.stdout_path != NULL) {
        /* The test's own: what the job reports is read from there. */
        output = spec.stdout_path;
    }
    else {
        spec.stdout_path = made;
        if (spec.user_set && spec.bundle_path == NULL) {
            /* xpcproxy opens it with the rights of the job's user. */
            fd = open(made, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            CHECK(fd >= 0 && fchown(fd, (uid_t)spec.uid, (gid_t)-1) == 0);
            (void)close(fd);
        }
    }
    model->leaked = -1;
    model->login[0] = '\0';
    /* What launchd starts with. */
    model->processes.rlim_cur = start_hard < USER_PROCESSES ? start_hard : USER_PROCESSES;
    model->processes.rlim_max = start_hard;
    CHECK_INT(jobwire_encode(&wire_mem, &spec, &bytes, &length), 0);
    CHECK_INT(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv), 0);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        /* Nothing may block: not a FIFO, and not a lost request. */
        alarm(20);
        if (dup2(sv[1], JOBWIRE_FD) != JOBWIRE_FD) {
            _exit(99);
        }
        for (fd = JOBWIRE_FD + 1; fd < 256; fd++) {
            (void)close(fd);
        }
        _exit(xpcproxy_main(1, NULL));
    }
    result->pid = pid;
    (void)close(sv[1]);
    CHECK_INT(jobwire_write_all(sv[0], bytes, length), 0);
    (void)shutdown(sv[0], SHUT_WR);
    free(bytes);
    while (used < sizeof(record) && (n = read(sv[0], record + used, sizeof(record) - used)) > 0) {
        used += (size_t)n;
    }
    (void)close(sv[0]);
    CHECK_INT(waitpid(pid, &result->status, 0), pid);
    if (used > 0) {
        result->failed = true;
        CHECK_INT(
            jobwire_parse_failure(record, used, &result->step, &result->error, result->reason), 0);
        CHECK(WIFEXITED(result->status) && WEXITSTATUS(result->status) == 127);
        return;
    }
    CHECK(WIFEXITED(result->status) && WEXITSTATUS(result->status) == 42);
    CHECK_INT(model->leaked, -1);
    fd = open(output, O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    n = read(fd, result->report, sizeof(result->report) - 1);
    CHECK(n > 0);
    (void)close(fd);
}

static bool reported(const struct result *result, const char *line)
{
    const char *at = result->report;
    size_t n = strlen(line);

    while ((at = strstr(at, line)) != NULL) {
        if ((at == result->report || at[-1] == '\n') && at[n] == '\n') {
            return true;
        }
        at += n;
    }
    return false;
}

static unsigned count_of(const struct result *result, const char *prefix)
{
    const char *at = result->report;
    unsigned count = 0;

    while ((at = strstr(at, prefix)) != NULL) {
        count += at == result->report || at[-1] == '\n';
        at++;
    }
    return count;
}

#define RUNS(result)                                                                               \
    do {                                                                                           \
        CHECK(!(result)->failed);                                                                  \
        if ((result)->failed) {                                                                    \
            printf("  failed at %s: %s\n", jobwire_step_name((result)->step),                      \
                   strerror((result)->error));                                                     \
        }                                                                                          \
    } while (0)
#define FAILS(result, at, with)                                                                    \
    do {                                                                                           \
        CHECK((result)->failed);                                                                   \
        CHECK_INT((result)->step, at);                                                             \
        CHECK_INT((result)->error, with);                                                          \
    } while (0)

/* ---- trees ---- */

struct app {
    char top[TREE_PATH_MAX - 128];
    char main_bundle[TREE_PATH_MAX];
    char bundle[TREE_PATH_MAX];
};

static const char plain_info[] = "<plist><dict>"
                                 "<key>CFBundleIdentifier</key><string>" NAME "</string>"
                                 "<key>CFBundlePackageType</key><string>XPC!</string>"
                                 "<key>CFBundleExecutable</key><string>worker</string>";
static const char plain_end[] = "</dict></plist>";

static void make_directory(const char *path, uid_t uid)
{
    CHECK_INT(mkdir(path, 0755), 0);
    CHECK_INT(chmod(path, 0755), 0);
    CHECK_INT(chown(path, uid, uid == 0 ? 0 : CLIENT_GID), 0);
}

static void make_file(const char *path, const void *bytes, size_t length, mode_t mode, uid_t uid)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

    CHECK(fd >= 0);
    CHECK_INT(jobwire_write_all(fd, bytes, length), 0);
    CHECK_INT(fchown(fd, uid, CLIENT_GID), 0);
    CHECK_INT(fchmod(fd, mode), 0);
    (void)close(fd);
}

static void copy_service(const char *path, uid_t uid)
{
    struct stat st;
    unsigned char *bytes;
    size_t used = 0;
    ssize_t n;
    int fd = open(service, O_RDONLY | O_CLOEXEC);

    CHECK(fd >= 0 && fstat(fd, &st) == 0);
    bytes = malloc((size_t)st.st_size);
    if (bytes == NULL) {
        abort();
    }
    while (used < (size_t)st.st_size &&
           (n = read(fd, bytes + used, (size_t)st.st_size - used)) > 0) {
        used += (size_t)n;
    }
    (void)close(fd);
    make_file(path, bytes, used, 0755, uid);
    free(bytes);
}

/* An application of the client's user with one service, in a directory of its own. */
static void make_app(struct app *app, const char *keys)
{
    static const char *const directories[] = {
        "",
        "/Contents",
        "/Contents/MacOS",
        "/Contents/XPCServices",
        "/Contents/XPCServices/worker.xpc",
        "/Contents/XPCServices/worker.xpc/Contents",
        "/Contents/XPCServices/worker.xpc/Contents/MacOS",
    };
    static unsigned apps;
    char path[TREE_PATH_MAX + 128];
    char info[4096];
    size_t i;

    snprintf(app->top, sizeof(app->top), "%s/tree.%u", directory, apps++);
    make_directory(app->top, 0);
    snprintf(app->main_bundle, sizeof(app->main_bundle), "%s/Foo.app", app->top);
    snprintf(app->bundle, sizeof(app->bundle), "%s/Foo.app/Contents/XPCServices/worker.xpc",
             app->top);
    for (i = 0; i < sizeof(directories) / sizeof(directories[0]); i++) {
        snprintf(path, sizeof(path), "%s%s", app->main_bundle, directories[i]);
        make_directory(path, CLIENT_UID);
    }
    snprintf(path, sizeof(path), "%s/Contents/MacOS/foo", app->main_bundle);
    /* The client may run its program without the right to read it. */
    make_file(path, "", 0, 0711, CLIENT_UID);
    snprintf(info, sizeof(info), "%s%s%s", plain_info, keys, plain_end);
    snprintf(path, sizeof(path), "%s/Contents/Info.plist", app->bundle);
    make_file(path, info, strlen(info), 0644, CLIENT_UID);
    snprintf(path, sizeof(path), "%s/Contents/MacOS/worker", app->bundle);
    copy_service(path, CLIENT_UID);

    memset(model, 0, sizeof(*model));
    snprintf(model->client_program, sizeof(model->client_program), "%s/Contents/MacOS/foo",
             app->main_bundle);
}

static const uint32_t client_groups[] = {CLIENT_GID, 43300, 43301};
static const char *const launchd_env[] = {"PATH=/usr/bin:/bin", "XPC_SERVICE_NAME=launchd.says",
                                          "HOME=/launchd", NULL};

static void make_request(struct jobwire_spec *spec, const struct app *app)
{
    memset(spec, 0, sizeof(*spec));
    spec->envp = launchd_env;
    spec->user_set = true;
    spec->uid = CLIENT_UID;
    spec->group_set = true;
    spec->gid = CLIENT_GID;
    spec->groups_set = true;
    spec->groups = client_groups;
    spec->ngroups = 3;
    spec->bundle_path = app->bundle;
    spec->service_name = NAME;
    spec->client_token[0] = CLIENT_AUDIT_USER;
    spec->client_token[1] = 1; /* the ids of the token are not used */
    spec->client_token[6] = CLIENT_SESSION;
    spec->client_token[7] = CLIENT_VERSION;
}

/* ---- tests ---- */

static void check_dropped(uid_t uid, gid_t gid)
{
    size_t i;

    for (i = 0; i < 3; i++) {
        CHECK_INT(model->uids[i], uid);
        CHECK_INT(model->gids[i], gid);
    }
}

static void test_service(void)
{
    struct app app;
    struct jobwire_spec spec;
    struct result result;
    char line[TREE_PATH_MAX + 64];

    make_app(&app, "<key>XPCService</key><dict><key>EnvironmentVariables</key><dict>"
                   "<key>PATH</key><string>/mine</string><key>B</key><string>b</string>"
                   "<key>XPC_SERVICE_NAME</key><string>com.example.other</string>"
                   "</dict></dict>");
    make_request(&spec, &app);
    CHECK_INT(chdir(app.top), 0);
    run(&spec, &result);
    CHECK_INT(chdir("/"), 0);
    RUNS(&result);
    check_dropped(CLIENT_UID, CLIENT_GID);
    CHECK(reported(&result, "uid 43210 43210"));
    CHECK(reported(&result, "gid 43211 43211"));
    CHECK(reported(&result, "groups 43211 43300 43301"));
    CHECK(reported(&result, "cwd /"));
    CHECK(reported(&result, "fds 0 1 2"));
    snprintf(line, sizeof(line), "arg %s/Contents/MacOS/worker", app.bundle);
    CHECK(reported(&result, line));
    CHECK_INT(count_of(&result, "arg "), 1);
    CHECK(reported(&result, "env PATH=/mine"));
    CHECK(reported(&result, "env B=b"));
    CHECK(reported(&result, "env XPC_SERVICE_NAME=" NAME));
    CHECK(reported(&result, "env HOME=/launchd")); /* the user has no account */
    CHECK_INT(count_of(&result, "env "), 4);
    CHECK_INT(model->flags, POSIX_SPAWN_SETEXEC | POSIX_SPAWN_CLOEXEC_DEFAULT);
    CHECK_INT(model->inherited, 7);

    /* A session of its own, for the user that audit knows the client by. */
    CHECK(model->root_for_session);
    CHECK_INT(model->sessions_made, 1);
    CHECK_INT(model->sessions_joined, 0);
    CHECK_INT(model->made.ai_asid, AU_ASSIGN_ASID);
    CHECK_INT(model->made.ai_auid, CLIENT_AUDIT_USER);
}

static void test_account(void)
{
    const struct passwd *account = getpwuid(1);
    struct app app;
    struct jobwire_spec spec;
    struct result result;
    char line[1024];

    if (account == NULL) {
        printf("launchd_bundle: PARTIAL SKIP: no account with uid 1\n");
        return;
    }
    make_app(&app, "<key>XPCService</key><dict><key>EnvironmentVariables</key><dict>"
                   "<key>LOGNAME</key><string>me</string></dict></dict>");
    make_request(&spec, &app);
    spec.uid = 1; /* another client than the owner of its program */
    run(&spec, &result);
    RUNS(&result);
    check_dropped(1, CLIENT_GID);
    snprintf(line, sizeof(line), "env HOME=%s", account->pw_dir);
    CHECK(reported(&result, line));
    snprintf(line, sizeof(line), "env USER=%s", account->pw_name);
    CHECK(reported(&result, line));
    snprintf(line, sizeof(line), "env SHELL=%s",
             account->pw_shell[0] != '\0' ? account->pw_shell : "/bin/sh");
    CHECK(reported(&result, line));
    CHECK(reported(&result, "env LOGNAME=me"));
    CHECK_INT(count_of(&result, "env HOME="), 1);
    CHECK_INT(count_of(&result, "env LOGNAME="), 1);
}

static void test_root_client(void)
{
    struct app app;
    struct jobwire_spec spec;
    struct result result;

    make_app(&app, "");
    make_request(&spec, &app);
    spec.uid = 0;
    spec.gid = 0;
    spec.ngroups = 0;
    spec.groups = NULL;
    run(&spec, &result);
    RUNS(&result);
    check_dropped(0, 0);
    CHECK(reported(&result, "groups 0"));
}

static void test_groups(void)
{
    static const uint32_t full[JOBWIRE_MAX_GROUPS] = {CLIENT_GID, 5,  6,  7,  8,  9,  10, 11,
                                                      12,         13, 14, 15, 16, 17, 18, 19};
    static const uint32_t later[] = {50, CLIENT_GID, 40};
    struct app app;
    struct jobwire_spec spec;
    struct result result;

    make_app(&app, "");
    make_request(&spec, &app);
    spec.groups = full;
    spec.ngroups = JOBWIRE_MAX_GROUPS;
    run(&spec, &result);
    RUNS(&result);
    CHECK(reported(&result, "groups 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 43211"));
    spec.groups = later;
    spec.ngroups = 3;
    run(&spec, &result);
    RUNS(&result);
    CHECK(reported(&result, "groups 40 50 43211"));
    spec.groups = NULL;
    spec.ngroups = 0;
    run(&spec, &result);
    RUNS(&result);
    CHECK(reported(&result, "groups 43211"));
}

static void test_sessions(void)
{
    static const char join[] =
        "<key>XPCService</key><dict><key>JoinExistingSession</key><true/></dict>";
    struct app app;
    struct jobwire_spec spec;
    struct result result;

    make_app(&app, join);
    make_request(&spec, &app);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->sessions_joined, 1);
    CHECK_INT(model->sessions_made, 0);
    CHECK(model->root_for_session);
    check_dropped(CLIENT_UID, CLIENT_GID);

    model->session = CLIENT_SESSION; /* xpcproxy is in it already */
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->sessions_joined, 1);

    spec.client_token[6] = CLIENT_SESSION + 1; /* a session that has ended */
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_SESSION, EINVAL);

    model->audit_error = ENOSYS;
    run(&spec, &result);
    RUNS(&result);
    make_app(&app, "");
    make_request(&spec, &app);
    model->audit_error = ENOSYS;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->sessions_made, 0);
    check_dropped(CLIENT_UID, CLIENT_GID);
    model->audit_error = EPERM;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_SESSION, EPERM);
}

static void test_refusals(void)
{
    enum { CASES = 14 };
    unsigned i;

    for (i = 0; i < CASES; i++) {
        struct app app;
        struct jobwire_spec spec;
        struct result result;
        char info[TREE_PATH_MAX + 128];
        char program[TREE_PATH_MAX + 128];
        char moved[TREE_PATH_MAX + 128];
        int error = 0;
        int before = failures;

        make_app(&app, "");
        make_request(&spec, &app);
        snprintf(info, sizeof(info), "%s/Contents/Info.plist", app.bundle);
        snprintf(program, sizeof(program), "%s/Contents/MacOS/worker", app.bundle);
        snprintf(moved, sizeof(moved), "%s/moved", app.top);
        switch (i) {
        case 0: /* the bundle is a link */
            CHECK_INT(rename(app.bundle, moved), 0);
            CHECK_INT(symlink(moved, app.bundle), 0);
            error = ELOOP;
            break;
        case 1:
            CHECK_INT(rename(info, moved), 0);
            CHECK_INT(symlink(moved, info), 0);
            error = ELOOP;
            break;
        case 2:
            CHECK_INT(rename(program, moved), 0);
            CHECK_INT(symlink(moved, program), 0);
            error = ELOOP;
            break;
        case 3: /* the main bundle is a link: the path is not canonical */
            CHECK_INT(rename(app.main_bundle, moved), 0);
            CHECK_INT(symlink(moved, app.main_bundle), 0);
            error = ELOOP;
            break;
        case 4: /* a FIFO nobody writes to */
            CHECK_INT(rename(info, moved), 0);
            CHECK_INT(mkfifo(info, 0644), 0);
            CHECK_INT(chown(info, CLIENT_UID, CLIENT_GID), 0);
            error = EINVAL;
            break;
        case 5:
            CHECK_INT(rename(program, moved), 0);
            CHECK_INT(mkfifo(program, 0755), 0);
            CHECK_INT(chown(program, CLIENT_UID, CLIENT_GID), 0);
            error = EINVAL;
            break;
        case 6:
            CHECK_INT(chown(program, OTHER_UID, CLIENT_GID), 0);
            error = EACCES;
            break;
        case 7:
            CHECK_INT(chown(info, OTHER_UID, CLIENT_GID), 0);
            error = EACCES;
            break;
        case 8:
            CHECK_INT(chmod(app.bundle, 0777), 0);
            error = EACCES;
            break;
        case 9:
            CHECK_INT(chmod(app.main_bundle, 0775), 0);
            error = EACCES;
            break;
        case 10: /* root could go there, the client cannot */
            CHECK_INT(chmod(app.top, 0700), 0);
            error = EACCES;
            break;
        case 11: /* the client's own group is no way in either */
            spec.gid = 43300;
            CHECK_INT(chown(app.top, 0, 43301), 0);
            CHECK_INT(chmod(app.top, 0705), 0);
            error = EACCES;
            break;
        case 12: /* the client is gone, or runs another program now */
            spec.client_token[7]++;
            error = ESRCH;
            break;
        case 13:
            spec.service_name = "com.example.other";
            error = EINVAL;
            break;
        default:
            break;
        }
        run(&spec, &result);
        FAILS(&result, JOBWIRE_STEP_BUNDLE, error);
        CHECK(result.reason[0] != '\0');
        CHECK_INT(model->sessions_made, 0);
        if (failures != before) {
            printf("  refusal %u\n", i);
        }
    }
}

/* Rights the client does have, and that are easily asked too much of. */
static void test_client_rights(void)
{
    struct app app;
    struct jobwire_spec spec;
    struct result result;

    /* It may go through a directory it cannot list. */
    make_app(&app, "");
    make_request(&spec, &app);
    CHECK_INT(chmod(app.top, 0711), 0);
    run(&spec, &result);
    RUNS(&result);
    /* It gets in through a supplementary group only. */
    CHECK_INT(chown(app.top, 0, 43301), 0);
    CHECK_INT(chmod(app.top, 0710), 0);
    run(&spec, &result);
    RUNS(&result);
    spec.ngroups = 2;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EACCES);
}

static void test_shortage_and_exec(void)
{
    struct app app;
    struct jobwire_spec spec;
    struct result result;
    char program[TREE_PATH_MAX + 128];
    int fd;

    make_app(&app, "");
    make_request(&spec, &app);
    spec.limits[JOBWIRE_LIMIT_NOFILE].have_soft = true;
    spec.limits[JOBWIRE_LIMIT_NOFILE].soft = 7;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EMFILE);

    make_app(&app, "");
    make_request(&spec, &app);
    snprintf(program, sizeof(program), "%s/Contents/MacOS/worker", app.bundle);
    fd = open(program, O_WRONLY | O_TRUNC | O_CLOEXEC);
    CHECK_INT(jobwire_write_all(fd, (const unsigned char *)"\177nothing", 8), 0);
    (void)close(fd);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_EXEC, ENOEXEC);
    check_dropped(CLIENT_UID, CLIENT_GID);
}

/* The jobs of property lists: no bundle, no session, nothing added. */
static void test_jobs(void)
{
    static const char *const envp[] = {"A=1", "XPC_SERVICE_NAME=com.example.job", NULL};
    static const uint32_t groups[] = {43300, 43301};
    const char *argv[] = {"worker", "-x", NULL};
    char program[TREE_PATH_MAX];
    char own_group[32];
    struct jobwire_spec spec;
    struct result result;

    memset(model, 0, sizeof(*model));
    snprintf(program, sizeof(program), "%s/job", directory);
    copy_service(program, 0);
    memset(&spec, 0, sizeof(spec));
    spec.program = program;
    spec.argv = argv;
    spec.envp = envp;
    spec.user_set = true;
    spec.uid = CLIENT_UID;
    spec.group_set = true;
    spec.gid = CLIENT_GID;
    spec.working_directory = "/usr";
    run(&spec, &result);
    RUNS(&result);
    check_dropped(CLIENT_UID, CLIENT_GID);
    /* Its own group and no other: xnu makes an empty list the group of root. */
    snprintf(own_group, sizeof(own_group), "groups %u", (unsigned int)CLIENT_GID);
    CHECK(reported(&result, own_group));
    CHECK(reported(&result, "cwd /usr"));
    CHECK(reported(&result, "arg worker") && reported(&result, "arg -x"));
    CHECK(reported(&result, "env A=1"));
    CHECK_INT(count_of(&result, "env "), 2);
    CHECK_INT(model->flags, POSIX_SPAWN_SETEXEC);
    CHECK_INT(model->policies, 0);
    CHECK_INT(model->inherited, 0);
    CHECK_INT(model->sessions_made, 0);
    CHECK_INT(model->login[0], '\0'); /* nobody logged in */

    /* groups_set comes before init_groups. */
    spec.groups_set = true;
    spec.groups = groups;
    spec.ngroups = 2;
    spec.init_groups = true;
    spec.user_name = "root";
    run(&spec, &result);
    RUNS(&result);
    check_dropped(CLIENT_UID, CLIENT_GID);
    CHECK(reported(&result, "groups 43211 43300 43301"));

    /* Without a user the job stays root and has these groups. */
    spec.user_set = false;
    spec.group_set = false;
    spec.init_groups = false;
    spec.user_name = NULL;
    run(&spec, &result);
    RUNS(&result);
    check_dropped(0, getgid());
    CHECK(reported(&result, "groups 0 43300 43301"));

    spec.groups_set = false;
    spec.groups = NULL;
    spec.ngroups = 0;
    spec.program = "/nonexistent/job";
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_EXEC, ENOENT);
}

/* What is asked for the program and not for xpcproxy: its reads and writes, and transactions. */
static void test_before_the_program(void)
{
    static const char *const envp[] = {"A=1", "XPC_TRANSACTIONS=1:2:3", NULL};
    const char *argv[] = {"worker", NULL};
    char program[TREE_PATH_MAX];
    char line[64];
    struct jobwire_spec spec;
    struct result result;

    memset(model, 0, sizeof(*model));
    snprintf(program, sizeof(program), "%s/job", directory);
    memset(&spec, 0, sizeof(spec));
    spec.program = program;
    spec.argv = argv;
    spec.envp = envp;
    spec.user_set = true;
    spec.uid = CLIENT_UID;
    spec.track_flags = 3;
    spec.idle_s = UINT32_MAX;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->flags, POSIX_SPAWN_SETEXEC);
    CHECK_INT(model->policies, 0);
    /* For its own pid, and over what the property list says. */
    snprintf(line, sizeof(line), "env XPC_TRANSACTIONS=%d:3:4294967295", (int)result.pid);
    CHECK(reported(&result, line));
    CHECK_INT(count_of(&result, "env XPC_TRANSACTIONS="), 1);
    CHECK(reported(&result, "env A=1"));
    spec.track_flags = 0;

    for (unsigned set = 1; set <= 3; set++) {
        model->policies = 0;
        spec.low_priority_io = (set & 1) != 0;
        spec.low_priority_background_io = (set & 2) != 0;
        run(&spec, &result);
        RUNS(&result);
        CHECK_INT(model->flags, POSIX_SPAWN_SETEXEC);
        CHECK_INT(model->policies, ((set & 1) != 0 ? 1u << IOPOL_SCOPE_PROCESS : 0) |
                                       ((set & 2) != 0 ? 1u << IOPOL_SCOPE_DARWIN_BG : 0));
        CHECK_INT(model->policy_user, CLIENT_UID);
        model->policy_error = ENOTSUP;
        model->flags = 0;
        run(&spec, &result);
        FAILS(&result, JOBWIRE_STEP_IO, ENOTSUP);
        CHECK_INT(model->flags, 0);
        model->policy_error = 0;
    }
}

/*
 * A job of the system with a user of its own. It is that user before its directory is entered
 * and before its streams are opened, so the kernel checks each of those paths for the user.
 */
static void test_job_paths(void)
{
    const char *argv[] = {"worker", NULL};
    char program[TREE_PATH_MAX];
    char closed[TREE_PATH_MAX];
    char secret[TREE_PATH_MAX + 16];
    char fresh[TREE_PATH_MAX + 16];
    char own[TREE_PATH_MAX];
    char log[TREE_PATH_MAX + 16];
    char link[TREE_PATH_MAX + 16];
    char pipe[TREE_PATH_MAX + 16];
    struct jobwire_spec spec;
    struct result result;
    struct stat st;

    memset(model, 0, sizeof(*model));
    snprintf(program, sizeof(program), "%s/pathjob", directory);
    copy_service(program, 0);
    memset(&spec, 0, sizeof(spec));
    spec.program = program;
    spec.argv = argv;
    spec.user_set = true;
    spec.uid = CLIENT_UID;
    spec.group_set = true;
    spec.gid = CLIENT_GID;
    spec.umask_set = true;
    spec.umask_value = 027;

    /* A directory and a file of root, and a directory of the job's user. */
    snprintf(closed, sizeof(closed), "%s/job-closed", directory);
    snprintf(secret, sizeof(secret), "%s/job-secret", directory);
    snprintf(fresh, sizeof(fresh), "%s/job-fresh", directory);
    snprintf(own, sizeof(own), "%s/job-own", directory);
    snprintf(log, sizeof(log), "%s/log", own);
    snprintf(link, sizeof(link), "%s/link", own);
    snprintf(pipe, sizeof(pipe), "%s/pipe", own);
    CHECK_INT(mkdir(closed, 0700), 0);
    CHECK_INT(mkdir(own, 0700), 0);
    CHECK_INT(chown(own, CLIENT_UID, CLIENT_GID), 0);
    make_file(secret, "root's\n", 7, 0644, 0);

    spec.working_directory = closed;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_WORKING, EACCES);
    spec.working_directory = NULL;
    spec.stdout_path = secret;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDOUT, EACCES);
    CHECK(stat(secret, &st) == 0 && st.st_size == 7);
    spec.stdout_path = NULL;
    spec.stderr_path = fresh;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDERR, EACCES);
    CHECK(stat(fresh, &st) != 0 && errno == ENOENT);
    /* A name in the user's directory for a file that is not there, in a directory of root. */
    CHECK_INT(symlink(fresh, link), 0);
    spec.stderr_path = link;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDERR, EACCES);
    CHECK(stat(fresh, &st) != 0 && errno == ENOENT);
    CHECK_INT(chmod(secret, 0600), 0);
    spec.stderr_path = NULL;
    spec.stdin_path = secret;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDIN, EACCES);
    spec.stdin_path = NULL;

    /* Its own file is made as the user, with the job's umask, and the directory is entered. */
    spec.working_directory = own;
    spec.stdout_path = log;
    run(&spec, &result);
    RUNS(&result);
    check_dropped(CLIENT_UID, CLIENT_GID);
    CHECK(stat(log, &st) == 0 && st.st_uid == CLIENT_UID && (st.st_mode & 0777) == 0640);

    /* A pipe that nobody reads is an error of the step. The proxy does not wait at it. */
    CHECK_INT(mkfifo(pipe, 0600), 0);
    CHECK_INT(chown(pipe, CLIENT_UID, CLIENT_GID), 0);
    spec.stdout_path = pipe;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDOUT, ENXIO);
}

/*
 * A job of a user's domain. The user wrote its property list, so every path in it
 * is opened with the user's rights, and nothing in it can use those of root.
 */
static void test_user_jobs(void)
{
    static const char *const envp[] = {"A=1", "HOME=/mine", NULL};
    const struct passwd *account = getpwuid(1);
    const char *argv[] = {"worker", NULL};
    char program[TREE_PATH_MAX];
    char closed[TREE_PATH_MAX];
    char secret[TREE_PATH_MAX + 16];
    char fresh[TREE_PATH_MAX + 16];
    char line[1024];
    struct jobwire_spec spec;
    struct result result;
    struct stat st;

    if (account == NULL) {
        printf("launchd_bundle: PARTIAL SKIP: no account with uid 1\n");
        return;
    }
    memset(model, 0, sizeof(*model));
    snprintf(program, sizeof(program), "%s/userjob", directory);
    copy_service(program, 0);
    memset(&spec, 0, sizeof(spec));
    spec.program = program;
    spec.argv = argv;
    spec.envp = envp;
    spec.for_user = true;
    spec.user_set = true;
    spec.uid = 1;
    spec.nice_set = true;
    spec.nice_value = 1;
    spec.working_directory = "/usr";
    run(&spec, &result);
    RUNS(&result);
    check_dropped(1, account->pw_gid);
    CHECK(reported(&result, "cwd /usr"));
    snprintf(line, sizeof(line), "env USER=%s", account->pw_name);
    CHECK(reported(&result, line));
    CHECK_INT(count_of(&result, "env LOGNAME="), 1);
    CHECK_INT(count_of(&result, "env SHELL="), 1);
    CHECK(reported(&result, "env HOME=/mine")); /* the job's own word comes first */
    CHECK_INT(count_of(&result, "env HOME="), 1);

    CHECK(strcmp(model->login, account->pw_name) == 0);
    model->login_error = EINVAL;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_USER, EINVAL);
    model->login_error = 0;

    /* A directory and a file of root. */
    snprintf(closed, sizeof(closed), "%s/closed", directory);
    snprintf(secret, sizeof(secret), "%s/secret", directory);
    snprintf(fresh, sizeof(fresh), "%s/fresh", directory);
    CHECK_INT(mkdir(closed, 0700), 0);
    make_file(secret, "root's\n", 7, 0644, 0);
    spec.working_directory = closed;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_WORKING, EACCES);
    spec.working_directory = NULL;
    spec.stderr_path = secret;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDERR, EACCES);
    CHECK(stat(secret, &st) == 0 && st.st_size == 7);
    spec.stderr_path = fresh;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDERR, EACCES);
    CHECK(stat(fresh, &st) != 0 && errno == ENOENT);
    CHECK_INT(chmod(secret, 0600), 0);
    spec.stderr_path = NULL;
    spec.stdin_path = secret;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_STDIN, EACCES);

    /* No account: there is nobody to run as. */
    spec.stdin_path = NULL;
    spec.uid = CLIENT_UID;
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_USER, ENOENT);
}

static void set_processes(struct jobwire_spec *spec, int64_t soft, int64_t hard)
{
    spec->limits[JOBWIRE_LIMIT_NPROC].hard_lowers = false;
    struct jobwire_limit *limit = &spec->limits[JOBWIRE_LIMIT_NPROC];

    limit->have_soft = soft != 0;
    limit->soft = soft;
    limit->have_hard = hard != 0;
    limit->hard = hard;
}

/*
 * The hard limit is what root says, and the user may have written the soft one. A hard limit
 * that the user wrote lowers what the job starts with and never raises it.
 */
static void test_limits(void)
{
    static const char *const envp[] = {NULL};
    const char *argv[] = {"worker", NULL};
    char program[TREE_PATH_MAX];
    struct jobwire_spec spec;
    struct result result;

    if (getpwuid(1) == NULL) {
        printf("launchd_bundle: PARTIAL SKIP: no account with uid 1\n");
        return;
    }
    memset(model, 0, sizeof(*model));
    snprintf(program, sizeof(program), "%s/limitjob", directory);
    copy_service(program, 0);
    memset(&spec, 0, sizeof(spec));
    spec.program = program;
    spec.argv = argv;
    spec.envp = envp;
    spec.for_user = true;
    spec.user_set = true;
    spec.uid = 1;
    /* More than a user may have is what a user may have, and the job runs. */
    set_processes(&spec, ROOT_PROCESSES - 100, 0);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_cur, USER_PROCESSES);
    set_processes(&spec, ROOT_PROCESSES - 100, ROOT_PROCESSES - 50);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_cur, USER_PROCESSES);
    set_processes(&spec, 50, 100);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_cur, 50);
    CHECK_INT(model->processes.rlim_max, 100);
    set_processes(&spec, 101, 100);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_LIMITS, EINVAL);
    /* Only root can raise a hard limit, and this one is root's. */
    set_processes(&spec, 0, ROOT_PROCESSES - 50);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, ROOT_PROCESSES - 50);
    start_hard = 1000;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, ROOT_PROCESSES - 50);
    /* The same number from the user's own property list: no process of theirs could set it. */
    spec.limits[JOBWIRE_LIMIT_NPROC].hard_lowers = true;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, 1000);
    CHECK_INT(model->processes.rlim_cur, 1000);
    set_processes(&spec, 0, 1000);
    spec.limits[JOBWIRE_LIMIT_NPROC].hard_lowers = true;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, 1000);
    set_processes(&spec, 0, 400);
    spec.limits[JOBWIRE_LIMIT_NPROC].hard_lowers = true;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, 400);
    CHECK_INT(model->processes.rlim_cur, 400);
    /* The soft limit comes down with a hard one that was held. */
    set_processes(&spec, 2000, 3000);
    spec.limits[JOBWIRE_LIMIT_NPROC].hard_lowers = true;
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_max, 1000);
    CHECK_INT(model->processes.rlim_cur, 1000);
    start_hard = ROOT_PROCESSES;

    /* Root wrote the property list of a job of the system, whatever its user. */
    spec.for_user = false;
    spec.group_set = true;
    spec.gid = CLIENT_GID;
    set_processes(&spec, ROOT_PROCESSES - 100, 0);
    run(&spec, &result);
    RUNS(&result);
    CHECK_INT(model->processes.rlim_cur, ROOT_PROCESSES - 100);
}

static void as_root_client(struct jobwire_spec *spec)
{
    spec->uid = 0;
    spec->gid = 0;
    spec->ngroups = 0;
    spec->groups = NULL;
}

/*
 * The client is a set-user-ID program of root that a user linked into a bundle
 * of their own. They put a file of theirs in its place once the kernel has
 * named the path, so that the bundle seems to have the client's owner.
 */
static void test_replaced_program(void)
{
    struct app app;
    struct jobwire_spec spec;
    struct result result;
    struct rename *swap = &model->swaps[AFTER_PROGRAM_PATH];
    char mine[TREE_PATH_MAX * 2];

    make_app(&app, "");
    make_request(&spec, &app);
    as_root_client(&spec);
    spec.client_changed_ids = true;
    CHECK_INT(chown(model->client_program, 0, 0), 0);
    CHECK_INT(chmod(model->client_program, 04755), 0);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EACCES);

    /* A set-group-ID program: the client is the user, with a group that is not theirs. */
    make_request(&spec, &app);
    spec.client_changed_ids = true;
    spec.gid = CLIENT_GID + 1;
    CHECK_INT(chown(model->client_program, 0, CLIENT_GID + 1), 0);
    CHECK_INT(chmod(model->client_program, 02755), 0);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EACCES);
    as_root_client(&spec);
    CHECK_INT(chown(model->client_program, 0, 0), 0);
    CHECK_INT(chmod(model->client_program, 04755), 0);

    snprintf(mine, sizeof(mine), "%s/mine", app.top);
    make_file(mine, "", 0, 0755, CLIENT_UID);
    strcpy(swap->old, model->client_program);
    strcpy(swap->new, mine);
    snprintf(swap->kept, sizeof(swap->kept), "%s/kept", app.top);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EACCES);
}

/* A user who can rename root's bundle could replace it after the checks. */
static void test_replaced_bundle(void)
{
    struct app app;
    struct app other;
    struct jobwire_spec spec;
    struct result result;
    struct rename *swap = &model->swaps[AFTER_CHECKS];
    char command[TREE_PATH_MAX * 2];

    make_app(&other, "");
    make_app(&app, "");
    make_request(&spec, &app);
    as_root_client(&spec);
    snprintf(command, sizeof(command), "chown -Rh 0 '%s'", app.main_bundle);
    CHECK_INT(system(command), 0);
    run(&spec, &result);
    RUNS(&result);

    CHECK_INT(chown(app.top, CLIENT_UID, CLIENT_GID), 0);
    strcpy(swap->old, app.main_bundle);
    strcpy(swap->new, other.main_bundle);
    snprintf(swap->kept, sizeof(swap->kept), "%s/kept", app.top);
    run(&spec, &result);
    FAILS(&result, JOBWIRE_STEP_BUNDLE, EACCES);
}

void run_proxy_tests(const char *top, const char *program)
{
    directory = top;
    service = program;
    model = mmap(NULL, sizeof(*model), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (model == MAP_FAILED) {
        CHECK(false);
        return;
    }
    (void)umask(022);
    test_service();
    test_account();
    test_root_client();
    test_groups();
    test_sessions();
    test_refusals();
    test_client_rights();
    test_replaced_program();
    test_replaced_bundle();
    test_shortage_and_exec();
    test_jobs();
    test_before_the_program();
    test_job_paths();
    test_user_jobs();
    test_limits();
}
