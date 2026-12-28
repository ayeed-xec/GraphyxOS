/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the volume that has Apple's tests of the Objective-C runtime (ADR-271). It runs
 * what Tools/objctest compiled and judges it by the rules of Apple's test.pl. The comment at the
 * head of Tools/objctest/objctest.c tells what /objc4 holds.
 *
 * The run is as expected when every test passes in each configuration it has, but for those that
 * /objc4/known lists, and each of those does not.
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BASE "/objc4"

/* Seconds. Emulated, the slowest test needs a few minutes. */
#define TIME_LIMIT 900

/* Lines of a failed test that go to the console. */
#define LINES_SHOWN 40

static void die(const char *what) __attribute__((noreturn));

static void die(const char *what)
{
    printf("objc4: %s: %s\n", what, strerror(errno));
    fflush(stdout);
    exit(43);
}

static char *print(const char *format, ...) __attribute__((format(printf, 1, 2)));

static char *print(const char *format, ...)
{
    va_list arguments;
    char *text;

    va_start(arguments, format);
    if (vasprintf(&text, format, arguments) < 0)
        die("memory");
    va_end(arguments);
    return text;
}

/* All that can be read, until the end or `deadline`. */
static char *read_all(int file, time_t deadline, bool *late)
{
    size_t length = 0, room = 4096;
    char *text = malloc(room);

    *late = false;
    while (text) {
        struct pollfd wait = {.fd = file, .events = POLLIN};
        time_t left = deadline - time(NULL);
        ssize_t count;

        if (deadline != 0 && (left <= 0 || poll(&wait, 1, (int)left * 1000) == 0)) {
            *late = true;
            break;
        }
        count = read(file, text + length, room - length - 1);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        length += (size_t)count;
        if (room - length < 2048)
            text = reallocf(text, room *= 2);
    }
    if (!text)
        die("memory");
    text[length] = '\0';
    return text;
}

/* The file, or NULL when it is not there. */
static char *read_file(const char *path)
{
    int file = open(path, O_RDONLY | O_CLOEXEC);
    char *text;
    bool late;

    if (file < 0 && errno == ENOENT)
        return NULL;
    if (file < 0)
        die(path);
    text = read_all(file, 0, &late);
    close(file);
    return text;
}

/*
 * A pattern of Apple's tests is one of Perl. The enhanced expressions of macOS have what the tests
 * use of it but one thing: in brackets a backslash is itself. There are two such, [^\s] and
 * [\S\s], and the second is any character, the end of a line too, which `.` does not match.
 */
static char *without_perl(const char *pattern)
{
    static const char *const forms[][2] = {
        {"[^\\s]", "[^[:space:]]"},
        {"[\\S\\s]", "(.|\n)"},
    };
    char *result = calloc(1, 3 * strlen(pattern) + 1);
    size_t length = 0;

    if (!result)
        die("memory");
    while (*pattern) {
        size_t i = 0;

        while (i < 2 && strncmp(pattern, forms[i][0], strlen(forms[i][0])) != 0)
            i++;
        if (i == 2) {
            result[length++] = *pattern++;
            continue;
        }
        pattern += strlen(forms[i][0]);
        strcpy(result + length, forms[i][1]);
        length += strlen(forms[i][1]);
    }
    return result;
}

static regex_t *compile(const char *pattern)
{
    static regex_t expression;
    char why[128], *own = without_perl(pattern);
    int error = regcomp(&expression, own, REG_EXTENDED | REG_ENHANCED | REG_NEWLINE);

    free(own);
    if (error == 0)
        return &expression;
    regerror(error, &expression, why, sizeof(why));
    printf("objc4: %s in the pattern %s\n", why, pattern);
    return NULL;
}

/* The pattern has to match all of the text. */
static bool matches_all(const char *text, const char *pattern)
{
    regex_t *expression = compile(pattern);
    size_t length = strlen(text);
    regmatch_t match;
    bool found;

    if (!expression)
        return false;
    found = regexec(expression, text, 1, &match, 0) == 0;
    regfree(expression);
    if (!found || match.rm_so != 0)
        return false;
    /* `$` also matches before the end of the last line. */
    return (size_t)match.rm_eo == length ||
           ((size_t)match.rm_eo == length - 1 && text[length - 1] == '\n');
}

/* --- judging ---------------------------------------------------------------------------------- */

static bool is_noise(const char *line)
{
    static const char *const malloc_says[] = {
        "malloc: enabling scribbling to detect mods to free",
        "malloc: stack logs being written into",
        "malloc: stack logs deleted from",
        "malloc: recording malloc and VM allocation stacks",
    };

    for (size_t i = 0; i < sizeof(malloc_says) / sizeof(malloc_says[0]); i++) {
        if (strstr(line, malloc_says[i]))
            return true;
    }
    return strncmp(line, "VERBOSE: ", 9) == 0 || strncmp(line, "WARN: ", 6) == 0;
}

/* The output without the lines that do not count, each line with its end, none empty at the end. */
static char *filtered(const char *output, const char *filter)
{
    char *all = strdup(output), *rest = all, *line;
    char *kept = calloc(1, strlen(output) + 2);
    regex_t *expression = filter ? compile(filter) : NULL;
    size_t length = 0;

    if (!all || !kept)
        die("memory");
    while ((line = strsep(&rest, "\n")) != NULL) {
        if (is_noise(line) || (expression && regexec(expression, line, 0, NULL, 0) == 0))
            continue;
        length += (size_t)sprintf(kept + length, "%s\n", line);
    }
    while (length > 1 && kept[length - 1] == '\n' && kept[length - 2] == '\n')
        kept[--length] = '\0';
    if (expression)
        regfree(expression);
    free(all);
    return kept;
}

/* Why the output is wrong, or NULL. */
static char *judge(const char *name, const char *directory, const char *output)
{
    char *path = print("%s/output-filter", directory);
    char *filter = read_file(path);
    char *text = filtered(output, filter);
    char *expected, *ok, *why = NULL;

    free(path);
    path = print("%s/expected-output", directory);
    expected = read_file(path);
    ok = print("OK: %s", name);
    if (expected) {
        if (!matches_all(text, expected))
            why = print("the output is not what TEST_RUN_OUTPUT says");
    }
    else if (strncmp(text, "BAD: ", 5) == 0 || strstr(text, "\nBAD: ")) {
        const char *bad = strncmp(text, "BAD: ", 5) == 0 ? text : strstr(text, "\nBAD: ") + 1;

        why = print("%.*s", (int)strcspn(bad, "\n"), bad);
    }
    else if (strncmp(text, ok, strlen(ok)) != 0 || strchr(text, '\n') != text + strlen(text) - 1) {
        why = print("the output is not '%s'", ok);
    }
    free(path);
    free(filter);
    free(text);
    free(expected);
    free(ok);
    return why;
}

static char *judge_build(const char *directory)
{
    char *expected_path = print("%s/expected-build", directory);
    char *output_path = print("%s/build-output", directory);
    char *expected = read_file(expected_path), *output = read_file(output_path), *why = NULL;

    if (expected && (!output || !matches_all(output, expected)))
        why = print("the compiler does not say what TEST_BUILD_OUTPUT says");
    free(expected_path);
    free(output_path);
    free(expected);
    free(output);
    return why;
}

/* --- running ---------------------------------------------------------------------------------- */

static void show(const char *output)
{
    for (int i = 0; i < LINES_SHOWN && *output; i++) {
        int length = (int)strcspn(output, "\n");

        printf("    %.*s\n", length > 400 ? 400 : length, output);
        output += length + (output[length] == '\n');
    }
}

/* Runs a program in its own process group and gives all that it and its children wrote. */
static char *run(const char *path, char *const arguments[], char *const environment[],
                 const char *directory, int *status)
{
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    sigset_t every_signal;
    int ends[2], error;
    char *output;
    pid_t child;
    bool late;

    sigfillset(&every_signal);
    if (pipe(ends) != 0)
        die("pipe");
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 2);
    posix_spawn_file_actions_addchdir_np(&actions, directory);
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setpgroup(&attributes, 0);
    posix_spawnattr_setsigdefault(&attributes, &every_signal);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF |
                                              POSIX_SPAWN_CLOEXEC_DEFAULT);
    error = posix_spawn(&child, path, &actions, &attributes, arguments, environment);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(ends[1]);
    *status = -1;
    if (error != 0) {
        close(ends[0]);
        return print("%s: %s\n", path, strerror(error));
    }
    output = read_all(ends[0], time(NULL) + TIME_LIMIT, &late);
    close(ends[0]);
    if (late)
        kill(-child, SIGKILL);
    while (waitpid(child, status, 0) < 0 && errno == EINTR)
        continue;
    kill(-child, SIGKILL);
    /* What it left behind is a child of process 1 now. */
    while (waitpid(-1, NULL, WNOHANG) > 0)
        continue;
    if (late)
        *status = -1;
    return output;
}

static char *how_it_ended(int status)
{
    if (status == -1)
        return print("not in %d seconds", TIME_LIMIT);
    if (WIFSIGNALED(status))
        return print("ended by signal %d", WTERMSIG(status));
    return print("exited with %d", WEXITSTATUS(status));
}

/* One line of the list that says run. NULL when the test passed. */
static char *run_test(const char *name, const char *configuration, char *settings)
{
    char *directory = print(BASE "/%s/%s.build", configuration, name);
    char *program = print("./%s.exe", name);
    char *const arguments[] = {program, NULL};
    char *environment[32] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin", "HOME=/", "TMPDIR=/tmp"};
    char *output, *why, *end, *setting;
    size_t count = 3;
    int status;

    if ((why = judge_build(directory)) != NULL)
        return why;
    while ((setting = strsep(&settings, " \t")) != NULL) {
        if (setting[0] != '\0' && count < sizeof(environment) / sizeof(environment[0]) - 1)
            environment[count++] = setting;
    }
    output = run(program, arguments, environment, directory, &status);
    end = how_it_ended(status);
    why = status == -1 ? strdup(end) : judge(name, directory, output);
    if (why) {
        printf("FAIL: %s (%s): %s; %s\n", name, configuration, why, end);
        show(output);
    }
    free(end);
    free(output);
    free(program);
    free(directory);
    return why;
}

/* --- the whole suite -------------------------------------------------------------------------- */

static struct {
    int tests, passed, ran, listed, left_out, wrong;
} total;

/* What the lines of one test came to. */
struct outcome {
    char *name;
    int passed, failed;
    bool left_out; /* the list says not to run it */
    char *skipped; /* why one configuration does not have it */
};

/* What /objc4/known says of the test, "fails" or "not-run" with the reason after it, or NULL. */
static const char *known_line(const char *known, const char *name)
{
    size_t length = strlen(name);

    for (const char *line = known; line && *line; line = strchr(line, '\n')) {
        line += *line == '\n';
        if (strncmp(line, name, length) == 0 && line[length] == '\t')
            return line + length + 1;
    }
    return NULL;
}

static void finish_test(const struct outcome *test, const char *known)
{
    const char *wrong = NULL;

    if (!test->name)
        return;
    total.tests++;
    if (test->left_out) {
        total.left_out++;
        if (test->failed)
            wrong = "is on the list as not run, and does not build";
    }
    else if (known_line(known, test->name)) {
        total.listed++;
        if (test->passed && !test->failed)
            wrong = "is on the list of known failures and passes";
    }
    else if (test->failed) {
        wrong = "fails and is not on the list of known failures";
    }
    else if (!test->passed) {
        wrong = test->skipped;
    }
    if (wrong) {
        total.wrong++;
        printf("objc4: %s: %s\n", test->name, wrong);
    }
}

static void run_suite(void)
{
    char *list = read_file(BASE "/list"), *known = read_file(BASE "/known"), *line;
    struct outcome test = {0};
    int listed = 0;

    if (!list || !known)
        die(BASE);
    while ((line = strsep(&list, "\n")) != NULL) {
        char *kind = strsep(&line, "\t"), *name = strsep(&line, "\t");
        char *configuration = strsep(&line, "\t"), *why = line;
        time_t start = time(NULL);

        if (!configuration)
            continue;
        if (!test.name || strcmp(test.name, name) != 0) {
            finish_test(&test, known);
            const char *line_of_it = known_line(known, name);

            test = (struct outcome){.name = name};
            test.left_out = line_of_it && strncmp(line_of_it, "not-run\t", 8) == 0;
            if (test.left_out)
                printf("objc4: %s: %.*s\n", name, (int)strcspn(line_of_it, "\n"), line_of_it);
        }
        if (strcmp(kind, "skip") == 0) {
            test.skipped = why;
            continue;
        }
        if (test.left_out && strcmp(kind, "fail") != 0)
            continue;
        total.ran++;
        if (strcmp(kind, "fail") == 0) {
            printf("FAIL: %s (%s): %s\n", name, configuration, why);
        }
        else if (strcmp(kind, "run") == 0) {
            why = run_test(name, configuration, line);
        }
        else {
            why = NULL;
        }
        if (why) {
            test.failed++;
            continue;
        }
        test.passed++;
        total.passed++;
        printf("PASS: %s (%s) %ld s\n", name, configuration, (long)(time(NULL) - start));
    }
    finish_test(&test, known);
    for (const char *at = known; (at = strchr(at, '\n')) != NULL; at++)
        listed++;
    if (listed != total.listed + total.left_out) {
        printf("objc4: the list names a test that does not exist\n");
        total.wrong++;
    }
    printf("objc4: %d tests, %d of %d runs passed, %d known failures, %d not run, "
           "%d not as expected\n",
           total.tests, total.passed, total.ran, total.listed, total.left_out, total.wrong);
}

int main(void)
{
    char *const mount[] = {"mount_tmpfs", "/private/tmp", NULL};
    char *const environment[] = {NULL};
    char *output;
    int status;

    for (int file = 0; file <= 2; file++)
        close(file);
    if (open("/dev/console", O_RDWR) != 0 || dup(0) != 1 || dup(0) != 2)
        return 43;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("objc4: begin\n");
    output = run("/sbin/mount_tmpfs", mount, environment, "/", &status);
    if (status != 0)
        printf("objc4: mount_tmpfs: %s\n", output);
    free(output);
    run_suite();
    fflush(stdout);
    return total.wrong == 0 ? 42 : 44;
}
