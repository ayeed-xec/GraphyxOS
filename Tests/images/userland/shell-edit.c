/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Interactive /bin/sh on the console tty, typed the way the serial console
 * delivers keys: every byte goes through TIOCSTI on fd 0, the tty init gave
 * over, which is the line discipline the kernel's serial keyboard feeds.
 * TERM=xterm reads the terminfo entries at /usr/share/terminfo and
 * LC_CTYPE=C.UTF-8 selects libedit's wide-character editing through the
 * built-in C.UTF-8 locale. sh's stdout is a pipe, so each edited line's result
 * is checked byte for byte.
 */

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

#define KEY_LEFT "\x1bOD"
#define KEY_UP "\x1bOA"
#define KEY_DELETE "\x1b[3~"
#define KEY_BACKSPACE "\x08"

#define E_ACUTE "\xc3\xa9" /* é */
#define A_GRAVE "\xc3\xa0" /* à */

static int out_fd = -1;
static int err_fd = -1;
static char out_buf[1024];
static size_t out_len;
static char err_buf[4096];
static size_t err_len;

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};

    nanosleep(&ts, NULL);
}

static void pump(int timeout_ms)
{
    struct pollfd fds[2] = {{out_fd, POLLIN, 0}, {err_fd, POLLIN, 0}};

    if (poll(fds, 2, timeout_ms) <= 0)
        return;
    for (int i = 0; i < 2; i++) {
        char chunk[256];
        char *buf;
        size_t *len, room;
        ssize_t n;

        if (!(fds[i].revents & (POLLIN | POLLHUP)))
            continue;
        n = read(i == 0 ? out_fd : err_fd, chunk, sizeof chunk);
        if (n <= 0)
            continue;
        buf = i == 0 ? out_buf : err_buf;
        len = i == 0 ? &out_len : &err_len;
        room = (i == 0 ? sizeof out_buf : sizeof err_buf) - 1 - *len;
        if ((size_t)n > room)
            n = (ssize_t)room;
        memcpy(buf + *len, chunk, (size_t)n);
        *len += (size_t)n;
    }
}

/* libedit puts the tty into one-character mode (no ICANON, no ECHO) while it
 * reads a line and restores it while the shell runs the command. */
static int wait_raw(int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        struct termios t;

        if (tcgetattr(0, &t) == 0 && (t.c_lflag & (ICANON | ECHO)) == 0)
            return 1;
        sleep_ms(5);
    }
    return 0;
}

static int type(const char *bytes)
{
    for (const unsigned char *p = (const unsigned char *)bytes; *p != '\0'; p++) {
        char c = (char)*p;

        if (ioctl(0, TIOCSTI, &c) != 0) {
            printf("shell-edit: TIOCSTI: %s\n", strerror(errno));
            return 0;
        }
        sleep_ms(2);
    }
    return 1;
}

static int expect_line(const char *want, int timeout_ms)
{
    for (int waited = 0;; waited += 20) {
        char *nl = NULL;

        pump(20);
        if (out_len > 0)
            nl = memchr(out_buf, '\n', out_len);
        if (nl != NULL) {
            size_t len = (size_t)(nl - out_buf);
            size_t drop = len + 1;
            int ok;

            if (len > 0 && out_buf[len - 1] == '\r')
                len--;
            ok = len == strlen(want) && memcmp(out_buf, want, len) == 0;
            if (!ok) {
                char seen[64];
                size_t show = len < sizeof seen - 1 ? len : sizeof seen - 1;

                memcpy(seen, out_buf, show);
                seen[show] = '\0';
                printf("shell-edit: wanted %s, sh wrote %s\n", want, seen);
            }
            memmove(out_buf, out_buf + drop, out_len - drop);
            out_len -= drop;
            return ok;
        }
        if (waited >= timeout_ms) {
            printf("shell-edit: sh wrote no line for %d ms\n", timeout_ms);
            return 0;
        }
    }
}

static int edit(const char *keys, const char *want)
{
    return wait_raw(5000) && type(keys) && expect_line(want, 5000);
}

static int err_has(const char *needle, size_t n)
{
    if (err_len < n)
        return 0;
    for (size_t i = 0; i + n <= err_len; i++)
        if (memcmp(err_buf + i, needle, n) == 0)
            return 1;
    return 0;
}

static int wait_exit(pid_t child, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        int status = 0;
        pid_t r = waitpid(child, &status, WNOHANG);

        if (r == child)
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (r < 0)
            return 0;
        pump(20);
    }
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return 0;
}

int main(void)
{
    int out_pipe[2], err_pipe[2];
    pid_t child;

    setvbuf(stdout, NULL, _IOLBF, 0);
    /* init hands over the console with no session; make it our controlling
     * terminal so TIOCSTI is allowed and sh has a tty to edit on. */
    if (setsid() < 0) {
        printf("shell-edit: setsid: %s\n", strerror(errno));
        return 1;
    }
    if (ioctl(0, TIOCSCTTY, 0) != 0) {
        printf("shell-edit: TIOCSCTTY: %s\n", strerror(errno));
        return 1;
    }
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0) {
        printf("shell-edit: pipe: %s\n", strerror(errno));
        return 1;
    }
    child = fork();
    if (child < 0) {
        printf("shell-edit: fork: %s\n", strerror(errno));
        return 1;
    }
    if (child == 0) {
        dup2(out_pipe[1], 1);
        dup2(err_pipe[1], 2);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        setenv("TERM", "xterm", 1);
        setenv("LC_CTYPE", "C.UTF-8", 1);
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("HOME", "/", 1);
        execl("/bin/sh", "sh", "-i", (char *)NULL);
        _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);
    out_fd = out_pipe[0];
    err_fd = err_pipe[0];

    /* Type "echo ac", Left over the c, insert b: the line runs as echo abc. */
    CHECK(edit("echo ac" KEY_LEFT "b\r", "abc"));
    /* Type UTF-8, Left twice over o and é, insert à: echo xàéo. */
    CHECK(edit("echo x" E_ACUTE "o" KEY_LEFT KEY_LEFT A_GRAVE "\r", "x" A_GRAVE E_ACUTE "o"));
    pump(100);
    CHECK(err_has(E_ACUTE, sizeof E_ACUTE - 1));
    /* Up recalls the multibyte line from history and runs it again. */
    CHECK(edit(KEY_UP "\r", "x" A_GRAVE E_ACUTE "o"));
    /* Type "echo aXb", Left twice to X, Delete it: echo ab. */
    CHECK(edit("echo aXb" KEY_LEFT KEY_LEFT KEY_DELETE "\r", "ab"));
    /* Backspace removes the whole UTF-8 é: echo t. */
    CHECK(edit("echo t" E_ACUTE KEY_BACKSPACE "\r", "t"));
    CHECK(type("exit\r"));
    CHECK(wait_exit(child, 5000));
    return finish("shell-edit");
}
