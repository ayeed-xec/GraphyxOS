/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The two entry points that no compiler can write: the call of a function with the arguments
 * of a frame, and the function that the runtime calls for a message no class implements, which
 * saves its arguments as a frame. MethodFrame.h has the layout of a frame and of the result
 * registers.
 *
 *   void NSInvocationInvokeFrame(void *frame, void (*function)(void), size_t stackBytes,
 *                                void *result, unsigned long x87)
 *     Copies stackBytes, rounded up to 16, from the frame's stack arguments to the stack, loads
 *     the argument registers, calls, and stores the result registers at result. On x86_64 bit 0
 *     of x87 says that the function leaves a value in st0, and bit 1 one in st1 as well.
 *
 *   void NSFoundationForwardHandler(void), NSFoundationForwardHandlerStret(void)
 *     Saves the argument registers as a frame with FRAME_RESULT_BYTES after it and calls
 *     NSFoundationForward(frame, stack arguments, stret). If that gives a function, jumps to it
 *     with the registers of the frame, which it may have changed; if not, returns with the
 *     result registers it left after the frame, and on x86_64 with the x87 results that the
 *     frame's word at 56 names. The Stret entry is the one the runtime calls for a message
 *     whose result is in memory where that has a function of its own (x86_64); elsewhere it is
 *     the same.
 *
 * Both keep a frame pointer and say so in the unwind directives, so that an exception passes
 * through them.
 */

#include "MethodFrame.h"

#if defined(__APPLE__)
#define SYMBOL(name) "_" #name
#define HIDDEN(name) ".private_extern _" #name "\n"
#define CALL(name) "_" #name
#define END(name)
#define FILE_END ".subsections_via_symbols\n"
#else
#define SYMBOL(name) #name
#define HIDDEN(name) ".hidden " #name "\n.type " #name ", %function\n"
#if defined(__x86_64__)
#define CALL(name) #name "@PLT"
#else
#define CALL(name) #name
#endif
#define END(name) ".size " #name ", .-" #name "\n"
#define FILE_END ".pushsection .note.GNU-stack,\"\",%progbits\n.popsection\n"
#endif

#define ENTRY(name) ".globl " SYMBOL(name) "\n" HIDDEN(name) SYMBOL(name) ":\n"

#if defined(__aarch64__)

_Static_assert(FRAME_RESULT_BYTES == 80, "the handler has 224 + 80 bytes");

/* x29 and x30 are at the frame pointer; x19 to x22 below it. */
__asm__(
    ".text\n"
    ".p2align 2\n" ENTRY(
        NSInvocationInvokeFrame) "    .cfi_startproc\n"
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
                                 "    mov x22, x3\n"
                                 "    add x21, x2, #15\n"
                                 "    and x21, x21, #-16\n"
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
                                 "    .cfi_endproc\n" END(NSInvocationInvokeFrame)

                                     ".p2align 2\n"
                                     ".globl " SYMBOL(NSFoundationForwardHandlerStret) "\n" HIDDEN(
                                         NSFoundationForwardHandlerStret)
                                         SYMBOL(NSFoundationForwardHandlerStret) ":\n" ENTRY(
                                             NSFoundationForwardHandler) "    .cfi_startproc\n"
                                                                         "    stp x29, x30, [sp, "
                                                                         "#-16]!\n"
                                                                         "    .cfi_def_cfa_offset "
                                                                         "16\n"
                                                                         "    .cfi_offset 29, -16\n"
                                                                         "    .cfi_offset 30, -8\n"
                                                                         "    mov x29, sp\n"
                                                                         "    "
                                                                         ".cfi_def_cfa_register "
                                                                         "29\n"
                                                                         "    sub sp, sp, #304\n"
                                                                         "    stp x0, x1, [sp, "
                                                                         "#0]\n"
                                                                         "    stp x2, x3, [sp, "
                                                                         "#16]\n"
                                                                         "    stp x4, x5, [sp, "
                                                                         "#32]\n"
                                                                         "    stp x6, x7, [sp, "
                                                                         "#48]\n"
                                                                         "    stp x8, xzr, [sp, "
                                                                         "#64]\n"
                                                                         "    stp q0, q1, [sp, "
                                                                         "#80]\n"
                                                                         "    stp q2, q3, [sp, "
                                                                         "#112]\n"
                                                                         "    stp q4, q5, [sp, "
                                                                         "#144]\n"
                                                                         "    stp q6, q7, [sp, "
                                                                         "#176]\n"
                                                                         "    stp xzr, xzr, [sp, "
                                                                         "#208]\n"
                                                                         "    mov x0, sp\n"
                                                                         "    add x1, x29, #16\n"
                                                                         "    mov x2, #0\n"
                                                                         "    bl " CALL(
                                                                             NSFoundationForward) "\n"
                                                                                                  "    "
                                                                                                  "cbnz"
                                                                                                  " x0,"
                                                                                                  " 3f"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x0, "
                                                                                                  "x1, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "224]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q0, "
                                                                                                  "q1, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "240]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q2, "
                                                                                                  "q3, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "272]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "mov "
                                                                                                  "sp, "
                                                                                                  "x29"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x29,"
                                                                                                  " x30"
                                                                                                  ", "
                                                                                                  "[sp]"
                                                                                                  ", "
                                                                                                  "#16"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ret"
                                                                                                  "\n"
                                                                                                  "3:  "
                                                                                                  "mov "
                                                                                                  "x16,"
                                                                                                  " x0"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x0, "
                                                                                                  "x1, "
                                                                                                  "[sp,"
                                                                                                  " #0]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x2, "
                                                                                                  "x3, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "16]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x4, "
                                                                                                  "x5, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "32]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x6, "
                                                                                                  "x7, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "48]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldr "
                                                                                                  "x8, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "64]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q0, "
                                                                                                  "q1, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "80]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q2, "
                                                                                                  "q3, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "112]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q4, "
                                                                                                  "q5, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "144]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "q6, "
                                                                                                  "q7, "
                                                                                                  "[sp,"
                                                                                                  " #"
                                                                                                  "176]"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "mov "
                                                                                                  "sp, "
                                                                                                  "x29"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "ldp "
                                                                                                  "x29,"
                                                                                                  " x30"
                                                                                                  ", "
                                                                                                  "[sp]"
                                                                                                  ", "
                                                                                                  "#16"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  "br "
                                                                                                  "x16"
                                                                                                  "\n"
                                                                                                  "    "
                                                                                                  ".cfi"
                                                                                                  "_end"
                                                                                                  "proc"
                                                                                                  "\n" END(
                                                                                                      NSFoundationForwardHandler)
                                                                                                      FILE_END);

#elif defined(__x86_64__)

_Static_assert(FRAME_RESULT_BYTES == 80, "the handler has 192 + 80 bytes");

/* The registers of a frame, loaded from or stored to `base`. */
#define GENERAL(move, base)                                                                        \
    "    " move "q 0(" base "), %rdi\n"                                                            \
    "    " move "q 8(" base "), %rsi\n"                                                            \
    "    " move "q 16(" base "), %rdx\n"                                                           \
    "    " move "q 24(" base "), %rcx\n"                                                           \
    "    " move "q 32(" base "), %r8\n"                                                            \
    "    " move "q 40(" base "), %r9\n"                                                            \
    "    " move "q 48(" base "), %rax\n"
#define VECTORS_LOAD(base)                                                                         \
    "    movups 64(" base "), %xmm0\n"                                                             \
    "    movups 80(" base "), %xmm1\n"                                                             \
    "    movups 96(" base "), %xmm2\n"                                                             \
    "    movups 112(" base "), %xmm3\n"                                                            \
    "    movups 128(" base "), %xmm4\n"                                                            \
    "    movups 144(" base "), %xmm5\n"                                                            \
    "    movups 160(" base "), %xmm6\n"                                                            \
    "    movups 176(" base "), %xmm7\n"

/* After the entry of each: the stack pointer is a multiple of 16 once rbp is pushed. */
#define FORWARD(name, stret)                                                                       \
    ".p2align 4\n" ENTRY(                                                                          \
        name) "    .cfi_startproc\n"                                                               \
              "    pushq %rbp\n"                                                                   \
              "    .cfi_def_cfa_offset 16\n"                                                       \
              "    .cfi_offset %rbp, -16\n"                                                        \
              "    movq %rsp, %rbp\n"                                                              \
              "    .cfi_def_cfa_register %rbp\n"                                                   \
              "    subq $272, %rsp\n"                                                              \
              "    movq %rdi, 0(%rsp)\n"                                                           \
              "    movq %rsi, 8(%rsp)\n"                                                           \
              "    movq %rdx, 16(%rsp)\n"                                                          \
              "    movq %rcx, 24(%rsp)\n"                                                          \
              "    movq %r8, 32(%rsp)\n"                                                           \
              "    movq %r9, 40(%rsp)\n"                                                           \
              "    movq %rax, 48(%rsp)\n"                                                          \
              "    movq $0, 56(%rsp)\n"                                                            \
              "    movups %xmm0, 64(%rsp)\n"                                                       \
              "    movups %xmm1, 80(%rsp)\n"                                                       \
              "    movups %xmm2, 96(%rsp)\n"                                                       \
              "    movups %xmm3, 112(%rsp)\n"                                                      \
              "    movups %xmm4, 128(%rsp)\n"                                                      \
              "    movups %xmm5, 144(%rsp)\n"                                                      \
              "    movups %xmm6, 160(%rsp)\n"                                                      \
              "    movups %xmm7, 176(%rsp)\n"                                                      \
              "    movq %rsp, %rdi\n"                                                              \
              "    leaq 16(%rbp), %rsi\n"                                                          \
              "    movl $" #stret ", %edx\n"                                                       \
              "    call " CALL(                                                                    \
                  NSFoundationForward) "\n"                                                        \
                                       "    testq %rax, %rax\n"                                    \
                                       "    jnz 3f\n"                                              \
                                       "    testb $2, 56(%rsp)\n"                                  \
                                       "    jz 1f\n"                                               \
                                       "    fldt 256(%rsp)\n"                                      \
                                       "1:  testb $1, 56(%rsp)\n"                                  \
                                       "    jz 2f\n"                                               \
                                       "    fldt 240(%rsp)\n"                                      \
                                       "2:  movq 192(%rsp), %rax\n"                                \
                                       "    movq 200(%rsp), %rdx\n"                                \
                                       "    movups 208(%rsp), %xmm0\n"                             \
                                       "    movups 224(%rsp), %xmm1\n"                             \
                                       "    movq %rbp, %rsp\n"                                     \
                                       "    popq %rbp\n"                                           \
                                       "    .cfi_def_cfa %rsp, 8\n"                                \
                                       "    ret\n"                                                 \
                                       "    .cfi_def_cfa %rbp, 16\n"                               \
                                       "3:  movq %rax, %r11\n" VECTORS_LOAD("%rsp")                \
                                           GENERAL("mov", "%rsp") "    movq %rbp, %rsp\n"          \
                                                                  "    popq %rbp\n"                \
                                                                  "    .cfi_def_cfa %rsp, 8\n"     \
                                                                  "    jmp *%r11\n"                \
                                                                  "    .cfi_endproc\n" END(name)

/* rbx is the frame, r12 the result block, r13 the x87 bits, r14 keeps the stack even. */
__asm__(".text\n"
        ".p2align 4\n" ENTRY(
            NSInvocationInvokeFrame) "    .cfi_startproc\n"
                                     "    pushq %rbp\n"
                                     "    .cfi_def_cfa_offset 16\n"
                                     "    .cfi_offset %rbp, -16\n"
                                     "    movq %rsp, %rbp\n"
                                     "    .cfi_def_cfa_register %rbp\n"
                                     "    pushq %rbx\n"
                                     "    pushq %r12\n"
                                     "    pushq %r13\n"
                                     "    pushq %r14\n"
                                     "    .cfi_offset %rbx, -24\n"
                                     "    .cfi_offset %r12, -32\n"
                                     "    .cfi_offset %r13, -40\n"
                                     "    .cfi_offset %r14, -48\n"
                                     "    movq %rdi, %rbx\n"
                                     "    movq %rsi, %r11\n"
                                     "    movq %rcx, %r12\n"
                                     "    movq %r8, %r13\n"
                                     "    addq $15, %rdx\n"
                                     "    andq $-16, %rdx\n"
                                     "    subq %rdx, %rsp\n"
                                     "    movq %rdx, %rcx\n"
                                     "    shrq $3, %rcx\n"
                                     "    leaq 192(%rbx), %rsi\n"
                                     "    movq %rsp, %rdi\n"
                                     "    rep movsq\n" VECTORS_LOAD("%rbx") GENERAL(
                                         "mov",
                                         "%rbx") "    call *%r11\n"
                                                 "    movq %rax, 0(%r12)\n"
                                                 "    movq %rdx, 8(%r12)\n"
                                                 "    movups %xmm0, 16(%r12)\n"
                                                 "    movups %xmm1, 32(%r12)\n"
                                                 "    testb $1, %r13b\n"
                                                 "    jz 1f\n"
                                                 "    fstpt 48(%r12)\n"
                                                 "1:  testb $2, %r13b\n"
                                                 "    jz 2f\n"
                                                 "    fstpt 64(%r12)\n"
                                                 "2:  leaq -32(%rbp), %rsp\n"
                                                 "    popq %r14\n"
                                                 "    popq %r13\n"
                                                 "    popq %r12\n"
                                                 "    popq %rbx\n"
                                                 "    popq %rbp\n"
                                                 "    .cfi_def_cfa %rsp, 8\n"
                                                 "    ret\n"
                                                 "    .cfi_endproc\n" END(NSInvocationInvokeFrame)
                                                     FORWARD(NSFoundationForwardHandler, 0)
                                                         FORWARD(NSFoundationForwardHandlerStret, 1)
                                                             FILE_END);

#else

/* A processor without placement rules (MethodFrame.h) has no frame to call with or to read:
   NSMethodSignature refuses to make a signature there, so nothing reaches NSInvocationInvokeFrame,
   and a message that no class implements stops here instead of going on with wrong arguments. */
__attribute__((visibility("hidden"), noreturn)) void
NSInvocationInvokeFrame(void *frame, void (*function)(void), size_t stackBytes, void *result,
                        unsigned long x87)
{
    (void)frame;
    (void)function;
    (void)stackBytes;
    (void)result;
    (void)x87;
    __builtin_trap();
}

__attribute__((visibility("hidden"), noreturn)) void NSFoundationForwardHandler(void)
{
    __builtin_trap();
}

__attribute__((visibility("hidden"), noreturn)) void NSFoundationForwardHandlerStret(void)
{
    __builtin_trap();
}

#endif
