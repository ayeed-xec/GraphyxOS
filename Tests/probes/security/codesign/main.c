// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What macOS shows of code signing from inside a process: the flags of a program
// of the system and of this one, what reaches a system program of the dyld
// variables, who gets a task port, what a process may do to its own validity, and
// what MAP_JIT answers without the entitlement.
// Spec: Docs/design/CODESIGN-ENFORCEMENT.md.

#include <fcntl.h>
#include <mach/mach.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/types.h>

#include "../../probe.h"

#define CS_OPS_STATUS 0
#define CS_OPS_MARKINVALID 1
#define CS_VALID 0x1u

int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
extern char **environ;

static pid_t spawn_sleep(void)
{
    char *argv[] = {"/bin/sleep", "30", NULL};
    pid_t pid = 0;

    must(posix_spawn(&pid, argv[0], NULL, NULL, argv, environ) == 0, "posix_spawn");
    return pid;
}

static void flags_of(const char *check, pid_t pid)
{
    uint32_t flags = 0;
    int ret = csops(pid, CS_OPS_STATUS, &flags, sizeof(flags));

    if (ret != 0)
        probe_ret(check, ret, errno);
    else
        probe_note(check, "flags=0x%08x", flags);
}

// Whether a program of the system still sees DYLD_INSERT_LIBRARIES in its environment.
static void variables(void)
{
    char *argv[] = {"/usr/bin/env", NULL};
    char *envp[] = {"DYLD_INSERT_LIBRARIES=/nonexistent.dylib", "PROBE_MARK=1", NULL};
    char text[4096];
    int fds[2];
    posix_spawn_file_actions_t actions;
    pid_t pid = 0;
    ssize_t length, total = 0;
    int status = 0;

    must(pipe(fds) == 0, "pipe");
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    must(posix_spawn(&pid, argv[0], &actions, NULL, argv, envp) == 0, "posix_spawn");
    close(fds[1]);
    while ((length = read(fds[0], text + total, sizeof(text) - 1 - (size_t)total)) > 0)
        total += length;
    text[total] = '\0';
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    probe_note("system-program-variables", "status=0x%x mark=%d insert=%d", status,
               strstr(text, "PROBE_MARK=1") != NULL, strstr(text, "DYLD_INSERT_LIBRARIES") != NULL);
}

static void task_port(pid_t pid)
{
    mach_port_t task = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), pid, &task);

    probe_note("task-for-pid-system-program", "kr=%d uid=%d", kr, (int)getuid());
}

// A child clears its own validity: whether it lives, and what its flags say after.
static void invalidate(void)
{
    int status = 0;
    pid_t pid = fork();

    must(pid >= 0, "fork");
    if (pid == 0) {
        uint32_t flags = 0;
        int ret = csops(getpid(), CS_OPS_MARKINVALID, NULL, 0);

        (void)csops(getpid(), CS_OPS_STATUS, &flags, sizeof(flags));
        _exit(ret != 0 ? 3 : (flags & CS_VALID) != 0 ? 4 : 0);
    }
    must(waitpid(pid, &status, 0) == pid, "waitpid");
    probe_note("mark-invalid", "status=0x%x signal=%d", status, signal_of(status));
}

static void jit(void)
{
    void *page = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);

    probe_ret("map-jit", page == MAP_FAILED ? -1 : 0, errno);
}

int main(int argc, char **argv)
{
    pid_t pid;

    probe_enter(argc, argv);
    flags_of("self-flags", getpid());
    flags_of("launchd-flags", 1);
    pid = spawn_sleep();
    flags_of("system-program-flags", pid);
    task_port(pid);
    kill(pid, SIGKILL);
    (void)waitpid(pid, NULL, 0);
    variables();
    invalidate();
    jit();
    return 0;
}
