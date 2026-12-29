// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/failure: what the server does with a window when the program that owns it
// exits, crashes, is killed, becomes another program or stops answering. A child of this
// probe owns the window; the parent asks the server about that one window number.

#include "../ws.h"

#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

extern char **environ;

static int child(const char *mode, int out)
{
    alarm(40);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyAccessory);
        NSWindow *w = ws_window(NSMakeRect(300, 300, 300, 200),
                                NSWindowStyleMaskTitled | NSWindowStyleMaskClosable);
        [w orderFront:nil];
        CGWindowID number = (CGWindowID)w.windowNumber;
        ws_until(3, ^BOOL {
          return ws_onscreen(ws_info(number));
        });
        must(write(out, &number, sizeof(number)) == sizeof(number), "tell the number");
        if (strcmp(mode, "exit") == 0)
            exit(0);
        if (strcmp(mode, "_exit") == 0)
            _exit(0);
        if (strcmp(mode, "abort") == 0)
            abort();
        if (strcmp(mode, "bad-access") == 0)
            *(volatile int *)16 = 1;
        if (strcmp(mode, "exec") == 0) {
            execl("/bin/sleep", "sleep", "3", (char *)NULL);
            _exit(9);
        }
        if (strcmp(mode, "busy") == 0) {
            sleep(8); // the main thread answers nothing
            [w setFrameOrigin:NSMakePoint(400, 300)];
            ws_spin(3);
            _exit(0);
        }
        if (strcmp(mode, "order-then-busy") == 0) {
            // A second change that never reaches the end of a run loop turn.
            [w setFrameOrigin:NSMakePoint(500, 300)];
            sleep(3);
            ws_spin(1);
            _exit(0);
        }
        ws_spin(30);
    }
    return 0;
}

static pid_t start(const char *self, char *work, const char *mode, CGWindowID *number)
{
    int up[2];
    must(pipe(up) == 0, "pipe");
    char fd[16];
    snprintf(fd, sizeof(fd), "%d", up[1]);
    char *args[] = {(char *)self, work, "child", (char *)mode, fd, NULL};
    pid_t pid = 0;
    must(posix_spawn(&pid, self, NULL, NULL, args, environ) == 0, "posix_spawn");
    close(up[1]);
    must(read(up[0], number, sizeof(*number)) == sizeof(*number), "child window number");
    close(up[0]);
    return pid;
}

// Milliseconds from now until the server no longer knows the window; -1 for never.
static double until_gone(CGWindowID number, double limit)
{
    double t = ws_now();
    while (ws_info(number) != nil) {
        if (ws_now() - t > limit)
            return -1;
        usleep(200);
    }
    return (ws_now() - t) * 1000;
}

static void death(const char *self, char *work, const char *mode, int kill_with)
{
    CGWindowID number = 0;
    pid_t pid = start(self, work, mode, &number);
    BOOL before = ws_info(number) != nil;
    if (kill_with != 0)
        kill(pid, kill_with);
    int status = 0;
    waitpid(pid, &status, 0);
    double gone = until_gone(number, 5);
    probe_note("death", "mode=%s seen-before=%d %s=%d gone-ms-after-reaped=%.1f", mode, before,
               WIFSIGNALED(status) ? "signal" : "exit",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), gone);
}

static void killed_often(const char *self, char *work)
{
    enum { RUNS = 20 };
    double v[RUNS];
    size_t n = 0;
    for (int i = 0; i < RUNS; i++) {
        CGWindowID number = 0;
        pid_t pid = start(self, work, "wait", &number);
        double t = ws_now();
        kill(pid, SIGKILL);
        if (until_gone(number, 5) >= 0)
            v[n++] = (ws_now() - t) * 1000;
        waitpid(pid, NULL, 0);
    }
    ws_stats("death", "kill-to-window-gone", v, n, "ms");
}

static void became_another(const char *self, char *work)
{
    CGWindowID number = 0;
    pid_t pid = start(self, work, "exec", &number);
    double gone = until_gone(number, 2.5);
    probe_note("exec", "gone-ms-after-seen=%.1f process-alive=%d", gone, kill(pid, 0) == 0);
    waitpid(pid, NULL, 0);
}

static void stopped(const char *self, char *work)
{
    CGWindowID number = 0;
    pid_t pid = start(self, work, "wait", &number);
    ws_report("stopped", "running", number);
    kill(pid, SIGSTOP);
    for (int second = 1; second <= 10; second++) {
        sleep(1);
        if (second == 1 || second == 5 || second == 10) {
            char step[32];
            snprintf(step, sizeof(step), "stopped-%ds", second);
            ws_report("stopped", step, number);
        }
    }
    // A stopped program can still be killed, and its window must then go.
    double t = ws_now();
    kill(pid, SIGKILL);
    double gone = until_gone(number, 5);
    probe_note("stopped", "step=killed-while-stopped gone=%d ms=%.1f", gone >= 0,
               (ws_now() - t) * 1000);
    waitpid(pid, NULL, 0);
}

static void busy(const char *self, char *work)
{
    CGWindowID number = 0;
    pid_t pid = start(self, work, "busy", &number);
    ws_report("busy", "at-once", number);
    sleep(6);
    ws_report("busy", "after-6s", number);
    sleep(3);
    ws_report("busy", "answering-again", number);
    waitpid(pid, NULL, 0);

    pid = start(self, work, "order-then-busy", &number);
    usleep(500000);
    ws_report("uncommitted", "moved-then-asleep-0.5s", number);
    sleep(3);
    ws_report("uncommitted", "loop-ran", number);
    waitpid(pid, NULL, 0);
}

int main(int argc, char **argv)
{
    if (argc == 5 && strcmp(argv[2], "child") == 0)
        return child(argv[3], atoi(argv[4]));
    probe_enter(argc, argv);
    alarm(180);
    @autoreleasepool {
        death(argv[0], argv[1], "exit", 0);
        death(argv[0], argv[1], "_exit", 0);
        death(argv[0], argv[1], "terminated", SIGTERM);
        death(argv[0], argv[1], "killed", SIGKILL);
        death(argv[0], argv[1], "abort", 0);
        death(argv[0], argv[1], "bad-access", 0);
        killed_often(argv[0], argv[1]);
        became_another(argv[0], argv[1]);
        stopped(argv[0], argv[1]);
        busy(argv[0], argv[1]);
    }
    return 0;
}
