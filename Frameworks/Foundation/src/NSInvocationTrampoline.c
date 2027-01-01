/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The arm64 entry points that call a method from an NSInvocation frame and receive messages
   no class implements (the forwarding handler). Frames follow NSMethodSignature's layout:
   x0-x7 at 0..56, the indirect result pointer x8 at 64, q0-q7 at 80..192, stack arguments
   from 224. */

#include <stddef.h>
#include <stdint.h>

#if defined(__arm64__)

__asm__(".text\n"
        ".p2align 2\n"

        /* __attribute__((visibility("hidden"))) void NSInvocationInvokeFrame(void *frame, void
           (*imp)(void), size_t stackBytes, void *retregs) Copies the stack arguments to the real
           stack, loads the registers from the frame, calls imp and stores the result registers at
           retregs (x0, x1, then q0-q3). */
        ".globl _NSInvocationInvokeFrame\n"
        ".private_extern _NSInvocationInvokeFrame\n"
        "_NSInvocationInvokeFrame:\n"
        "    .cfi_startproc\n"
        "    stp x29, x30, [sp, #-16]!\n"
        "    .cfi_def_cfa_offset 16\n"
        "    .cfi_offset 29, -16\n"
        "    .cfi_offset 30, -8\n"
        "    mov x29, sp\n"
        "    .cfi_def_cfa_register 29\n"
        "    stp x19, x20, [sp, #-16]!\n"
        "    .cfi_offset 19, -32\n"
        "    .cfi_offset 20, -24\n"
        "    stp x21, x22, [sp, #-16]!\n"
        "    .cfi_offset 21, -48\n"
        "    .cfi_offset 22, -40\n"
        "    mov x19, x0\n"
        "    mov x20, x1\n"
        "    mov x21, x2\n"
        "    mov x22, x3\n"
        "    add x21, x21, #15\n"
        "    bic x21, x21, #15\n"
        "    sub sp, sp, x21\n"
        "    cbz x21, 2f\n"
        "    add x3, x19, #224\n"
        "    mov x4, sp\n"
        "1:  ldp x5, x6, [x3], #16\n"
        "    stp x5, x6, [x4], #16\n"
        "    subs x21, x21, #16\n"
        "    b.ne 1b\n"
        "2:  ldp x0, x1, [x19, #0]\n"
        "    ldp x2, x3, [x19, #16]\n"
        "    ldp x4, x5, [x19, #32]\n"
        "    ldp x6, x7, [x19, #48]\n"
        "    ldr x8, [x19, #64]\n"
        "    ldp q0, q1, [x19, #80]\n"
        "    ldp q2, q3, [x19, #112]\n"
        "    ldp q4, q5, [x19, #144]\n"
        "    ldp q6, q7, [x19, #176]\n"
        "    blr x20\n"
        "    stp x0, x1, [x22, #0]\n"
        "    stp q0, q1, [x22, #16]\n"
        "    stp q2, q3, [x22, #48]\n"
        "    ldp x21, x22, [x29, #-32]\n"
        "    ldp x19, x20, [x29, #-16]\n"
        "    mov sp, x29\n"
        "    ldp x29, x30, [sp], #16\n"
        "    ret\n"
        "    .cfi_endproc\n"

        /* void NSFoundationForwardHandler(void)
           Reached with the arguments of a message no class implements. Saves the argument
           registers in a frame, calls NSFoundationForward(frame, stackArgs) and either jumps to
           the forwarding target's IMP it returns (arguments reloaded from the frame) or returns
           the result the forwardInvocation: call left in the frame. */
        ".globl _NSFoundationForwardHandler\n"
        ".private_extern _NSFoundationForwardHandler\n"
        "_NSFoundationForwardHandler:\n"
        "    .cfi_startproc\n"
        "    stp x29, x30, [sp, #-16]!\n"
        "    .cfi_def_cfa_offset 16\n"
        "    .cfi_offset 29, -16\n"
        "    .cfi_offset 30, -8\n"
        "    mov x29, sp\n"
        "    .cfi_def_cfa_register 29\n"
        "    sub sp, sp, #224\n"
        "    stp x0, x1, [sp, #0]\n"
        "    stp x2, x3, [sp, #16]\n"
        "    stp x4, x5, [sp, #32]\n"
        "    stp x6, x7, [sp, #48]\n"
        "    str x8, [sp, #64]\n"
        "    stp q0, q1, [sp, #80]\n"
        "    stp q2, q3, [sp, #112]\n"
        "    stp q4, q5, [sp, #144]\n"
        "    stp q6, q7, [sp, #176]\n"
        "    mov x0, sp\n"
        "    add x1, x29, #16\n"
        "    bl _NSFoundationForward\n"
        "    mov x9, x0\n"
        "    cbnz x9, 3f\n"
        "    ldp x0, x1, [sp, #0]\n"
        "    ldp q0, q1, [sp, #80]\n"
        "    ldp q2, q3, [sp, #112]\n"
        "    mov sp, x29\n"
        "    ldp x29, x30, [sp], #16\n"
        "    ret\n"
        "3:  ldp x0, x1, [sp, #0]\n"
        "    ldp x2, x3, [sp, #16]\n"
        "    ldp x4, x5, [sp, #32]\n"
        "    ldp x6, x7, [sp, #48]\n"
        "    ldr x8, [sp, #64]\n"
        "    ldp q0, q1, [sp, #80]\n"
        "    ldp q2, q3, [sp, #112]\n"
        "    ldp q4, q5, [sp, #144]\n"
        "    ldp q6, q7, [sp, #176]\n"
        "    mov sp, x29\n"
        "    ldp x29, x30, [sp], #16\n"
        "    br x9\n"
        "    .cfi_endproc\n"

        ".subsections_via_symbols\n");

#else

/* The frame layout of other processors is not implemented; stop rather than call with wrong
   arguments. */
__attribute__((visibility("hidden"))) void NSInvocationInvokeFrame(void *frame, void (*imp)(void),
                                                                   size_t stackBytes, void *retregs)
{
    (void)frame;
    (void)imp;
    (void)stackBytes;
    (void)retregs;
    __builtin_trap();
}

__attribute__((visibility("hidden"))) void NSFoundationForwardHandler(void)
{
    __builtin_trap();
}

#endif
