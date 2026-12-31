/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A test program that includes this file tells where it crashed: the address and the callers of
 * the faulting instruction, each with its image and the nearest exported name. The signal then ends
 * the program as it would have. The images have no crash reporter.
 */

#ifndef CRASH_H
#define CRASH_H

#include <dlfcn.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ucontext.h>

#define CRASH_FRAMES 24

static void crash_frame(uintptr_t address)
{
    Dl_info image;

    if (dladdr((const void *)address, &image) == 0) {
        fprintf(stderr, "  0x%lx\n", address);
        return;
    }
    fprintf(stderr, "  %s + 0x%lx (%s + 0x%lx)\n", image.dli_fname,
            address - (uintptr_t)image.dli_fbase, image.dli_sname != NULL ? image.dli_sname : "?",
            address - (uintptr_t)image.dli_saddr);
}

static void crash_report(int number, siginfo_t *info, void *context)
{
    const ucontext_t *state = context;
#if defined(__x86_64__)
    uintptr_t pc = state->uc_mcontext->__ss.__rip;
    uintptr_t frame = state->uc_mcontext->__ss.__rbp;
#else
    uintptr_t pc = state->uc_mcontext->__ss.__pc;
    uintptr_t frame = state->uc_mcontext->__ss.__fp;
#endif

    signal(number, SIG_DFL);
    fprintf(stderr, "%s: signal %d at address %p\n", getprogname(), number, info->si_addr);
    crash_frame(pc);
    /* Who called a function that has no frame of its own, such as objc_msgSend. */
#if defined(__arm64__)
    crash_frame(state->uc_mcontext->__ss.__lr);
#else
    uintptr_t const *const top = (uintptr_t const *)state->uc_mcontext->__ss.__rsp;
    Dl_info image;

    if ((uintptr_t)top % 8 == 0 && (uintptr_t)top < frame &&
        dladdr((const void *)*top, &image) != 0)
        crash_frame(*top);
#endif
    for (int i = 0; i < CRASH_FRAMES && frame != 0 && frame % 16 == 0; i++) {
        const uintptr_t *link = (const uintptr_t *)frame;

        if (link[1] == 0)
            break;
        crash_frame(link[1]);
        if (link[0] <= frame)
            break;
        frame = link[0];
    }
    raise(number);
}

/* On a stack of its own, so that it can also report a stack that overflowed. */
__attribute__((constructor)) static void report_crashes(void)
{
    static char stack[64 * 1024];
    static const int numbers[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE, SIGABRT};
    const stack_t own = {.ss_sp = stack, .ss_size = sizeof(stack)};
    struct sigaction action = {.sa_sigaction = crash_report, .sa_flags = SA_SIGINFO | SA_ONSTACK};

    sigaltstack(&own, NULL);
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++)
        sigaction(numbers[i], &action, NULL);
}

#endif
