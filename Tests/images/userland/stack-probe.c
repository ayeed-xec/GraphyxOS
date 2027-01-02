/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The stack probe that Apple's clang calls before it makes a large frame, with the size in x9 or
 * rax. Our clang makes no such call, so probe() makes it, for each of the three names.
 */

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

/* Calls name(frame) as a function's first instructions do. Returns 0 if the size and the
 * registers that the probe works with are as they were. */
typedef uintptr_t probe_t(uintptr_t frame);

#if defined(__arm64__)
#define PROBE(function, name)                                                                      \
    extern probe_t function;                                                                       \
    __asm__(".text\n.p2align 2\n_" #function ":\n"                                                 \
            "stp x29, x30, [sp, #-16]!\n"                                                          \
            "mov x29, sp\n"                                                                        \
            "mov x9, x0\n"                                                                         \
            "mov x10, #0x1010\n"                                                                   \
            "mov x11, #0x1111\n"                                                                   \
            "bl " name "\n"                                                                        \
            "eor x0, x0, x9\n"                                                                     \
            "mov x12, #0x1010\n"                                                                   \
            "eor x10, x10, x12\n"                                                                  \
            "mov x12, #0x1111\n"                                                                   \
            "eor x11, x11, x12\n"                                                                  \
            "orr x0, x0, x10\n"                                                                    \
            "orr x0, x0, x11\n"                                                                    \
            "ldp x29, x30, [sp], #16\n"                                                            \
            "ret\n")
#else
#define PROBE(function, name)                                                                      \
    extern probe_t function;                                                                       \
    __asm__(".text\n.p2align 4\n_" #function ":\n"                                                 \
            "pushq %rbp\n"                                                                         \
            "movq %rsp, %rbp\n"                                                                    \
            "movq %rdi, %rax\n"                                                                    \
            "movq $0x1111, %rcx\n"                                                                 \
            "callq " name "\n"                                                                     \
            "xorq %rdi, %rax\n"                                                                    \
            "xorq $0x1111, %rcx\n"                                                                 \
            "orq %rcx, %rax\n"                                                                     \
            "popq %rbp\n"                                                                          \
            "retq\n")
#endif

PROBE(probe_three, "___chkstk_darwin");
PROBE(probe_four, "____chkstk_darwin");
PROBE(probe_thread, "_thread_chkstk_darwin");

static probe_t *const probes[] = {probe_three, probe_four, probe_thread};

#define STACK ((size_t)256 * 1024)

static int report;

/* What the kernel said of the fault, for the parent. */
static void on_fault(int number, siginfo_t *info, void *context)
{
    const uintptr_t address = (uintptr_t)info->si_addr;

    (void)number;
    (void)context;
    _exit(write(report, &address, sizeof(address)) == sizeof(address) ? 0 : 2);
}

struct attempt {
    probe_t *probe;
    uintptr_t frame;
};

static void *attempt(void *argument)
{
    static char alternate[64 * 1024];
    const struct attempt *what = argument;
    const stack_t other = {.ss_sp = alternate, .ss_size = sizeof(alternate)};
    const pthread_t self = pthread_self();
    const uintptr_t bottom =
        (uintptr_t)pthread_get_stackaddr_np(self) - pthread_get_stacksize_np(self);

    if (sigaltstack(&other, NULL) != 0 || write(report, &bottom, sizeof(bottom)) != sizeof(bottom))
        _exit(3);
    (void)what->probe(what->frame);
    _exit(4);
}

/* In a child, a thread with a small stack asks for the frame. Returns how the child ended: 0 if
 * the probe faulted, 4 if it came back. */
static int small_stack(probe_t *probe, uintptr_t frame, uintptr_t *bottom, uintptr_t *fault)
{
    struct attempt what = {.probe = probe, .frame = frame};
    int ends[2];
    int status = 0;
    pid_t child;

    *bottom = *fault = 0;
    if (pipe(ends) != 0)
        return -1;
    fflush(stdout);
    child = fork();
    if (child == 0) {
        struct sigaction action = {.sa_flags = SA_SIGINFO | SA_ONSTACK};
        pthread_attr_t attributes;
        pthread_t thread;

        report = ends[1];
        action.sa_sigaction = on_fault;
        if (sigaction(SIGSEGV, &action, NULL) != 0 || sigaction(SIGBUS, &action, NULL) != 0 ||
            pthread_attr_init(&attributes) != 0 ||
            pthread_attr_setstacksize(&attributes, STACK) != 0 ||
            pthread_create(&thread, &attributes, attempt, &what) != 0)
            _exit(5);
        pthread_join(thread, NULL);
        _exit(6);
    }
    close(ends[1]);
    if (read(ends[0], bottom, sizeof(*bottom)) == sizeof(*bottom))
        (void)read(ends[0], fault, sizeof(*fault));
    close(ends[0]);
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

int main(void)
{
    const uintptr_t page = (uintptr_t)getpagesize();

    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        uintptr_t bottom, fault;

        CHECK(probes[i](page) == 0);
        CHECK(probes[i](1024 * 1024) == 0);
        CHECK(small_stack(probes[i], STACK / 2, &bottom, &fault) == 4);
        /* One page more than the stack has, and so much more that only the probe can know: the
         * frame's end is far below the guard page, and nothing there may be touched. */
        CHECK(small_stack(probes[i], STACK + page, &bottom, &fault) == 0);
        CHECK(fault < bottom && fault >= bottom - page);
        CHECK(small_stack(probes[i], STACK * 16, &bottom, &fault) == 0);
        CHECK(fault < bottom && fault >= bottom - page);
    }
    return finish("stack-probe");
}
