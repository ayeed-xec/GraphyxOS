// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which exit status a parent sees for each value a child passes to exit, through
// libc and through a raw trap. Spec: Docs/spec/syscall/exit.md.

#include <sys/wait.h>

#include "../../probe.h"

enum { SYS_exit_ = 1 };

static void observe(const char *check, int raw, long value)
{
    pid_t pid = fork();
    must(pid >= 0, "fork");
    if (pid == 0) {
        if (raw) {
            unix_trap(SYS_exit_, value, 0, 0, 0);
            probe_note(check, "trap-returned=1");
        }
        else
            _exit((int)value);
        _exit(200);
    }
    int status;
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    if (WIFEXITED(status))
        probe_note(check, "status=0x%x exited=1 code=%d", status, WEXITSTATUS(status));
    else
        probe_note(check, "status=0x%x exited=0", status);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    observe("libc-0", 0, 0);
    observe("libc-42", 0, 42);
    observe("libc-255", 0, 255);
    observe("libc-256", 0, 256);
    observe("libc-minus-1", 0, -1);
    observe("trap-0", 1, 0);
    observe("trap-42", 1, 42);
    observe("trap-0x1234", 1, 0x1234);
    observe("trap-minus-1", 1, -1);
    return 0;
}
