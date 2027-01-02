// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by every probe. A probe prints one line per check, "<check> key=value ...",
// and the spec cites the line as <group>/<probe>:<check>. Probes record what macOS
// does; they do not judge it, so a probe exits 0 whenever it could ask every question
// and 1 only when its own set-up failed.

#ifndef PROBE_H
#define PROBE_H

#if !defined(__APPLE__)
#error "probes observe macOS; build them with xcrun clang on a Mac"
#endif

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static inline void leave_on_signal(int number)
{
    _exit(100 + number);
}

static inline void quiet_signals(void)
{
    static int const signals[] = {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE, SIGSYS};

    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        signal(signals[i], leave_on_signal);
}

static inline int signal_of(int status)
{
    if (WIFSIGNALED(status))
        return WTERMSIG(status);
    return WEXITSTATUS(status) > 100 ? WEXITSTATUS(status) - 100 : 0;
}

static inline const char *probe_errno_name(int e)
{
#define PROBE_ERRNO(name)                                                                          \
    case name:                                                                                     \
        return #name
    switch (e) {
        PROBE_ERRNO(EPERM);
        PROBE_ERRNO(ENOENT);
        PROBE_ERRNO(EIO);
        PROBE_ERRNO(EBADF);
        PROBE_ERRNO(ENOMEM);
        PROBE_ERRNO(EACCES);
        PROBE_ERRNO(EFAULT);
        PROBE_ERRNO(EBUSY);
        PROBE_ERRNO(EEXIST);
        PROBE_ERRNO(EXDEV);
        PROBE_ERRNO(ENODEV);
        PROBE_ERRNO(ENOTDIR);
        PROBE_ERRNO(EISDIR);
        PROBE_ERRNO(EINVAL);
        PROBE_ERRNO(ENXIO);
        PROBE_ERRNO(ESPIPE);
        PROBE_ERRNO(ENOSPC);
        PROBE_ERRNO(EROFS);
        PROBE_ERRNO(ENAMETOOLONG);
        PROBE_ERRNO(ENOTEMPTY);
        PROBE_ERRNO(ENOSYS);
        PROBE_ERRNO(EOVERFLOW);
    default:
        return "other";
    }
#undef PROBE_ERRNO
}

// probe_ret prints the result of one call: ret=<value> and, when the call failed,
// errno=<name>(<number>).
static inline void probe_ret(const char *check, long ret, int err)
{
    if (ret == -1)
        printf("%s ret=-1 errno=%s(%d)\n", check, probe_errno_name(err), err);
    else
        printf("%s ret=%ld\n", check, ret);
    fflush(stdout);
}

// CHECK evaluates a call that returns -1 and sets errno on failure, and prints it.
#define CHECK(check, call)                                                                         \
    do {                                                                                           \
        errno = 0;                                                                                 \
        long ret_ = (long)(call);                                                                  \
        probe_ret((check), ret_, errno);                                                           \
    } while (0)

// probe_note prints any other observation as "<check> <text>". Newlines and carriage
// returns inside the text are escaped so a description stays on one line.
__attribute__((format(printf, 2, 3))) static inline void probe_note(const char *check,
                                                                    const char *fmt, ...)
{
    va_list ap;
    va_list copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int length = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (length < 0) {
        va_end(ap);
        printf("%s format-error\n", check);
        fflush(stdout);
        return;
    }
    char *text = malloc((size_t)length + 1);
    if (!text) {
        va_end(ap);
        printf("%s format-error reason=malloc\n", check);
        fflush(stdout);
        return;
    }
    vsnprintf(text, (size_t)length + 1, fmt, ap);
    va_end(ap);
    printf("%s ", check);
    for (const char *p = text; *p; p++) {
        if (*p == '\n')
            fputs("\\n", stdout);
        else if (*p == '\r')
            fputs("\\r", stdout);
        else
            putchar(*p);
    }
    putchar('\n');
    free(text);
    fflush(stdout);
}

// must stops the probe when its own set-up fails: a probe that cannot ask its
// question has nothing to report, and the runner records the exit status.
static inline void must(int ok, const char *what)
{
    if (!ok) {
        printf("setup-failed %s errno=%s(%d)\n", what, probe_errno_name(errno), errno);
        exit(1);
    }
}

// probe_enter moves into the empty directory the runner made for this run, so
// every file a probe creates stays there. The alarm ends a probe that blocks, and
// the runner records the signal, rather than leaving the run hung.
static inline void probe_enter(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <empty work directory>\n", argv[0]);
        exit(2);
    }
    must(chdir(argv[1]) == 0, "chdir work directory");
    alarm(30);
}

// A BSD system call made directly, without libsystem_kernel, as the freestanding
// T0 program makes it (SYSTEM-DESIGN 5.2). carry is the processor's carry flag
// after the trap: XNU sets it on failure and puts the errno value in the return
// register.
struct trap_result {
    long value;
    long second;
    int carry;
};

static inline struct trap_result unix_trap(long number, long a0, long a1, long a2, long a3)
{
    struct trap_result r;
    // The kernel promises only the result registers back, so every register the
    // calling convention lets a call change is declared changed.
#if defined(__x86_64__)
    // The class lives in bits 24-31; class 2 is BSD. The fourth argument goes in
    // r10 because the syscall instruction overwrites rcx.
    long rax = 0x2000000L | number;
    register long rdi __asm__("rdi") = a0;
    register long rsi __asm__("rsi") = a1;
    register long rdx __asm__("rdx") = a2;
    register long r10 __asm__("r10") = a3;
    unsigned char carry;
    __asm__ volatile("syscall\n\tsetc %1"
                     : "+a"(rax), "=qm"(carry), "+r"(rdi), "+r"(rsi), "+r"(rdx), "+r"(r10)
                     :
                     : "rcx", "r8", "r9", "r11", "memory", "cc");
    r.value = rax;
    r.second = rdx;
    r.carry = carry;
#elif defined(__aarch64__)
    register long x16 __asm__("x16") = number;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    long carry;
    __asm__ volatile("svc #0x80\n\tcset %5, cs"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x16), "=r"(carry)
                     :
                     : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                       "x17", "memory", "cc");
    r.value = x0;
    r.second = x1;
    r.carry = (int)carry;
#else
#error "unix_trap: no trap sequence for this architecture"
#endif
    return r;
}

static inline void probe_trap(const char *check, struct trap_result r)
{
    printf("%s carry=%d value=%ld second=%ld\n", check, r.carry, r.value, r.second);
    fflush(stdout);
}

#endif
