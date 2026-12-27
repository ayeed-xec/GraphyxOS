/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Interactive /bin/sh on a pseudo-terminal, as a terminal program runs it: keys
 * are written to the master side and pass through the kernel's line discipline,
 * and the prompt and libedit's display come back from it. libedit edits only when
 * it displays on a terminal it is in the foreground of. TERM=xterm reads the
 * terminfo entries at /usr/share/terminfo and LC_CTYPE=C.UTF-8 selects wide
 * characters. sh's stdout is a pipe, so each edited line's result is checked byte
 * for byte; sh edits by default only when stdout is a tty too, so -E asks for it.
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
#include <util.h>

#include "check.h"

#define KEY_LEFT "\x1bOD"
#define KEY_UP "\x1bOA"
#define KEY_DELETE "\x1b[3~"
#define KEY_BACKSPACE "\x08"

#define E_ACUTE "\xc3\xa9" /* é */
#define A_GRAVE "\xc3\xa0" /* à */

static int out_fd = -1;
static int tty_fd = -1;
static char out_buf[1024];
static size_t out_len;
static char tty_buf[4096];
static size_t tty_len;
/* Whether each of the two has ended: poll reports the end at once and for ever,
 * so a wait that went on polling it would not wait. */
static int ended[2];

static void pump(int timeout_ms)
{
    struct pollfd fds[2] = {{ended[0] ? -1 : out_fd, POLLIN, 0},
                            {ended[1] ? -1 : tty_fd, POLLIN, 0}};

    if (poll(fds, 2, timeout_ms) <= 0)
        return;
    for (int i = 0; i < 2; i++) {
        char chunk[256];
        char *buf;
        size_t *len, room;
        ssize_t n;

        if (!(fds[i].revents & (POLLIN | POLLHUP)))
            continue;
        n = read(i == 0 ? out_fd : tty_fd, chunk, sizeof chunk);
        if (n <= 0) {
            ended[i] = 1;
            continue;
        }
        buf = i == 0 ? out_buf : tty_buf;
        len = i == 0 ? &out_len : &tty_len;
        room = (i == 0 ? sizeof out_buf : sizeof tty_buf) - 1 - *len;
        if ((size_t)n > room)
            n = (ssize_t)room;
        memcpy(buf + *len, chunk, (size_t)n);
        *len += (size_t)n;
    }
}

/* libedit puts the tty into one-character mode (no ICANON, no ECHO) while it
 * reads a line and restores it while the shell runs the command. It changes the
 * mode with TCSADRAIN, which waits until the terminal has taken the prompt, so
 * this has to read like a terminal while it waits. */
static int wait_raw(int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5) {
        struct termios t;

        if (tcgetattr(tty_fd, &t) == 0 && (t.c_lflag & (ICANON | ECHO)) == 0)
            return 1;
        pump(5);
    }
    return 0;
}

static int type(const char *bytes)
{
    size_t n = strlen(bytes);

    if (write(tty_fd, bytes, n) != (ssize_t)n) {
        printf("shell-edit: write: %s\n", strerror(errno));
        return 0;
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
    if (!wait_raw(30000)) {
        pump(20);
        printf("shell-edit: sh is not editing; the terminal shows: %.200s\n", tty_buf);
        return 0;
    }
    return type(keys) && expect_line(want, 5000);
}

static int tty_has(const char *needle, size_t n)
{
    if (tty_len < n)
        return 0;
    for (size_t i = 0; i + n <= tty_len; i++)
        if (memcmp(tty_buf + i, needle, n) == 0)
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
    tty_buf[tty_len] = '\0';
    printf("shell-edit: sh did not leave; the terminal shows: %s\n", tty_buf);
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return 0;
}

int main(void)
{
    struct winsize size = {24, 80, 0, 0};
    int out_pipe[2];
    pid_t child;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (pipe(out_pipe) != 0) {
        printf("shell-edit: pipe: %s\n", strerror(errno));
        return 1;
    }
    child = forkpty(&tty_fd, NULL, NULL, &size);
    if (child < 0) {
        printf("shell-edit: forkpty: %s\n", strerror(errno));
        return 1;
    }
    if (child == 0) {
        dup2(out_pipe[1], 1);
        close(out_pipe[0]);
        close(out_pipe[1]);
        setenv("TERM", "xterm", 1);
        setenv("LC_CTYPE", "C.UTF-8", 1);
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("HOME", "/", 1);
        execl("/bin/sh", "sh", "-i", "-E", (char *)NULL);
        _exit(127);
    }
    close(out_pipe[1]);
    out_fd = out_pipe[0];

    /* Type "echo ac", Left over the c, insert b: the line runs as echo abc. */
    CHECK(edit("echo ac" KEY_LEFT "b\r", "abc"));
    /* Type UTF-8, Left twice over o and é, insert à: echo xàéo. */
    CHECK(edit("echo x" E_ACUTE "o" KEY_LEFT KEY_LEFT A_GRAVE "\r", "x" A_GRAVE E_ACUTE "o"));
    pump(100);
    CHECK(tty_has(E_ACUTE, sizeof E_ACUTE - 1));
    /* Up recalls the multibyte line from history and runs it again. */
    CHECK(edit(KEY_UP "\r", "x" A_GRAVE E_ACUTE "o"));
    /* Type "echo aXb", Left twice to X, Delete it: echo ab. */
    CHECK(edit("echo aXb" KEY_LEFT KEY_LEFT KEY_DELETE "\r", "ab"));
    /* Backspace removes the whole UTF-8 é: echo t. */
    CHECK(edit("echo t" E_ACUTE KEY_BACKSPACE "\r", "t"));
    CHECK(type("exit\r"));
    CHECK(wait_exit(child, 30000));
    return finish("shell-edit");
}
