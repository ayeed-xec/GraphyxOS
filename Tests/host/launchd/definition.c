/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static bool define_text(struct fake_platform *f, struct log *log, const char *text,
                        struct definition *def, int *error)
{
    struct alloc mem = platform_alloc(&f->p);
    struct plist *plist = plist_parse(&mem, (const unsigned char *)text, strlen(text), NULL);
    int r;

    if (plist == NULL) {
        *error = EINVAL;
        return false;
    }
    r = definition_from_plist(&f->p, log, DOMAIN_SYSTEM, plist, def);
    plist_free(&mem, plist);
    *error = r;
    return r == 0;
}

static const char full_plist[] =
    "<plist><dict>\n"
    "<key>Label</key><string>com.example.job</string>\n"
    "<key>Program</key><string>/usr/bin/prog</string>\n"
    "<key>ProgramArguments</key><array><string>/usr/bin/prog</string>"
    "<string>arg1</string><string>arg2</string></array>\n"
    "<key>RunAtLoad</key><true/>\n"
    "<key>KeepAlive</key><false/>\n"
    "<key>Disabled</key><false/>\n"
    "<key>EnvironmentVariables</key><dict><key>FOO</key><string>bar</string>"
    "<key>EMPTY</key><string></string></dict>\n"
    "<key>WorkingDirectory</key><string>/tmp</string>\n"
    "<key>RootDirectory</key><string>/</string>\n"
    "<key>Umask</key><integer>18</integer>\n"
    "<key>UserName</key><string>daemon</string>\n"
    "<key>GroupName</key><string>wheel</string>\n"
    "<key>InitGroups</key><true/>\n"
    "<key>StandardInPath</key><string>/dev/null</string>\n"
    "<key>StandardOutPath</key><string>/var/log/out</string>\n"
    "<key>StandardErrorPath</key><string>/var/log/err</string>\n"
    "<key>SoftResourceLimits</key><dict><key>NumberOfFiles</key><integer>256</integer>"
    "<key>Stack</key><integer>8388608</integer></dict>\n"
    "<key>HardResourceLimits</key><dict><key>NumberOfFiles</key><integer>1024</integer></dict>\n"
    "<key>Nice</key><integer>5</integer>\n"
    "<key>ProcessType</key><string>Background</string>\n"
    "<key>ThrottleInterval</key><integer>2</integer>\n"
    "<key>ExitTimeOut</key><integer>5</integer>\n"
    "<key>AbandonProcessGroup</key><true/>\n"
    "<key>LaunchOnlyOnce</key><true/>\n"
    "</dict></plist>\n";

static bool env_has(char *const *envp, size_t count, const char *entry)
{
    size_t i;

    for (i = 0; i < count; i++) {
        if (strcmp(envp[i], entry) == 0) {
            return true;
        }
    }
    return false;
}

static void test_full_definition(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct alloc mem;
    int error = 0;

    fake_platform_init(&f);
    fake_add_user(&f, "daemon", 1, 1);
    fake_add_group(&f, "wheel", 0);
    mem = platform_alloc(&f.p);
    log_init(&log, &f.p);
    CHECK(define_text(&f, &log, full_plist, &def, &error));
    if (error == 0) {
        CHECK(strcmp(def.label, "com.example.job") == 0);
        CHECK(strcmp(def.program, "/usr/bin/prog") == 0);
        CHECK_INT(def.nargv, 3);
        CHECK(strcmp(def.argv[0], "/usr/bin/prog") == 0);
        CHECK(strcmp(def.argv[1], "arg1") == 0);
        CHECK(strcmp(def.argv[2], "arg2") == 0);
        CHECK(def.argv[3] == NULL);
        CHECK_INT(def.nenvp, 2);
        CHECK(env_has(def.envp, def.nenvp, "FOO=bar"));
        CHECK(env_has(def.envp, def.nenvp, "EMPTY="));
        CHECK(strcmp(def.working_directory, "/tmp") == 0);
        CHECK(strcmp(def.root_directory, "/") == 0);
        CHECK(def.umask_set && def.umask_value == 18);
        CHECK(def.user_set && def.uid == 1);
        CHECK(def.group_set && def.gid == 0);
        CHECK(def.init_groups);
        CHECK(strcmp(def.stdin_path, "/dev/null") == 0);
        CHECK(strcmp(def.stdout_path, "/var/log/out") == 0);
        CHECK(strcmp(def.stderr_path, "/var/log/err") == 0);
        CHECK(def.limits[LIMIT_NOFILE].have_soft && def.limits[LIMIT_NOFILE].soft == 256);
        CHECK(def.limits[LIMIT_NOFILE].have_hard && def.limits[LIMIT_NOFILE].hard == 1024);
        CHECK(def.limits[LIMIT_STACK].have_soft && def.limits[LIMIT_STACK].soft == 8388608);
        CHECK(!def.limits[LIMIT_STACK].have_hard);
        CHECK(!def.limits[LIMIT_CORE].have_soft);
        CHECK(def.nice_set && def.nice_value == 5);
        CHECK(def.process_type == PROC_BACKGROUND);
        CHECK(def.throttle_ms == 2000);
        CHECK(def.exit_timeout_ms == 5000);
        CHECK(def.run_at_load && !def.keep_alive && !def.disabled);
        CHECK(def.abandon_process_group && def.launch_only_once);
        definition_free(&mem, &def);
    }
    CHECK(fake_log_count_with(&f, "unknown") == 0);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_argv_rules(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct alloc mem;
    int error;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    log_init(&log, &f.p);

    CHECK(define_text(&f, &log,
                      "<plist><dict><key>Label</key><string>a</string>"
                      "<key>Program</key><string>/bin/a</string></dict></plist>",
                      &def, &error));
    if (error == 0) {
        CHECK_INT(def.nargv, 1);
        CHECK(strcmp(def.argv[0], "/bin/a") == 0);
        definition_free(&mem, &def);
    }

    CHECK(define_text(&f, &log,
                      "<plist><dict><key>Label</key><string>b</string>"
                      "<key>ProgramArguments</key><array><string>/bin/b</string>"
                      "<string>-x</string></array></dict></plist>",
                      &def, &error));
    if (error == 0) {
        CHECK(strcmp(def.program, "/bin/b") == 0);
        CHECK_INT(def.nargv, 2);
        CHECK(strcmp(def.argv[1], "-x") == 0);
        definition_free(&mem, &def);
    }

    CHECK(define_text(&f, &log,
                      "<plist><dict><key>Label</key><string>c</string>"
                      "<key>Program</key><string>/bin/c</string>"
                      "<key>ProgramArguments</key><array><string>/ignored</string>"
                      "<string>one</string></array></dict></plist>",
                      &def, &error));
    if (error == 0) {
        CHECK_INT(def.nargv, 2);
        CHECK(strcmp(def.argv[0], "/bin/c") == 0);
        CHECK(strcmp(def.argv[1], "one") == 0);
        definition_free(&mem, &def);
    }

    CHECK(define_text(&f, &log,
                      "<plist><dict><key>Label</key><string>d</string>"
                      "<key>Program</key><string>/bin/d</string>"
                      "<key>ProgramArguments</key><array><string>/bin/d</string></array>"
                      "</dict></plist>",
                      &def, &error));
    if (error == 0) {
        CHECK_INT(def.nargv, 1);
        definition_free(&mem, &def);
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_rejections(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    int error;

    fake_platform_init(&f);
    log_init(&log, &f.p);

#define REJECT(text)                                                                               \
    do {                                                                                           \
        error = 0;                                                                                 \
        CHECK(!define_text(&f, &log, text, &def, &error));                                         \
        CHECK_INT(error, EINVAL);                                                                  \
    } while (0)

    REJECT("<plist><dict></dict></plist>");
    REJECT("<plist><dict><key>Label</key><integer>3</integer></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string></string></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string>"
           "<key>Program</key><string>relative/prog</string></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string>"
           "<key>ProgramArguments</key><array><string>relative</string></array>"
           "</dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string>"
           "<key>ProgramArguments</key><array/></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string>"
           "<key>ProgramArguments</key><string>/bin/x</string></dict></plist>");
    REJECT("<plist><dict><key>Label</key><string>x</string>"
           "<key>ProgramArguments</key><array><string>/bin/x</string>"
           "<integer>1</integer></array></dict></plist>");
#undef REJECT

    {
        char *big = malloc(65536);
        size_t n = 0, i;
        const char *head = "<plist><dict><key>Label</key><string>many</string>"
                           "<key>ProgramArguments</key><array>";
        const char *entry = "<string>a</string>";

        memcpy(big + n, head, strlen(head));
        n += strlen(head);
        for (i = 0; i < MAX_ARGV + 2; i++) {
            memcpy(big + n, entry, strlen(entry));
            n += strlen(entry);
        }
        memcpy(big + n, "</array></dict></plist>", 24);
        n += 24;
        big[n] = '\0';
        CHECK(!define_text(&f, &log, big, &def, &error));
        free(big);
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_ignored_keys(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct alloc mem;
    int error;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    log_init(&log, &f.p);
    CHECK(
        define_text(&f, &log,
                    "<plist><dict>\n"
                    "<key>Label</key><string>com.example.ignored</string>\n"
                    "<key>ProgramArguments</key><array><string>/bin/x</string></array>\n"
                    "<key>Umask</key><integer>4095</integer>\n"
                    "<key>Nice</key><integer>30</integer>\n"
                    "<key>ThrottleInterval</key><integer>-5</integer>\n"
                    "<key>ExitTimeOut</key><string>soon</string>\n"
                    "<key>ProcessType</key><string>App</string>\n"
                    "<key>InitGroups</key><true/>\n"
                    "<key>WorkingDirectory</key><string>relative/dir</string>\n"
                    "<key>StandardOutPath</key><integer>42</integer>\n"
                    "<key>RunAtLoad</key><string>yes</string>\n"
                    "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
                    "<key>MachServices</key><dict><key>com.example.svc</key><true/></dict>\n"
                    "<key>WatchPaths</key><array><string>/tmp</string></array>\n"
                    "<key>SoftResourceLimits</key><dict><key>UnknownLimit</key><integer>1</integer>"
                    "<key>Core</key><integer>-1</integer></dict>\n"
                    "<key>EnvironmentVariables</key><dict><key>SECRET_NAME</key>"
                    "<string>sup3rsecret</string><key>BOOLVAR</key><true/>"
                    "<key>BAD=NAME</key><string>v</string></dict>\n"
                    "<key>MysteryKey</key><integer>1</integer>\n"
                    "</dict></plist>\n",
                    &def, &error));
    if (error == 0) {
        CHECK(!def.umask_set);
        CHECK(!def.nice_set);
        CHECK(def.throttle_ms == DEFAULT_THROTTLE_MS);
        CHECK(def.exit_timeout_ms == DEFAULT_EXIT_TIMEOUT_MS);
        CHECK(def.process_type == PROC_STANDARD);
        CHECK(!def.user_set && !def.group_set && !def.init_groups);
        CHECK(def.working_directory == NULL);
        CHECK(def.stdout_path == NULL);
        CHECK(!def.run_at_load);
        CHECK(!def.keep_alive);
        CHECK(!def.limits[LIMIT_CORE].have_soft);
        CHECK_INT(def.nenvp, 1);
        CHECK(strcmp(def.envp[0], "SECRET_NAME=sup3rsecret") == 0);
        CHECK(strstr(def.label, "sup3rsecret") == NULL);
        CHECK_INT(def.nmach_services, 1);
        CHECK(strcmp(def.mach_services[0].name, "com.example.svc") == 0);
        CHECK(!def.mach_services[0].hide_until_check_in);
        CHECK(!def.mach_services[0].reset_at_close);
        definition_free(&mem, &def);
    }
    CHECK(fake_log_count_with(&f, "EnvironmentVariables: entry ignored") >= 2);
    CHECK(fake_log_count_with(&f, "KeepAlive: dictionary conditions are phase 4") == 1);
    CHECK(fake_log_count_with(&f, "MachServices: phase 2 key") == 0);
    CHECK(fake_log_count_with(&f, "WatchPaths: phase 4 key") == 1);
    CHECK(fake_log_count_with(&f, "MysteryKey: unknown key") == 1);
    CHECK(fake_log_count_with(&f, "Umask: value out of range") == 1);
    CHECK(fake_log_count_with(&f, "ThrottleInterval: value out of range") == 1);
    CHECK(fake_log_count_with(&f, "InitGroups: ignored without a user") == 1);
    {
        size_t i;
        bool leaked = false;

        for (i = 0; i < f.nlogs; i++) {
            if (strstr(f.logs[i].line, "sup3rsecret") != NULL) {
                leaked = true;
            }
        }
        CHECK(!leaked);
    }

    /* User alone sets the group from the account entry. */
    fake_add_user(&f, "daemon", 1, 7);
    CHECK(define_text(&f, &log,
                      "<plist><dict><key>Label</key><string>u</string>"
                      "<key>Program</key><string>/bin/u</string>"
                      "<key>UserName</key><string>daemon</string></dict></plist>",
                      &def, &error));
    if (error == 0) {
        CHECK(def.user_set && def.uid == 1);
        CHECK(def.group_set && def.gid == 7);
        CHECK(def.init_groups);
        definition_free(&mem, &def);
    }
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_unknown_accounts(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    int error = 0;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    fake_add_user(&f, "daemon", 1, 7);
    fake_add_group(&f, "wheel", 0);
    CHECK(!define_text(&f, &log,
                       "<plist><dict><key>Label</key><string>baduser</string>"
                       "<key>Program</key><string>/bin/x</string>"
                       "<key>UserName</key><string>ghost</string></dict></plist>",
                       &def, &error));
    CHECK_INT(error, ENOENT);
    CHECK(fake_log_count_with(&f, "baduser: UserName ghost: unknown user") == 1);
    CHECK(!define_text(&f, &log,
                       "<plist><dict><key>Label</key><string>badgroup</string>"
                       "<key>Program</key><string>/bin/x</string>"
                       "<key>GroupName</key><string>ghostgroup</string></dict></plist>",
                       &def, &error));
    CHECK_INT(error, ENOENT);
    CHECK(fake_log_count_with(&f, "badgroup: GroupName ghostgroup: unknown group") == 1);
    CHECK(!define_text(&f, &log,
                       "<plist><dict><key>Label</key><string>goodgroupbaduser</string>"
                       "<key>Program</key><string>/bin/x</string>"
                       "<key>GroupName</key><string>wheel</string>"
                       "<key>UserName</key><string>ghost</string></dict></plist>",
                       &def, &error));
    CHECK_INT(error, ENOENT);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void test_definition_oom(void)
{
    struct fake_platform f;
    struct alloc mem;
    struct log log;
    long fail;
    bool finished = false;

    fake_platform_init(&f);
    fake_add_user(&f, "daemon", 1, 1);
    fake_add_group(&f, "wheel", 0);
    mem = platform_alloc(&f.p);
    log_init(&log, &f.p);
    for (fail = 1; fail < 4000 && !finished; fail++) {
        struct plist *plist;
        struct definition def;
        int error;

        f.fail_at = 0;
        plist = plist_parse(&mem, (const unsigned char *)full_plist, strlen(full_plist), NULL);
        if (plist == NULL) {
            CHECK(0);
            break;
        }
        f.fail_at = fail;
        f.alloc_calls = 0;
        f.failed_allocs = 0;
        error = definition_from_plist(&f.p, &log, DOMAIN_SYSTEM, plist, &def);
        if (error == 0) {
            definition_free(&mem, &def);
        }
        f.fail_at = 0;
        plist_free(&mem, plist);
        CHECK_INT(f.live, 0);
        if (f.failed_allocs == 0) {
            finished = true;
            CHECK_INT(error, 0);
        }
        else {
            CHECK(error != 0);
        }
    }
    CHECK(finished);
    fake_platform_free(&f);
}

static void test_mach_services(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct alloc mem;
    int error = -1;

    fake_platform_init(&f);
    memset(&log, 0, sizeof(log));
    log.platform = &f.p;
    memset(&def, 0, sizeof(def));
    mem = platform_alloc(&f.p);
    CHECK(define_text(&f, &log,
                      "<plist><dict>\n"
                      "<key>Label</key><string>com.example.mach</string>\n"
                      "<key>ProgramArguments</key><array><string>/bin/x</string></array>\n"
                      "<key>MachServices</key><dict>\n"
                      "<key>com.example.plain</key><true/>\n"
                      "<key>com.example.off</key><false/>\n"
                      "<key>com.example.flags</key><dict>"
                      "<key>HideUntilCheckIn</key><true/>"
                      "<key>ResetAtClose</key><true/>"
                      "<key>Unknown</key><true/></dict>\n"
                      "<key>com.example.bad</key><string>no</string>\n"
                      "</dict>\n"
                      "</dict></plist>\n",
                      &def, &error));
    if (error == 0) {
        CHECK_INT(def.nmach_services, 2);
        CHECK(strcmp(def.mach_services[0].name, "com.example.plain") == 0);
        CHECK(!def.mach_services[0].hide_until_check_in);
        CHECK(!def.mach_services[0].reset_at_close);
        CHECK(strcmp(def.mach_services[1].name, "com.example.flags") == 0);
        CHECK(def.mach_services[1].hide_until_check_in);
        CHECK(def.mach_services[1].reset_at_close);
        definition_free(&mem, &def);
    }
    CHECK(fake_log_count_with(&f, "MachServices com.example.bad") == 1);
    CHECK(fake_log_count_with(&f, "MachServices Unknown: unknown key") == 1);
    fake_platform_free(&f);
}

/* Both formats say why a list was refused; the binary one once did not. */
static void test_plist_reasons(void)
{
    static const char xml[] = "<plist><dict><key>A</key><true/><key>A</key><true/></dict></plist>";
    /* {"A": true, "A": true} */
    static const unsigned char binary[] = {
        'b',  'p', 'l',  'i',  's',  't',  '0',  '0',  /* 8: "A", 10: true, 11: the dictionary */
        0x51, 'A', 0x09, 0xd2, 0x00, 0x00, 0x01, 0x01, /* 16: three offsets, then the trailer */
        8,    10,  11,   0,    0,    0,    0,    0,    0, 1, 1, 0, 0, 0, 0, 0, 0,  0,
        3,    0,   0,    0,    0,    0,    0,    0,    2, 0, 0, 0, 0, 0, 0, 0, 16,
    };
    struct fake_platform f;
    struct alloc mem;
    const char *why = NULL;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    CHECK(plist_parse(&mem, (const unsigned char *)xml, strlen(xml), &why) == NULL);
    CHECK(why != NULL && strcmp(why, "duplicate dict key") == 0);
    why = NULL;
    CHECK(plist_parse(&mem, binary, sizeof(binary), &why) == NULL);
    CHECK(why != NULL && strcmp(why, "duplicate dict key") == 0);
    f.alloc_calls = 0;
    f.fail_at = 1;
    why = NULL;
    CHECK(plist_parse(&mem, binary, sizeof(binary), &why) == NULL);
    CHECK(why != NULL && strcmp(why, "out of memory") == 0);
    f.fail_at = 0;
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

void run_definition_tests(void)
{
    test_plist_reasons();
    test_full_definition();
    test_argv_rules();
    test_rejections();
    test_ignored_keys();
    test_unknown_accounts();
    test_definition_oom();
    test_mach_services();
}
