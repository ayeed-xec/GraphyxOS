/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* fork, exec, spawn, pipes and signals. */

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

extern char **environ;

static int at_fork[3];

static void before(void)
{
    at_fork[0]++;
}

static void in_parent(void)
{
    at_fork[1]++;
}

static void in_child(void)
{
    at_fork[2]++;
}

/* The status with which the child ends, or 128 and the signal that ended it. */
static int end_of(pid_t child)
{
    int status;

    if (child <= 0 || waitpid(child, &status, 0) != child)
        return -1;
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

/* What the program writes to its output. */
static int says(char *const *arguments, const char *wanted)
{
    char text[256];
    size_t length = 0;
    ssize_t n;
    int ends[2];
    posix_spawn_file_actions_t actions;
    pid_t child;
    int error;

    if (pipe(ends) != 0)
        return 0;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], 1);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);
    error = posix_spawn(&child, arguments[0], &actions, NULL, arguments, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    while (length < sizeof(text) - 1 &&
           (n = read(ends[0], text + length, sizeof(text) - 1 - length)) > 0)
        length += (size_t)n;
    text[length] = 0;
    close(ends[0]);
    return error == 0 && end_of(child) == 0 && strcmp(text, wanted) == 0;
}

/* A process that stops itself runs on each time its parent continues it, however soon
 * after the stop that is (ADR-203). The parent asks without a pause, to be early. */
static int continues(int times)
{
    time_t limit = time(NULL) + 30;
    pid_t child = fork();
    pid_t changed;
    int status;

    if (child == 0) {
        while (times-- > 0)
            kill(getpid(), SIGSTOP);
        _exit(0);
    }
    while ((changed = waitpid(child, &status, WUNTRACED | WNOHANG)) >= 0) {
        if (changed == child && !WIFSTOPPED(status))
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (changed == child) {
            kill(child, SIGCONT);
            limit = time(NULL) + 30;
        }
        else if (time(NULL) > limit) {
            printf("processes: a continued process does not run\n");
            kill(child, SIGKILL);
            waitpid(child, NULL, 0);
            return 0;
        }
    }
    return 0;
}

static volatile sig_atomic_t handled;

static void on_signal(int signal)
{
    (void)signal;
    handled = 1;
}

/* sigsuspend() sleeps on when a child stops whose parent does not want to hear of it, and
 * returns after the handler of a signal has run, with the mask it had (ADR-204). */
static int suspends(void)
{
    struct sigaction quiet = {.sa_handler = on_signal, .sa_flags = SA_NOCLDSTOP}, old_act;
    struct sigaction call = {.sa_handler = on_signal};
    sigset_t blocked, old_mask, mask;
    pid_t stops, calls;
    int early;

    sigemptyset(&blocked);
    sigaddset(&blocked, SIGCHLD);
    sigaddset(&blocked, SIGUSR1);
    sigprocmask(SIG_BLOCK, &blocked, &old_mask);
    sigaction(SIGCHLD, &quiet, &old_act);
    sigaction(SIGUSR1, &call, NULL);
    stops = fork();
    if (stops == 0) {
        usleep(100000);
        kill(getpid(), SIGSTOP);
        _exit(0);
    }
    calls = fork();
    if (calls == 0) {
        usleep(500000);
        kill(getppid(), SIGUSR1);
        for (;;)
            pause();
    }
    handled = 0;
    sigsuspend(&old_mask);
    early = !handled;
    sigprocmask(SIG_SETMASK, NULL, &mask);
    kill(stops, SIGKILL);
    kill(calls, SIGKILL);
    waitpid(stops, NULL, 0);
    waitpid(calls, NULL, 0);
    sigaction(SIGCHLD, &old_act, NULL);
    signal(SIGUSR1, SIG_DFL);
    sigprocmask(SIG_SETMASK, &old_mask, NULL);
    return !early && sigismember(&mask, SIGCHLD) && sigismember(&mask, SIGUSR1);
}

int main(int argc, char **argv)
{
    char *const hello[] = {"/bin/hello", "x", NULL};
    char *const missing[] = {"/bin/missing", NULL};
    pid_t child;

    if (argc == 2 && strcmp(argv[1], "again") == 0)
        return getenv("AGAIN") != NULL && strcmp(getenv("AGAIN"), "yes") == 0 ? 17 : 18;

    CHECK(getenv("HOME") != NULL && strcmp(getenv("HOME"), "/") == 0);
    CHECK(pthread_atfork(before, in_parent, in_child) == 0);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        /* malloc and stdio have to work here too. */
        char *text = malloc(100);

        snprintf(text, 100, "%d%d%d", at_fork[0], at_fork[1], at_fork[2]);
        _exit(strcmp(text, "101") == 0 && getppid() != getpid() ? 5 : 6);
    }
    CHECK(end_of(child) == 5);
    CHECK(at_fork[0] == 1 && at_fork[1] == 1 && at_fork[2] == 0);

    child = fork();
    if (child == 0) {
        setenv("AGAIN", "yes", 1);
        execl(argv[0], argv[0], "again", NULL);
        _exit(1);
    }
    CHECK(end_of(child) == 17);

    CHECK(says(hello, "hello: /bin/hello was started with 2 arguments\n"));
    CHECK(posix_spawn(&child, missing[0], NULL, NULL, missing, environ) == ENOENT);

    child = fork();
    if (child == 0) {
        for (;;)
            pause();
    }
    CHECK(kill(child, SIGTERM) == 0);
    CHECK(end_of(child) == 128 + SIGTERM);
    child = fork();
    if (child == 0)
        abort();
    CHECK(end_of(child) == 128 + SIGABRT);
    CHECK(continues(1000));
    CHECK(suspends());
    return finish("processes");
}
