/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * shutdown and reboot of system_cmds. Each run is a process of its own, as the programs
 * keep state and end with exit. What they do to the machine is only written down.
 */

#include "check.h"

#include <bsm/audit.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <reboot2.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utmpx.h>
#include <vproc_priv.h>

#define TEXT_MAX 65536

static int checks;
static int failures;

/* What a run finds; reset() gives the usual. */
static struct {
    uid_t euid;
    const char *login; /* or NULL */
    bool no_user;
    pid_t forked; /* what fork() returns */
    bool detach_fails;
    int audit; /* AUC_*, or -1: no such call */
    bool no_wall;
    bool wall_fails;
    bool wall_hangs;
    int reboot_error;      /* of reboot3 and reboot */
    unsigned cancel_after; /* SIGTERM comes in this call of sleep; 0: never */
    const char *input;
} fake;

/* What it did. */
static char logged[TEXT_MAX];
static char out[TEXT_MAX];
static char err[TEXT_MAX];
static int status;

static time_t start; /* a local time that is no odd one */
static time_t now;
static const char *program;
static int log_file = -1;
static jmp_buf survive;
static bool survives;
static char nologin[PATH_MAX];

const char **fake_environ;
const char *fake_nologin = nologin;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n  status: %d\n  out: %.500s\n  err: %.500s\n"               \
                   "  log: %.1000s\n",                                                             \
                   __FILE__, __LINE__, #cond, status, out, err, logged);                           \
        }                                                                                          \
    } while (0)

/* ---- the machine ---- */

static void note(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void note(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    vdprintf(log_file, format, args);
    va_end(args);
}

static int fail_with(int error)
{
    errno = error;
    return -1;
}

int fake_reboot(int howto)
{
    note("REBOOT %d\n", howto);
    return fail_with(fake.reboot_error != 0 ? fake.reboot_error : EPERM);
}

static void note_nologin(void)
{
    char text[TEXT_MAX];
    int file = open(nologin, O_RDONLY);
    ssize_t length = file >= 0 ? read(file, text, sizeof(text)) : -1;

    if (length < 0) {
        note("logins allowed\n");
    }
    else {
        note("no logins: %.*s\n", (int)length, text);
    }
    if (file >= 0) {
        close(file);
    }
}

void *reboot3(int howto)
{
    note_nologin();
    note("reboot3 %d at %lld\n", howto, (long long)(now - start));
    errno = fake.reboot_error;
    return fake.reboot_error != 0 ? &fake : NULL;
}

int fake_kill(pid_t pid, int number)
{
    note("KILL %d %d\n", (int)pid, number);
    return fail_with(EPERM);
}

pid_t fake_fork(void)
{
    note("fork\n");
    return fake.forked >= 0 ? fake.forked : fail_with(EAGAIN);
}

static FILE *wall; /* so that one that hangs is not lost */

FILE *fake_popen(const char *command, const char *mode)
{
    note("popen %s %s %s\n", command, mode, fake_environ != NULL ? fake_environ[0] : "?");
    if (fake.wall_fails) {
        errno = EMFILE;
        return NULL;
    }
    wall = fdopen(dup(log_file), mode);
    return wall;
}

int fake_pclose(FILE *file)
{
    if (fake.wall_hangs) {
        fflush(file);
        raise(SIGALRM);
        note("STILL WAITS\n");
    }
    return fclose(file);
}

void fake_sync(void)
{
    note("sync\n");
}

int fake_setpriority(int which, int who, int priority)
{
    note("setpriority %d %d %d\n", which, who, priority);
    return 0;
}

pid_t fake_setsid(void)
{
    note("setsid\n");
    return 1;
}

vproc_err_t _vprocmgr_detach_from_console(vproc_flags_t flags)
{
    note("detach %d\n", (int)flags);
    return fake.detach_fails ? (vproc_err_t)(void *)&fake : NULL;
}

struct utmpx *fake_pututxline(const struct utmpx *entry)
{
    note("utmpx %d at %lld\n", entry->ut_type, (long long)(entry->ut_tv.tv_sec - start));
    return NULL;
}

void fake_openlog(const char *name, int options, int facility)
{
    (void)options;
    (void)facility;
    note("openlog %s\n", name);
}

void fake_syslog(int priority, const char *format, ...)
{
    va_list args;

    note("syslog %d ", priority);
    va_start(args, format);
    vdprintf(log_file, format, args);
    va_end(args);
    note("\n");
}

int fake_auditon(int command, void *data, int length)
{
    long condition = fake.audit;

    if (fake.audit < 0) {
        return fail_with(ENOSYS);
    }
    if (command != A_GETCOND || length != (int)sizeof(condition)) {
        return fail_with(EINVAL);
    }
    memcpy(data, &condition, sizeof(condition));
    return 0;
}

int fake_access(const char *path, int mode)
{
    if (strcmp(path, "/usr/bin/wall") != 0 || mode != X_OK) {
        note("ACCESS %s %d\n", path, mode);
    }
    return fake.no_wall ? fail_with(ENOENT) : 0;
}

/* ---- the time, which only sleep moves ---- */

time_t fake_time(time_t *result)
{
    if (result != NULL) {
        *result = now;
    }
    return now;
}

int fake_gettimeofday(struct timeval *time, void *zone)
{
    (void)zone;
    *time = (struct timeval){.tv_sec = now};
    return 0;
}

unsigned fake_sleep(unsigned seconds)
{
    if (seconds != 0) {
        note("sleep %u\n", seconds);
    }
    if (fake.cancel_after != 0 && --fake.cancel_after == 0) {
        note_nologin();
        raise(SIGTERM);
    }
    now += seconds;
    return 0;
}

unsigned fake_alarm(unsigned seconds)
{
    (void)seconds;
    return 0;
}

/* ---- who runs it ---- */

uid_t fake_geteuid(void)
{
    return fake.euid;
}

uid_t fake_getuid(void)
{
    return 501;
}

char *fake_getlogin(void)
{
    return (char *)(uintptr_t)fake.login;
}

struct passwd *fake_getpwuid(uid_t uid)
{
    static char name[] = "by-uid";
    static struct passwd user = {.pw_name = name};

    return uid == 501 && !fake.no_user ? &user : NULL;
}

int fake_gethostname(char *name, size_t size)
{
    snprintf(name, size, "%s", "host");
    return 0;
}

const char *fake_getprogname(void)
{
    return program;
}

/* ---- the end ---- */

void fake_exit(int code)
{
    if (survives) {
        longjmp(survive, 1);
    }
    exit(code);
}

static void say(int error, const char *format, va_list args)
{
    if (survives) {
        return;
    }
    fprintf(stderr, "%s: ", program);
    if (format != NULL) {
        vfprintf(stderr, format, args);
    }
    if (error >= 0) {
        fprintf(stderr, "%s%s", format != NULL ? ": " : "", strerror(error));
    }
    fprintf(stderr, "\n");
}

void fake_err(int code, const char *format, ...)
{
    int error = errno;
    va_list args;

    va_start(args, format);
    say(error, format, args);
    va_end(args);
    fake_exit(code);
}

void fake_errx(int code, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    say(-1, format, args);
    va_end(args);
    fake_exit(code);
}

void fake_warn(const char *format, ...)
{
    int error = errno;
    va_list args;

    va_start(args, format);
    say(error, format, args);
    va_end(args);
}

void fake_warnx(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    say(-1, format, args);
    va_end(args);
}

/* ---- running ---- */

static void reset(void)
{
    memset(&fake, 0, sizeof(fake));
    fake.login = "operator";
    fake.audit = AUC_NOAUDIT;
    fake.input = "";
}

static void read_back(FILE *file, char text[TEXT_MAX])
{
    size_t length;

    rewind(file);
    length = fread(text, 1, TEXT_MAX - 1, file);
    text[length] = '\0';
    fclose(file);
}

static void run_arguments(int argc, char **argv)
{
    FILE *files[4] = {tmpfile(), tmpfile(), tmpfile(), tmpfile()};
    int ended = 0;
    pid_t child;

    if (files[0] == NULL || files[1] == NULL || files[2] == NULL || files[3] == NULL) {
        perror("tmpfile");
        exit(2);
    }
    fputs(fake.input, files[0]);
    rewind(files[0]);
    unlink(nologin);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        perror("fork");
        exit(2);
    }
    if (child == 0) {
        for (int i = 0; i < 3; i++) {
            dup2(fileno(files[i]), i);
        }
        log_file = fcntl(fileno(files[3]), F_DUPFD, 10);
        fcntl(log_file, F_SETFL, O_APPEND);
        program = argv[0];
        exit(strcmp(program, "shutdown") == 0 ? shutdown_main(argc, argv)
                                              : reboot_main(argc, argv));
    }
    while (waitpid(child, &ended, 0) < 0 && errno == EINTR) {
    }
    status = WIFEXITED(ended) ? WEXITSTATUS(ended) : 1000 + WTERMSIG(ended);
    fclose(files[0]);
    read_back(files[1], out);
    read_back(files[2], err);
    read_back(files[3], logged);
    /* The real reboot(2) is for reboot -q alone, and nobody sends a signal. */
    CHECK(strstr(logged, "KILL") == NULL && strstr(logged, "ACCESS") == NULL);
}

/* With the arguments up to NULL. Returns the status. */
static int run(const char *argument, ...) __attribute__((sentinel));

static int run(const char *argument, ...)
{
    char text[32][256];
    char *argv[33];
    int argc = 0;
    va_list args;

    va_start(args, argument);
    for (; argument != NULL && argc < 32; argument = va_arg(args, const char *)) {
        /* shutdown writes into them. */
        snprintf(text[argc], sizeof(text[argc]), "%s", argument);
        argv[argc] = text[argc];
        argc++;
    }
    va_end(args);
    argv[argc] = NULL;
    run_arguments(argc, argv);
    return status;
}

static bool did(const char *text)
{
    return strstr(logged, text) != NULL;
}

static bool did_nothing(void)
{
    return logged[0] == '\0';
}

static bool said(const char *text)
{
    return strcmp(err, text) == 0;
}

static int count(const char *text)
{
    int n = 0;

    for (const char *at = logged; (at = strstr(at, text)) != NULL; at += strlen(text)) {
        n++;
    }
    return n;
}

/* ---- reboot and halt ---- */

static void test_reboot(void)
{
    reset();
    CHECK(run("reboot", NULL) == 0 && err[0] == '\0' && out[0] == '\0');
    CHECK(strcmp(logged, "openlog reboot\nsyslog 2 rebooted by operator\nutmpx 11 at 0\nsync\n"
                         "logins allowed\nreboot3 0 at 0\n") == 0);
    CHECK(run("halt", NULL) == 0);
    CHECK(strcmp(logged, "openlog halt\nsyslog 2 halted by operator\nutmpx 11 at 0\nsync\n"
                         "logins allowed\nreboot3 8 at 0\n") == 0);
    CHECK(run("reboot", "-l", NULL) == 0 && !did("syslog") && did("sync") && did("reboot3 0 "));
    CHECK(run("halt", "-l", NULL) == 0 && !did("syslog") && did("reboot3 8 "));
    CHECK(run("reboot", "-N", NULL) == 0 && !did("sync") && did("reboot3 0 "));
    CHECK(run("reboot", "-u", NULL) == 0 && said("reboot: -u has no effect\n") &&
          did("reboot3 0 "));
    fake.login = NULL;
    CHECK(run("reboot", NULL) == 0 && did("rebooted by by-uid\n"));
    fake.no_user = true;
    CHECK(run("reboot", NULL) == 0 && did("rebooted by ???\n"));
}

static void test_reboot_quick(void)
{
    static const struct {
        const char *name;
        const char *option;
        const char *asked;
    } cases[] = {
        {"reboot", "-q", "REBOOT 0\n"},   {"halt", "-q", "REBOOT 8\n"},
        {"reboot", "-qn", "REBOOT 4\n"},  {"halt", "-nq", "REBOOT 12\n"},
        {"reboot", "-qlN", "REBOOT 0\n"},
    };

    reset();
    fake.reboot_error = EBUSY;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        /* The kernel and nothing else; it came back, so it failed. */
        CHECK(run(cases[i].name, cases[i].option, NULL) == 1);
        CHECK(strcmp(logged, cases[i].asked) == 0);
        CHECK(strstr(err, strerror(EBUSY)) != NULL);
    }
}

static void test_reboot_refused(void)
{
    static const int errors[] = {EPERM, EINVAL, ENOTSUP, ENOMEM, EPIPE, EIO, EBADMSG};
    char expected[256];

    reset();
    /* launchd writes the disks whatever one asks for: said before anything is done. */
    CHECK(run("reboot", "-n", NULL) == 1 && did_nothing() &&
          said("reboot: -n is not supported without -q: launchd always writes the disks\n"));
    CHECK(run("halt", "-ln", NULL) == 1 && did_nothing() && err[0] != '\0');
    CHECK(run("reboot", "-n", "-N", NULL) == 1 && did_nothing() &&
          said("reboot: -N cannot be used with -n\n"));
    CHECK(run("reboot", "-p", NULL) == 1 && did_nothing() &&
          strstr(err, "usage: reboot [-lNnq]\n") != NULL);
    CHECK(run("halt", "-c", NULL) == 1 && did_nothing() &&
          strstr(err, "usage: halt [-lNnq]\n") != NULL);
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        fake.reboot_error = errors[i];
        snprintf(expected, sizeof(expected), "reboot: launchd reboot failed: %s\n",
                 strerror(errors[i]));
        CHECK(run("reboot", NULL) == 1 && did("reboot3 0 ") && said(expected));
    }
    fake.euid = 501;
    snprintf(expected, sizeof(expected), "reboot: %s\n", strerror(EPERM));
    CHECK(run("reboot", NULL) == 1 && did_nothing() && said(expected));
    CHECK(run("reboot", "-q", NULL) == 1 && did_nothing() && said(expected));
    CHECK(run("halt", NULL) == 1 && did_nothing());
}

/* ---- shutdown ---- */

#define BANNER_FINAL "\a*** FINAL System shutdown message from operator@host ***\a\n"
#define BANNER "\a*** System shutdown message from operator@host ***\a\n"

static void test_shutdown_now(void)
{
    char when[32];

    snprintf(when, sizeof(when), "%.5s", ctime(&start) + 11);
    reset();
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && err[0] == '\0');
    CHECK(strcmp(out, "Shutdown NOW!\n\r\nSystem shutdown time has arrived\a\a\r\n") == 0);
    /* No fork: who runs it waits for the end. */
    CHECK(!did("fork") && !did("detach") && did("setsid\n") && !did("sleep"));
    CHECK(did("popen /usr/bin/wall -n w PATH=/usr/bin:/bin"));
    CHECK(did(BANNER_FINAL "System going down IMMEDIATELY\n\n"));
    CHECK(count("popen") == 1);
    CHECK(did("syslog 5 reboot by operator: \n") && did("utmpx 11 at 0\n"));
    CHECK(did("no logins: \n\nNO LOGINS: System going down at ") && did(when));
    CHECK(did("reboot3 0 at 0\n"));
    CHECK(access(nologin, F_OK) != 0);

    CHECK(run("shutdown", "-h", "NOW", NULL) == 0 && did("syslog 5 halt by operator") &&
          did("reboot3 8 at 0\n"));
    CHECK(run("shutdown", "-p", "now", NULL) == 0 && did("reboot3 8 at 0\n"));
    CHECK(run("shutdown", "-r", "+0", NULL) == 0 && did("reboot3 0 at 0\n"));
    /* It asks launchd with or without -o. */
    CHECK(run("shutdown", "-or", "now", NULL) == 0 && did("reboot3 0 at 0\n"));
    CHECK(run("shutdown", "-ur", "now", NULL) == 0 && said("shutdown: -u has no effect\n") &&
          did("reboot3 0 at 0\n"));
    fake.login = NULL;
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && did("reboot by by-uid: \n"));
}

static void test_shutdown_kick(void)
{
    reset();
    CHECK(run("shutdown", "-k", "now", "just", "a", "drill", NULL) == 0);
    CHECK(!did("reboot3") && !did("utmpx") && did(BANNER_FINAL) && did("just a drill\n"));
    CHECK(strstr(out, "but you'll have to do it yourself") != NULL);
    /* Logins stay disabled: that is what -k is for. */
    CHECK(access(nologin, F_OK) == 0);
}

static void test_shutdown_later(void)
{
    char expected[128];

    reset();
    /* The parent says who goes on. */
    fake.forked = 4711;
    CHECK(run("shutdown", "-r", "+5", NULL) == 0 && said("shutdown: [pid 4711]\n"));
    CHECK(strstr(out, "Shutdown at ") == out && did("fork\n") && !did("setsid") &&
          !did("reboot3") && !did("popen"));

    fake.forked = 0;
    CHECK(run("shutdown", "-r", "+20", "back", "soon", NULL) == 0);
    CHECK(did("fork\ndetach 0\nsetsid\nopenlog shutdown\n"));
    CHECK(count("popen") == 7 && count(BANNER "System going down in ") == 5 &&
          count(BANNER_FINAL) == 1 && count("back soon\n") == 9);
    CHECK(did("in 10 minutes\n") && did("in 5 minutes\n") && did("in 2 minutes\n") &&
          did("in 1 minute\n") && did("in 30 seconds\n"));
    CHECK(did(BANNER "System going down at ") && did("syslog 5 reboot by operator: back soon\n"));
    CHECK(did("reboot3 0 at 1200\n") && err[0] == '\0');

    /* Logins go on until five minutes before. */
    fake.cancel_after = 2; /* 10 minutes before */
    CHECK(run("shutdown", "-r", "+20", NULL) == 1000 + SIGTERM && did("logins allowed\n") &&
          !did("reboot3"));
    fake.cancel_after = 4;
    CHECK(run("shutdown", "-r", "+20", NULL) == 0 && did("NO LOGINS") && !did("reboot3"));
    CHECK(access(nologin, F_OK) != 0);

    fake.cancel_after = 0;
    fake.detach_fails = true;
    CHECK(run("shutdown", "-r", "+1", NULL) == 0 && said("shutdown: can't detach from console\n") &&
          did("reboot3 0 at 60\n"));
    fake.detach_fails = false;

    fake.forked = -1;
    snprintf(expected, sizeof(expected), "shutdown: fork: %s\n", strerror(EAGAIN));
    CHECK(run("shutdown", "-r", "+1", NULL) == 1 && said(expected) && !did("reboot3"));
}

/* Whatever the time, it is that time when launchd is asked, and never earlier. */
static void test_shutdown_is_punctual(void)
{
    static const long seconds[] = {1,    29,   30,   31,    59,    60,    61,    119,    120,
                                   299,  300,  301,  599,   600,   1199,  1200,  1800,   3599,
                                   3600, 7200, 7201, 17999, 18000, 35999, 36000, 100000, INT_MAX};
    char argument[32];
    char expected[64];

    reset();
    for (size_t i = 0; i < sizeof(seconds) / sizeof(seconds[0]); i++) {
        snprintf(argument, sizeof(argument), "+%lds", seconds[i]);
        snprintf(expected, sizeof(expected), "reboot3 8 at %ld\n", seconds[i]);
        CHECK(run("shutdown", "-h", argument, NULL) == 0 && did(expected) && count("reboot3") == 1);
    }
}

static void test_shutdown_messages(void)
{
    static char shutdown[] = "shutdown";
    static char kick[] = "-k";
    static char at[] = "now";
    static char word[] = "zzzzzzz";
    static char *many[BUFSIZ / 4];
    static char longest[BUFSIZ + 1];
    static char input[2 * BUFSIZ];

    reset();
    /* Read from the input, all of its lines. */
    fake.input = "first line\nsecond line\n";
    CHECK(run("shutdown", "-", "-k", "now", NULL) == 0 && did("first line\nsecond line\n"));
    /* -q is quiet: no message, and it cannot be given one. */
    fake.input = "";
    CHECK(run("shutdown", "-rq", "now", NULL) == 0 && !did("popen") && did("reboot3 0 "));
    CHECK(run("shutdown", "-rq", "+20", NULL) == 0 && !did("popen") && did("reboot3 0 at 1200"));
    CHECK(run("shutdown", "-rq", "now", "hello", NULL) == 1 && did_nothing() &&
          strstr(err, "warning-message supplied but suppressed with -q") != NULL);
    /* Longer than the buffer: cut, and nothing past its end. */
    memset(input, 'y', sizeof(input) - 1);
    fake.input = input;
    CHECK(run("shutdown", "-", "-k", "now", NULL) == 0 && did("yyyy\n"));
    fake.input = "";
    /* Many short words: the blanks between them count as well. */
    many[0] = shutdown;
    many[1] = kick;
    many[2] = at;
    for (int i = 3; i < BUFSIZ / 4 - 1; i++) {
        many[i] = word;
    }
    run_arguments(BUFSIZ / 4 - 1, many);
    CHECK(status == 0 && did("zzzzzzz zzzzzzz"));
    memset(longest, 'w', sizeof(longest) - 1);
    many[3] = longest;
    many[4] = NULL;
    run_arguments(4, many);
    CHECK(status == 0 && !did("www"));

    /* Without a wall that works the system still goes down. */
    fake.no_wall = true;
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && !did("popen") && did("reboot3 0 "));
    fake.no_wall = false;
    fake.wall_fails = true;
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && did("can't find /usr/bin/wall") &&
          did("reboot3 0 "));
    fake.wall_fails = false;
    fake.wall_hangs = true;
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && !did("STILL WAITS") && did("reboot3 0 "));
}

static void test_shutdown_refused(void)
{
    static const int errors[] = {EPERM, EINVAL, ENOTSUP, ENOMEM, EPIPE};
    static const char *const bad[][4] = {
        {NULL},         {"-r"},         {"now"},       {"+5"},        {"-rh", "now"},
        {"-rk", "now"}, {"-hk", "now"}, {"-x", "now"}, {"-c", "now"},
    };
    char expected[256];

    reset();
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(run("shutdown", bad[i][0], bad[i][1], NULL) == 1 && did_nothing() &&
              strstr(err, "usage: shutdown") != NULL);
    }
    /* What cannot be done is said at once, not when the time has come. */
    CHECK(run("shutdown", "-s", "+60", NULL) == 1 && did_nothing() &&
          said("shutdown: -s is not supported: this system cannot sleep\n"));
    CHECK(run("shutdown", "-r", "-o", "-n", "+60", NULL) == 1 && did_nothing() &&
          said("shutdown: -n is not supported: launchd always writes the disks\n"));

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        fake.reboot_error = errors[i];
        snprintf(expected, sizeof(expected), "shutdown: launchd reboot failed: %s\n",
                 strerror(errors[i]));
        CHECK(run("shutdown", "-r", "now", NULL) == 1 && said(expected));
        CHECK(did("syslog 3 shutdown: launchd reboot failed: "));
        /* The system stays, so people may log in again. */
        CHECK(access(nologin, F_OK) != 0);
    }
    fake.reboot_error = 0;
    fake.euid = 501;
    CHECK(run("shutdown", "-r", "now", NULL) == 1 && did_nothing() &&
          said("shutdown: NOT super-user\n"));
    CHECK(run("shutdown", NULL) == 1 && did_nothing() && said("shutdown: NOT super-user\n"));
}

static void test_shutdown_audit(void)
{
    reset();
    fake.audit = AUC_AUDITING;
    CHECK(run("shutdown", "-r", "now", NULL) == 1 && !did("reboot3") && !did("popen") &&
          said("shutdown: Audit Error: audit records are not supported\n"));
    fake.audit = -1;
    CHECK(run("shutdown", "-r", "now", NULL) == 0 && did("reboot3 0 ") &&
          said("shutdown: Could not determine audit condition\n"));
}

/* ---- the time of shutdown ---- */

/* False for a bad time. */
static bool parse(const char *text, time_t *offset, time_t *when)
{
    /* In a block of its own size, so that a step past its end is seen. */
    char *argument = strdup(text);
    volatile bool good = false;

    survives = true;
    if (setjmp(survive) == 0) {
        shutdown_parse_time(argument, offset, when);
        good = true;
    }
    survives = false;
    free(argument);
    return good;
}

static time_t local(int year, int month, int day, int hour, int minute)
{
    struct tm tm = {.tm_year = year - 1900,
                    .tm_mon = month - 1,
                    .tm_mday = day,
                    .tm_hour = hour,
                    .tm_min = minute,
                    .tm_isdst = -1};

    return mktime(&tm);
}

static void test_times(void)
{
    static const struct {
        const char *text;
        long offset;
    } relative[] = {
        {"now", 0},        {"Now", 0},           {"+0", 0},
        {"+5", 300},       {"+5m", 300},         {"+5min", 300},
        {"+5MINS", 300},   {"+2h", 7200},        {"+2hour", 7200},
        {"+2hours", 7200}, {"+90s", 90},         {"+90sec", 90},
        {"+90secs", 90},   {"+0000000005", 300}, {"+2147483647s", INT_MAX},
    };
    static const char *const bad[] = {
        "",
        "+",
        "+-5",
        "+ 5",
        "+5x",
        "+5 m",
        "+5d",
        "-5",
        "5",
        "12",
        "123",
        "12345",
        "2400",
        "1260",
        "24:00",
        "12:60",
        "1:23",
        "12:3",
        "12:345",
        "12::3",
        ":1234",
        "12:34:56",
        "noon",
        "now!",
        "00121200",
        "13011200",
        "2701001200",
        "2701321200",
        "2613011200",
        "27010112000",
        "+0x5",
        "1234567",
        "123456789",
        "12\xc3\xa9",
        "+2147483648s",
        "+35791395",
        "+596524h",
        "+9223372036854775807",
        "+9223372036854775808",
        "+99999999999999999999999",
        "+153722867280912931",
    };
    /* The clock says 2026-12-31 10:30, a Thursday. */
    const struct {
        const char *text;
        time_t when;
    } absolute[] = {
        {"1031", local(2026, 12, 31, 10, 31)},
        {"10:31", local(2026, 12, 31, 10, 31)},
        {"1030", local(2026, 12, 31, 10, 30)},
        {"2359", local(2026, 12, 31, 23, 59)},
        /* Already past today: tomorrow, here next year. */
        {"0900", local(2027, 1, 1, 9, 0)},
        {"10:29", local(2027, 1, 1, 10, 29)},
        {"311200", local(2026, 12, 31, 12, 0)},
        {"12311200", local(2026, 12, 31, 12, 0)},
        {"2612311200", local(2026, 12, 31, 12, 0)},
        {"2701010000", local(2027, 1, 1, 0, 0)},
        {"27010100:00", local(2027, 1, 1, 0, 0)},
        {"2802291200", local(2028, 2, 29, 12, 0)},
        {"9912312359", local(2099, 12, 31, 23, 59)},
        /* Two digits before last year's are of the next century. */
        {"0001010000", local(2100, 1, 1, 0, 0)},
    };
    static const char *const past[] = {"301200", "12311000", "2612311029", "2501011200"};
    time_t offset;
    time_t when;

    reset();
    now = start;
    for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++) {
        snprintf(logged, sizeof(logged), "%s", relative[i].text);
        CHECK(parse(relative[i].text, &offset, &when));
        CHECK(offset == relative[i].offset && when == start + relative[i].offset);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        snprintf(logged, sizeof(logged), "%s", bad[i]);
        CHECK(!parse(bad[i], &offset, &when));
    }
    for (size_t i = 0; i < sizeof(absolute) / sizeof(absolute[0]); i++) {
        snprintf(logged, sizeof(logged), "%s", absolute[i].text);
        CHECK(parse(absolute[i].text, &offset, &when));
        CHECK(when == absolute[i].when && offset == when - start);
    }
    for (size_t i = 0; i < sizeof(past) / sizeof(past[0]); i++) {
        CHECK(run("shutdown", "-r", past[i], NULL) == 1 && did_nothing() &&
              said("shutdown: that time is already past.\n"));
    }
    CHECK(run("shutdown", "-r", "soon", NULL) == 1 && did_nothing() &&
          said("shutdown: bad time format\n"));
}

static void test_random_times(void)
{
    static const char letters[] = "00112233445566778899:+mhsinoecurw- ";
    uint64_t seed = 20261231;
    int good = 0;

    now = start;
    for (int i = 0; i < 40000; i++) {
        char text[16];
        size_t length;
        time_t offset = -1;
        time_t when = -1;

        seed = seed * 6364136223846793005u + 1442695040888963407u;
        length = (seed >> 33) % sizeof(text);
        for (size_t j = 0; j < length; j++) {
            seed = seed * 6364136223846793005u + 1442695040888963407u;
            /* Most of them only digits, or none would be good. */
            text[j] = letters[(seed >> 33) % (i % 4 != 0 ? 20 : sizeof(letters) - 1)];
        }
        text[length] = '\0';
        if (length != 0 && i % 8 == 1) {
            text[0] = '+';
        }
        if (parse(text, &offset, &when)) {
            good++;
            if (offset < 0 || offset > UINT_MAX || when != start + offset) {
                snprintf(logged, sizeof(logged), "%s", text);
                CHECK(!"a time out of range");
            }
        }
    }
    CHECK(good > 200);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: check <directory>\n");
        return 2;
    }
    snprintf(nologin, sizeof(nologin), "%s/nologin", argv[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    now = start = local(2026, 12, 31, 10, 30);
    test_reboot();
    test_reboot_quick();
    test_reboot_refused();
    test_shutdown_now();
    test_shutdown_kick();
    test_shutdown_later();
    test_shutdown_is_punctual();
    test_shutdown_messages();
    test_shutdown_refused();
    test_shutdown_audit();
    test_times();
    test_random_times();
    printf("programs: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
