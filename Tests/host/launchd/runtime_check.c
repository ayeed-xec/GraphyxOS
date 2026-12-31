/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <signal.h>
#include <string.h>

#define WSTATUS_EXIT(code) (((code) & 0xff) << 8)
#define WSTATUS_SIGNAL(sig) ((sig) & 0x7f)

static const char *const dir_system = "/System/Library/LaunchDaemons";
static const char *const dir_local = "/Library/LaunchDaemons";

static const char plist_a[] = "<plist><dict>"
                              "<key>Label</key><string>com.test.a</string>"
                              "<key>ProgramArguments</key><array><string>/bin/a</string>"
                              "<string>-x</string></array>"
                              "<key>RunAtLoad</key><true/>"
                              "<key>Umask</key><integer>18</integer>"
                              "<key>StandardOutPath</key><string>/var/log/a</string>"
                              "<key>EnvironmentVariables</key><dict><key>FOO</key>"
                              "<string>bar</string></dict>"
                              "</dict></plist>";

static const char plist_b[] = "<plist><dict>"
                              "<key>Label</key><string>com.test.b</string>"
                              "<key>Program</key><string>/bin/b</string>"
                              "<key>KeepAlive</key><true/>"
                              "<key>ThrottleInterval</key><integer>5</integer>"
                              "</dict></plist>";

static const char plist_c[] = "<plist><dict>"
                              "<key>Label</key><string>com.test.c</string>"
                              "<key>Program</key><string>/bin/c</string>"
                              "<key>RunAtLoad</key><true/>"
                              "<key>Disabled</key><true/>"
                              "</dict></plist>";

static const char plist_d[] = "<plist><dict>"
                              "<key>Label</key><string>com.test.d</string>"
                              "<key>ProgramArguments</key><array><string>/bin/d</string></array>"
                              "<key>RunAtLoad</key><true/>"
                              "</dict></plist>";

static const char plist_e[] = "<plist><dict>"
                              "<key>Label</key><string>com.test.e</string>"
                              "<key>Program</key><string>/bin/e</string>"
                              "<key>RunAtLoad</key><true/>"
                              "<key>ExitTimeOut</key><integer>1</integer>"
                              "</dict></plist>";

static void add_job(struct fake_platform *f, const char *dir, const char *file, const char *text)
{
    char path[512];

    fake_add_root_entry(f, dir, file, ENTRY_FILE, 0644, strlen(text));
    if (strcmp(dir, dir_system) == 0) {
        snprintf(path, sizeof(path), "%s/%s", dir, file);
    }
    else {
        snprintf(path, sizeof(path), "%s/%s", dir, file);
    }
    fake_add_file(f, path, text);
}

static void populate_dirs(struct fake_platform *f)
{
    add_job(f, dir_system, "a.plist", plist_a);
    add_job(f, dir_system, "b.plist", plist_b);
    add_job(f, dir_system, "c.plist", plist_c);
    fake_add_root_entry(f, dir_system, "bad.plist", ENTRY_FILE, 0644, 7);
    fake_add_file(f, "/System/Library/LaunchDaemons/bad.plist", "<plist>");
    fake_add_root_entry(f, dir_system, "dup.plist", ENTRY_FILE, 0644, strlen(plist_a));
    fake_add_file(f, "/System/Library/LaunchDaemons/dup.plist", plist_a);
    fake_add_root_entry(f, dir_system, "notes.txt", ENTRY_FILE, 0644, 3);
    fake_add_root_entry(f, dir_system, "link.plist", ENTRY_LINK, 0644, 10);
    fake_add_entry(f, dir_system, "owner.plist", ENTRY_FILE, 1000, 0, 0644, 10);
    fake_add_root_entry(f, dir_system, "writable.plist", ENTRY_FILE, 0664, 10);
    fake_add_root_entry(f, dir_system, "empty.plist", ENTRY_FILE, 0644, 0);
    fake_add_root_entry(f, dir_system, "big.plist", ENTRY_FILE, 0644,
                        (uint64_t)MAX_PLIST_BYTES + 1);
    add_job(f, dir_local, "late.plist", plist_d);
}

static void test_log(void)
{
    struct fake_platform f;
    struct log log;
    int i, last;
    size_t len;
    char longfmt[1200];

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (i = 0; i < 105; i++) {
        log_message(&log, LOG_NOTE, "line %d", i);
    }
    CHECK_INT(f.nlogs, LOG_BURST);
    f.now_ms = 1000;
    log_message(&log, LOG_NOTE, "after");
    CHECK_INT(fake_log_count_with(&f, "log lines suppressed"), 1);
    last = (int)f.nlogs - 1;
    CHECK(last >= 0 && strcmp(f.logs[last].line, "launchd: after") == 0);

    fake_platform_init(&f);
    log_init(&log, &f.p);
    memset(longfmt, 'b', sizeof(longfmt) - 1);
    longfmt[0] = 'X';
    longfmt[sizeof(longfmt) - 1] = '\0';
    log_message(&log, LOG_ERROR, "%s", longfmt);
    CHECK_INT(f.nlogs, 1);
    len = strlen(f.logs[0].line);
    CHECK(len <= LOG_LINE_MAX);
    CHECK(len >= 10);
    CHECK(f.logs[0].line[len - 1] == 'b');
    fake_platform_free(&f);

    /* Level windows are independent. */
    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (i = 0; i < (int)LOG_BURST; i++) {
        log_message(&log, LOG_NOTE, "n");
    }
    for (i = 0; i < 5; i++) {
        log_message(&log, LOG_ERROR, "e");
    }
    CHECK_INT(f.nlogs, LOG_BURST + 5);
    fake_platform_free(&f);
}

static void test_spawn_request(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct spawn_request req;
    struct plist *plist;
    struct alloc mem;
    const char *text = "<plist><dict>"
                       "<key>Label</key><string>com.test.req</string>"
                       "<key>ProgramArguments</key><array><string>/bin/req</string>"
                       "<string>one</string></array>"
                       "<key>WorkingDirectory</key><string>/work</string>"
                       "<key>Umask</key><integer>18</integer>"
                       "<key>Nice</key><integer>3</integer>"
                       "<key>ProcessType</key><string>Background</string>"
                       "<key>StandardOutPath</key><string>/out</string>"
                       "<key>UserName</key><string>daemon</string>"
                       "<key>GroupName</key><string>wheel</string>"
                       "<key>SoftResourceLimits</key><dict><key>NumberOfFiles</key>"
                       "<integer>64</integer></dict>"
                       "<key>EnvironmentVariables</key><dict>"
                       "<key>FOO</key><string>bar</string>"
                       "<key>XPC_SERVICE_NAME</key><string>other</string>"
                       "<key>PATH</key><string>/custom</string></dict>"
                       "</dict></plist>";
    static const char *base_env[] = {"HOME=/root", "PATH=/old", "X=1", "XPC_SERVICE_NAME=base",
                                     NULL};
    static const char *base_nopath[] = {"HOME=/root", NULL};
    size_t i;
    bool saw_home = false, saw_x = false, saw_foo = false;
    bool saw_custom = false, saw_old = false;
    int path_count = 0;
    int name_count = 0;

    fake_platform_init(&f);
    fake_add_user(&f, "daemon", 1, 1);
    fake_add_group(&f, "wheel", 0);
    log_init(&log, &f.p);
    mem = platform_alloc(&f.p);
    plist = plist_parse(&mem, (const unsigned char *)text, strlen(text), NULL);
    CHECK(plist != NULL);
    memset(&def, 0, sizeof(def));
    if (plist != NULL) {
        CHECK_INT(definition_from_plist(&f.p, &log, plist, &def), 0);
    }
    for (i = 0; i < sizeof(base_env) / sizeof(base_env[0]) - 1; i++) {
        f.env_base[i] = base_env[i];
    }
    f.env_base[i] = NULL;
    CHECK_INT(spawn_request_build(&f.p, &def, &req), 0);
    CHECK(strcmp(req.program, "/bin/req") == 0);
    CHECK(req.argv[0] != NULL && strcmp(req.argv[0], "/bin/req") == 0);
    CHECK(req.argv[1] != NULL && strcmp(req.argv[1], "one") == 0);
    CHECK_INT(req.umask_set, 1);
    CHECK_INT(req.umask_value, 18);
    CHECK_INT(req.nice_set, 1);
    CHECK_INT(req.nice_value, 3);
    CHECK(req.process_type == PROC_BACKGROUND);
    CHECK(req.new_session);
    CHECK(!req.new_pgroup);
    CHECK(strcmp(req.working_directory, "/work") == 0);
    CHECK(strcmp(req.stdout_path, "/out") == 0);
    CHECK(req.user_set && req.uid == 1);
    CHECK(req.group_set && req.gid == 0);
    CHECK(req.init_groups);
    CHECK(req.limits[LIMIT_NOFILE].have_soft && req.limits[LIMIT_NOFILE].soft == 64);
    for (i = 0; req.envp[i] != NULL; i++) {
        if (strcmp(req.envp[i], "HOME=/root") == 0)
            saw_home = true;
        if (strcmp(req.envp[i], "X=1") == 0)
            saw_x = true;
        if (strcmp(req.envp[i], "FOO=bar") == 0)
            saw_foo = true;
        if (strcmp(req.envp[i], "PATH=/custom") == 0)
            saw_custom = true;
        if (strcmp(req.envp[i], "PATH=/old") == 0)
            saw_old = true;
        if (strncmp(req.envp[i], "PATH=", 5) == 0)
            path_count++;
        if (strncmp(req.envp[i], "XPC_SERVICE_NAME=", 17) == 0) {
            CHECK_INT(strcmp(req.envp[i] + 17, "com.test.req"), 0);
            name_count++;
        }
    }
    CHECK_INT(name_count, 1);
    CHECK(!req.groups_set && req.bundle_path == NULL && req.client_token == NULL);
    CHECK(saw_home && saw_x && saw_foo && saw_custom);
    CHECK(!saw_old);
    CHECK_INT(path_count, 1);
    spawn_request_free(&mem, &req);

    /* PATH defaults when neither source sets it. */
    for (i = 0; i < def.nenvp; i++) {
        mem.free(mem.ctx, def.envp[i]);
    }
    mem.free(mem.ctx, def.envp);
    memset(&def.envp, 0, sizeof(def.envp));
    def.nenvp = 0;
    f.env_base[0] = base_nopath[0];
    f.env_base[1] = NULL;
    CHECK_INT(spawn_request_build(&f.p, &def, &req), 0);
    CHECK(req.envp != NULL);
    {
        bool has_default = false;

        for (i = 0; req.envp[i] != NULL; i++) {
            if (strcmp(req.envp[i], "PATH=" DEFAULT_PATH) == 0) {
                has_default = true;
            }
        }
        CHECK(has_default);
    }
    spawn_request_free(&mem, &req);
    definition_free(&mem, &def);
    if (plist != NULL)
        plist_free(&mem, plist);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_domain_load(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons", "/Library/LaunchDaemons"};
    struct service *a, *b, *c, *d;
    int loaded;

    fake_platform_init(&f);
    populate_dirs(&f);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 2), 0);
    loaded = runtime_load(&rt);
    CHECK_INT(loaded, 4);
    CHECK_INT(rt.system.count, 4);
    a = domain_find(&rt.system, "com.test.a");
    b = domain_find(&rt.system, "com.test.b");
    c = domain_find(&rt.system, "com.test.c");
    d = domain_find(&rt.system, "com.test.d");
    CHECK(a != NULL && b != NULL && c != NULL && d != NULL);
    if (a == NULL || b == NULL || c == NULL || d == NULL) {
        runtime_free(&rt);
        fake_platform_free(&f);
        return;
    }
    /* Load order follows sorted file names: a, b, c, then /Library's late. */
    CHECK(rt.system.services == a);
    CHECK(a->next == b);
    CHECK(b->next == c);
    CHECK(c->next == d);
    CHECK(d->next == NULL);
    CHECK(a->state == STATE_RUNNING);
    CHECK(b->state == STATE_LOADED);
    CHECK(c->state == STATE_DISABLED);
    CHECK(d->state == STATE_RUNNING);
    CHECK_INT(f.spawn_calls, 2);
    CHECK_INT(a->pid, 100);
    CHECK_INT(d->pid, 101);
    CHECK_INT(c->runs, 0);

    CHECK(fake_log_count_with(&f, "bad.plist: bad plist") == 1);
    CHECK(fake_log_count_with(&f, "com.test.a: label already loaded") == 1);
    CHECK(fake_log_count_with(&f, "link.plist: not a regular file") == 1);
    CHECK(fake_log_count_with(&f, "owner.plist: not owned by root") == 1);
    CHECK(fake_log_count_with(&f, "writable.plist: group or other writable") == 1);
    CHECK(fake_log_count_with(&f, "empty.plist: file size 0") == 1);
    CHECK(fake_log_count_with(&f, "big.plist: file size") == 1);
    CHECK(fake_log_count_with(&f, "notes.txt") == 0);

    /* KeepAlive job starts on its first demand. */
    {
        struct event_arg arg;

        memset(&arg, 0, sizeof(arg));
        arg.now_ms = f.now_ms;
        arg.retry = true;
        (void)runtime_event(&rt, b, EV_KEEPALIVE, &arg);
        CHECK(b->state == STATE_RUNNING);
        CHECK_INT(f.spawn_calls, 3);
        CHECK_INT(b->runs, 1);
        CHECK(strcmp(f.last_program, "/bin/b") == 0);
    }

    /* Its crash is throttled for 5 s, then restarted by the timer. */
    {
        pid_t bpid = b->pid;
        uint64_t deadline;

        fake_exit_child(&f, bpid, WSTATUS_EXIT(3));
        runtime_turn(&rt, 0);
        CHECK(b->state == STATE_THROTTLED);
        CHECK_INT(b->crashes, 1);
        deadline = b->throttle_deadline_ms;
        CHECK_INT(deadline, b->last_start_ms + 5000);
        CHECK(rt.timers.first != NULL);
        f.now_ms = deadline;
        runtime_turn(&rt, 0);
        CHECK(b->state == STATE_RUNNING);
        CHECK_INT(f.spawn_calls, 4);
        CHECK_INT(b->runs, 2);
    }

    /* Stop a: SIGTERM to the job, then its exit ends the stop cleanly. */
    {
        pid_t apid = a->pid;
        struct event_arg arg;

        memset(&arg, 0, sizeof(arg));
        arg.now_ms = f.now_ms;
        (void)runtime_event(&rt, a, EV_STOP, &arg);
        CHECK(a->state == STATE_EXITING);
        CHECK(fake_kill_count(&f, SIGTERM, false) >= 1);
        CHECK(fake_kill_count(&f, SIGTERM, true) >= 1);
        fake_exit_child(&f, apid, WSTATUS_EXIT(0));
        runtime_turn(&rt, 0);
        CHECK(a->state == STATE_LOADED);
        CHECK_INT(a->crashes, 0);
        CHECK_INT(a->pid, 0);
        CHECK(fake_kill_count(&f, SIGKILL, true) >= 1);
    }

    /* Remove a loaded job: d exits cleanly first, then is removed. */
    {
        fake_exit_child(&f, d->pid, WSTATUS_EXIT(0));
        runtime_turn(&rt, 0);
        CHECK(d->state == STATE_LOADED);
        (void)runtime_event(&rt, d, EV_REMOVE, NULL);
        CHECK(domain_find(&rt.system, "com.test.d") == NULL);
        CHECK_INT(rt.system.count, 3);
    }

    /* An unknown child is reaped and logged. */
    {
        struct spawn_request req;
        pid_t pid = 0;
        char *argv[] = {(char *)"/bin/orphan", NULL};
        char *envp[] = {NULL};

        memset(&req, 0, sizeof(req));
        req.argv = argv;
        req.envp = envp;
        req.program = "/bin/orphan";
        CHECK_INT(f.p.spawn_job(&f.p, &req, &pid), 0);
        fake_exit_child(&f, pid, WSTATUS_EXIT(0));
        runtime_turn(&rt, 0);
        CHECK(fake_log_count_with(&f, "reaped pid") == 1);
    }

    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_exit_timeout_and_signals(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    struct service *e;
    struct event_arg arg;
    pid_t pid;

    fake_platform_init(&f);
    add_job(&f, dir_system, "e.plist", plist_e);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    e = domain_find(&rt.system, "com.test.e");
    CHECK(e != NULL && e->state == STATE_RUNNING);
    if (e == NULL) {
        runtime_free(&rt);
        fake_platform_free(&f);
        return;
    }
    pid = e->pid;
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = f.now_ms;
    (void)runtime_event(&rt, e, EV_STOP, &arg);
    CHECK(e->state == STATE_EXITING);
    CHECK_INT(e->exit_deadline_ms, f.now_ms + 1000);
    f.now_ms = e->exit_deadline_ms;
    runtime_turn(&rt, 0);
    CHECK(fake_kill_count(&f, SIGKILL, false) >= 1);
    CHECK(fake_kill_count(&f, SIGKILL, true) >= 1);
    CHECK(fake_log_count_with(&f, "did not exit on SIGTERM; sending SIGKILL") == 1);
    /* A process that is slow to die costs no turns: one kill, then wait. */
    f.nkills = 0;
    runtime_turn(&rt, -1);
    CHECK_INT(f.nkills, 0);
    CHECK_INT(f.last_wait_ms, -1);
    fake_exit_child(&f, pid, WSTATUS_SIGNAL(SIGKILL));
    runtime_turn(&rt, 0);
    CHECK(e->state == STATE_LOADED);
    CHECK_INT(e->crashes, 0);

    /* SIGHUP is ignored; SIGTERM stops the jobs and runs to exit. */
    fake_add_signal(&f, SIGHUP);
    runtime_turn(&rt, 0);
    CHECK(fake_log_count_with(&f, "SIGHUP ignored") == 1);
    fake_add_signal(&f, SIGTERM);
    runtime_turn(&rt, 0);
    CHECK(rt.shutting_down);
    runtime_run(&rt, 10);
    CHECK_INT(rt.loop_turns < 10, 1);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_runtime_oom(void)
{
    struct fake_platform f;
    long fail;
    bool finished = false;

    for (fail = 1; fail < 6000 && !finished; fail++) {
        struct runtime rt;
        static const char *const paths[] = {"/System/Library/LaunchDaemons",
                                            "/Library/LaunchDaemons"};
        struct service *a;
        struct event_arg arg;
        pid_t pid1;

        fake_platform_init(&f);
        populate_dirs(&f);
        f.fail_at = fail;
        {
            int init_result = runtime_init(&rt, &f.p, paths, 2);

            if (init_result != 0) {
                CHECK_INT(init_result, ENOMEM);
                runtime_free(&rt);
                CHECK_INT(f.live, 0);
                fake_platform_free(&f);
                continue;
            }
        }
        (void)runtime_load(&rt);
        a = domain_find(&rt.system, "com.test.a");
        if (a != NULL) {
            pid1 = a->pid;
            if (pid1 > 0) {
                fake_exit_child(&f, pid1, WSTATUS_EXIT(0));
            }
            runtime_turn(&rt, 0);
            memset(&arg, 0, sizeof(arg));
            arg.now_ms = f.now_ms;
            (void)runtime_event(&rt, a, EV_START, &arg);
            (void)runtime_event(&rt, a, EV_STOP, &arg);
            if (a->pid > 0) {
                fake_exit_child(&f, a->pid, WSTATUS_EXIT(0));
            }
            runtime_turn(&rt, 0);
        }
        runtime_free(&rt);
        CHECK_INT(f.live, 0);
        if (f.failed_allocs == 0) {
            finished = true;
            CHECK(a != NULL);
        }
        fake_platform_free(&f);
    }
    CHECK(finished);
}

static void test_setup_failure(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    struct service *d;

    fake_platform_init(&f);
    add_job(&f, dir_system, "d.plist", plist_d);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    d = domain_find(&rt.system, "com.test.d");
    CHECK(d != NULL && d->state == STATE_RUNNING);
    if (d != NULL) {
        f.setup_fail_pending = true;
        f.setup_error = 2;
        f.setup_step = "working";
        fake_exit_child(&f, d->pid, WSTATUS_EXIT(127));
        runtime_turn(&rt, 0);
        CHECK(d->state == STATE_LOADED);
        CHECK_INT(d->pid, 0);
        CHECK_INT(d->runs, 0);
        CHECK_INT(fake_log_count_with(&f, "setup failed at working: 2"), 1);
    }
    runtime_free(&rt);
    fake_platform_free(&f);
}

static void test_signal_disposition(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    struct service *e;

    fake_platform_init(&f);
    add_job(&f, dir_system, "e.plist", plist_e);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(f.nignored_signals, 3);
    CHECK_INT(f.ignored_signals[0], SIGHUP);
    CHECK_INT(f.ignored_signals[1], SIGINT);
    CHECK_INT(f.ignored_signals[2], SIGTERM);
    CHECK(!f.sigchld_ignored);
    CHECK_INT(runtime_load(&rt), 1);
    e = domain_find(&rt.system, "com.test.e");
    CHECK(e != NULL && e->state == STATE_RUNNING);
    if (e != NULL) {
        pid_t pid = e->pid;

        fake_exit_child(&f, pid, WSTATUS_EXIT(0));
        runtime_turn(&rt, 0);
        CHECK(e->state == STATE_LOADED);
    }
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);

    /* A failed sigaction is reported and fails the init. */
    fake_platform_init(&f);
    f.ignore_error_sig = SIGHUP;
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), EPERM);
    fake_platform_free(&f);
}

static void test_runtime_run_blocks(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};

    fake_platform_init(&f);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    runtime_run(&rt, 1);
    CHECK_INT(f.last_wait_ms, -1);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_spawn_session_only(void)
{
    struct fake_platform f;
    struct spawn_request req;
    pid_t pid = 0;

    fake_platform_init(&f);
    memset(&req, 0, sizeof(req));
    req.program = "/bin/req";
    req.new_session = true;
    CHECK_INT(f.p.spawn_job(f.p.ctx, &req, &pid), 0);
    CHECK(f.last_new_session);
    CHECK(!f.last_new_pgroup);
    req.new_pgroup = true;
    CHECK_INT(f.p.spawn_job(f.p.ctx, &req, &pid), EPERM);
    fake_platform_free(&f);
}

static void test_many_jobs(void)
{
    static struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    char text[256];
    char file[64];
    char label[64];
    int i;
    int running = 0;

    fake_platform_init(&f);
    for (i = 0; i < 500; i++) {
        snprintf(text, sizeof(text),
                 "<plist><dict><key>Label</key><string>com.test.many.%d</string>"
                 "<key>Program</key><string>/bin/many</string>"
                 "<key>RunAtLoad</key><true/><key>KeepAlive</key><true/></dict></plist>",
                 i);
        snprintf(file, sizeof(file), "many%d.plist", i);
        add_job(&f, dir_system, file, text);
    }
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 500);
    CHECK_INT(f.spawn_calls, 500);
    for (i = 0; i < 500; i++) {
        struct service *s;

        snprintf(label, sizeof(label), "com.test.many.%d", i);
        s = domain_find(&rt.system, label);
        if (s != NULL && s->state == STATE_RUNNING && s->pid != 0) {
            running++;
        }
    }
    CHECK_INT(running, 500);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_many_run_at_load(void)
{
    static struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    char text[256];
    char file[64];
    char label[64];
    int i;
    int turn;
    int running = 0;

    fake_platform_init(&f);
    f.channel_limit = 64;
    f.release_channels_on_wait = true;
    for (i = 0; i < 200; i++) {
        snprintf(text, sizeof(text),
                 "<plist><dict><key>Label</key><string>com.test.atload.%d</string>"
                 "<key>Program</key><string>/bin/many</string>"
                 "<key>RunAtLoad</key><true/></dict></plist>",
                 i);
        snprintf(file, sizeof(file), "atload%d.plist", i);
        add_job(&f, dir_system, file, text);
    }
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 200);
    for (turn = 0; turn < 8; turn++) {
        runtime_turn(&rt, 0);
    }
    for (i = 0; i < 200; i++) {
        struct service *s;

        snprintf(label, sizeof(label), "com.test.atload.%d", i);
        s = domain_find(&rt.system, label);
        if (s != NULL && s->state == STATE_RUNNING && s->pid != 0) {
            running++;
        }
    }
    CHECK_INT(running, 200);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* The descriptors come back without an event: launchd must look again by itself. */
static void test_deferred_retry_without_wake(void)
{
    static struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    struct service *s;

    fake_platform_init(&f);
    f.spawn_error = EAGAIN;
    add_job(&f, dir_system, "late.plist",
            "<plist><dict><key>Label</key><string>com.test.late</string>"
            "<key>Program</key><string>/bin/late</string>"
            "<key>RunAtLoad</key><true/></dict></plist>");
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    runtime_turn(&rt, -1);
    CHECK_INT(f.last_wait_ms, 1000);
    s = domain_find(&rt.system, "com.test.late");
    CHECK(s != NULL && s->state == STATE_WAITING);
    f.spawn_error = 0;
    runtime_turn(&rt, -1);
    CHECK(s != NULL && s->state == STATE_RUNNING && s->pid != 0);
    runtime_turn(&rt, -1);
    CHECK_INT(f.last_wait_ms, -1);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_bootstrap_port_created(void)
{
    struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};

    fake_platform_init(&f);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK(fake_port_find(&f, "com.apple.xpc.launchd.domain.system") != 0);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_budget_does_not_block(void)
{
    static struct fake_platform f;
    struct runtime rt;
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    char text[384];
    char file[64];
    char label[64];
    int i;
    int running = 0;

    fake_platform_init(&f);
    for (i = 0; i < 70; i++) {
        snprintf(text, sizeof(text),
                 "<plist><dict><key>Label</key><string>com.test.budget.%d</string>"
                 "<key>Program</key><string>/bin/budget</string>"
                 "<key>MachServices</key><dict><key>svc.budget.%d</key><true/></dict>"
                 "</dict></plist>",
                 i, i);
        snprintf(file, sizeof(file), "budget%d.plist", i);
        add_job(&f, dir_system, file, text);
    }
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 70);
    for (i = 0; i < 70; i++) {
        struct endpoint *ep;

        snprintf(label, sizeof(label), "svc.budget.%d", i);
        ep = endpoint_find(rt.endpoints, label);
        CHECK(ep != NULL);
        if (ep != NULL) {
            fake_push_event(&f, BOOTSTRAP_EVENT_MESSAGE, ep->port, false);
        }
    }
    runtime_turn(&rt, -1);
    CHECK_INT(f.last_wait_ms, 0);
    for (i = 0; i < 70; i++) {
        struct service *s;

        snprintf(label, sizeof(label), "com.test.budget.%d", i);
        s = domain_find(&rt.system, label);
        if (s != NULL && s->state == STATE_RUNNING && s->pid != 0) {
            running++;
        }
    }
    CHECK_INT(running, 70);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* A message that comes while launchd stops its jobs starts none. */
static void test_no_start_in_shutdown(void)
{
    static const char plist[] = "<plist><dict><key>Label</key><string>com.test.late</string>"
                                "<key>Program</key><string>/bin/late</string>"
                                "<key>MachServices</key><dict><key>com.test.late</key><true/>"
                                "</dict></dict></plist>";
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    static struct fake_platform f;
    struct runtime rt;

    fake_platform_init(&f);
    add_job(&f, dir_system, "late.plist", plist);
    add_job(&f, dir_system, "a.plist", plist_a);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 2);
    CHECK_INT(f.spawn_calls, 1);
    fake_add_signal(&f, SIGTERM);
    runtime_turn(&rt, 0);
    fake_send_message(&f, fake_port_find(&f, "com.test.late"));
    runtime_turn(&rt, 0);
    CHECK_INT(f.spawn_calls, 1);
    fake_exit_child(&f, fake_last_child(&f), 0);
    runtime_run(&rt, 0);
    CHECK_INT(rt.services_by_pid.count, 0);
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* A Mach service that dies before check-in must not spin on its queued message. */
static void test_early_death_is_throttled(void)
{
    static const char plist[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>"
        "<key>Label</key><string>com.test.early</string>"
        "<key>ProgramArguments</key><array><string>/bin/early</string></array>"
        "<key>MachServices</key><dict><key>com.test.early</key><true/></dict>"
        "</dict></plist>";
    static const char *const paths[] = {"/System/Library/LaunchDaemons"};
    static struct fake_platform f;
    struct runtime rt;
    struct service *svc;
    bootstrap_port_t port;

    fake_platform_init(&f);
    add_job(&f, dir_system, "early.plist", plist);
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    svc = domain_find(&rt.system, "com.test.early");
    port = fake_port_find(&f, "com.test.early");
    CHECK(svc != NULL && port != 0);
    if (svc != NULL && port != 0) {
        fake_send_message(&f, port);
        /* 60 s in steps of 100 ms; the job dies as soon as it is seen running. */
        for (int i = 0; i < 600; i++) {
            runtime_turn(&rt, 0);
            if (svc->pid > 0) {
                fake_exit_child(&f, svc->pid, WSTATUS_EXIT(1));
            }
            f.now_ms += 100;
        }
        CHECK(f.spawn_calls >= 5);
        CHECK(f.spawn_calls <= 7);
        CHECK_INT(fake_port_messages(&f, port), 1);
    }
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

void run_runtime_tests(void)
{
    test_log();
    test_spawn_request();
    test_domain_load();
    test_exit_timeout_and_signals();
    test_setup_failure();
    test_runtime_oom();
    test_signal_disposition();
    test_runtime_run_blocks();
    test_spawn_session_only();
    test_many_jobs();
    test_many_run_at_load();
    test_deferred_retry_without_wake();
    test_bootstrap_port_created();
    test_budget_does_not_block();
    test_early_death_is_throttled();
    test_no_start_in_shutdown();
}
