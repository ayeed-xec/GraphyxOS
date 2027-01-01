/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the root with programs that others built (ADR-1091). Each case of /cases starts
 * one of them with an input and compares all it writes, and its exit status, with what is
 * expected. A case is the files NAME.run, a line an argument, and if they are there NAME.in, its
 * standard input, NAME.out and NAME.status.
 *
 * The bottles name their own libraries below "@@HOMEBREW_PREFIX@@", which Homebrew replaces when
 * it installs them. Here that is a directory of the volume: dyld takes a path that does not begin
 * with a slash from the working directory, which is the root, so no byte of a program changes.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MAX_CASES = 64, MAX_ARGUMENTS = 16, MAX_OUTPUT = 1 << 20, LIMIT_MS = 120000 };

struct text {
    char *bytes;
    size_t length;
};

static int open_console(void)
{
    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    return open("/dev/console", O_RDWR | O_NOCTTY) == 0 && dup(0) == 1 && dup(0) == 2;
}

/* The file /cases/NAME.SUFFIX with a 0 after it. bytes is NULL when there is none. */
static struct text contents(const char *name, const char *suffix)
{
    struct text text = {NULL, 0};
    struct stat status;
    char path[256];

    snprintf(path, sizeof(path), "/cases/%s.%s", name, suffix);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return text;
    if (fstat(fd, &status) == 0 && (text.bytes = malloc((size_t)status.st_size + 1)) != NULL) {
        while (text.length < (size_t)status.st_size) {
            ssize_t got = read(fd, text.bytes + text.length, (size_t)status.st_size - text.length);
            if (got <= 0)
                break;
            text.length += (size_t)got;
        }
        text.bytes[text.length] = '\0';
    }
    close(fd);
    return text;
}

/* What the program wrote, a line of it at a time and with every other byte than text as \xNN. */
static void show(const char *name, const char *what, struct text text)
{
    size_t shown = text.length < 2000 ? text.length : 2000;

    printf("programs: %s: %s, %zu bytes:", name, what, text.length);
    for (size_t i = 0; i < shown; i++) {
        unsigned char c = (unsigned char)text.bytes[i];
        if (i == 0 || text.bytes[i - 1] == '\n')
            printf("\nprograms: %s: | ", name);
        if (c >= ' ' && c < 0x7f)
            putchar(c);
        else if (c != '\n')
            printf("\\x%02x", c);
    }
    printf("\n");
}

/* Feeds `input` to the program and reads all it writes, both at once, so that neither side can
 * wait for the other. Returns 0 when it took longer than LIMIT_MS. */
static int exchange(int to, int from, struct text input, struct text *output)
{
    size_t sent = 0;
    int waited = 0;

    fcntl(to, F_SETFL, O_NONBLOCK);
    if (input.length == 0) {
        close(to);
        to = -1;
    }
    for (;;) {
        struct pollfd fds[2] = {{.fd = from, .events = POLLIN}, {.fd = to, .events = POLLOUT}};
        int ready = poll(fds, to < 0 ? 1 : 2, 1000);

        if (ready == 0 && (waited += 1000) >= LIMIT_MS) {
            if (to >= 0)
                close(to);
            return 0;
        }
        if (to >= 0 && fds[1].revents != 0) {
            ssize_t put = write(to, input.bytes + sent, input.length - sent);
            if (put > 0)
                sent += (size_t)put;
            if ((put < 0 && errno != EAGAIN) || sent == input.length) {
                close(to);
                to = -1;
            }
        }
        if (fds[0].revents != 0) {
            char rest[512];
            int full = output->length == MAX_OUTPUT;
            ssize_t got =
                full ? read(from, rest, sizeof(rest))
                     : read(from, output->bytes + output->length, MAX_OUTPUT - output->length);
            if (got <= 0) {
                if (to >= 0)
                    close(to);
                return 1;
            }
            if (!full)
                output->length += (size_t)got;
        }
    }
}

/* Returns whether the case passed. */
static int run(const char *name)
{
    char *arguments[MAX_ARGUMENTS + 1] = {NULL};
    char *const environment[] = {"PATH=/usr/bin:/bin", "HOME=/", NULL};
    struct text line = contents(name, "run"), input = contents(name, "in");
    struct text wanted = contents(name, "out"), number = contents(name, "status");
    struct text output = {malloc(MAX_OUTPUT), 0};
    int in[2], out[2], status = 0, count = 0;
    int expected = number.bytes != NULL ? atoi(number.bytes) : 0;
    char *next = line.bytes;

    for (char *word; next != NULL && count < MAX_ARGUMENTS && (word = strsep(&next, "\n")) != NULL;)
        if (*word != '\0')
            arguments[count++] = word;
    if (count == 0 || output.bytes == NULL || pipe(in) != 0 || pipe(out) != 0) {
        printf("programs: %s: cannot start: %s\n", name, strerror(errno));
        return 0;
    }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        for (int fd = 3; fd < 16; fd++)
            close(fd);
        signal(SIGPIPE, SIG_DFL);
        execve(arguments[0], arguments, environment);
        dprintf(2, "execve %s: %s\n", arguments[0], strerror(errno));
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    int ended = child > 0 && exchange(in[1], out[0], input, &output);
    close(out[0]);
    if (child > 0 && !ended)
        kill(child, SIGKILL);
    if (child < 0 || waitpid(child, &status, 0) != child) {
        printf("programs: %s: %s\n", name, strerror(errno));
        return 0;
    }

    int same = output.length == wanted.length &&
               (output.length == 0 || memcmp(output.bytes, wanted.bytes, output.length) == 0);
    int passed = ended && same && WIFEXITED(status) && WEXITSTATUS(status) == expected;
    if (!ended)
        printf("programs: %s: still ran after %d s without output\n", name, LIMIT_MS / 1000);
    else if (WIFSIGNALED(status))
        printf("programs: %s: ended by signal %d\n", name, WTERMSIG(status));
    else if (!passed)
        printf("programs: %s: exit status %d, expected %d\n", name, WEXITSTATUS(status), expected);
    if (!same) {
        show(name, "expected", wanted);
        show(name, "written", output);
    }
    printf("programs: %s %s\n", name, passed ? "passed" : "FAILED");
    free(line.bytes);
    free(input.bytes);
    free(wanted.bytes);
    free(number.bytes);
    free(output.bytes);
    return passed;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(void)
{
    char *names[MAX_CASES];
    int count = 0, passed = 0;

    if (!open_console())
        return 43;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    DIR *cases = opendir("/cases");
    for (struct dirent *entry; cases != NULL && (entry = readdir(cases)) != NULL;) {
        char *dot = strrchr(entry->d_name, '.');
        if (dot == NULL || strcmp(dot, ".run") != 0)
            continue;
        if (count == MAX_CASES) {
            printf("programs: more than %d cases\n", MAX_CASES);
            return 44;
        }
        names[count++] = strndup(entry->d_name, (size_t)(dot - entry->d_name));
    }
    qsort(names, (size_t)count, sizeof(names[0]), by_name);
    printf("programs: begin, %d cases\n", count);
    for (int i = 0; i < count; i++)
        passed += run(names[i]);
    printf("programs: %d of %d cases passed\n", passed, count);
    fflush(stdout);
    return count > 0 && passed == count ? 42 : 44;
}
