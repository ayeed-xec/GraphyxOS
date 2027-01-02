// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The program the census reads. It binds a function the umbrella re-exports, one
// the umbrella defines, one the compared root lacks, a weak import it lacks,
// and one from each other library; it has a thread-local variable and makes
// one system call, write (4), from its own code.

extern int puts(const char *);
extern int extra(void);
extern int only_umbrella(void);
extern int gone(void);
extern int optional(void) __attribute__((weak_import));
extern int zfn(void);
extern int weakfn(void) __attribute__((weak_import));
extern int peerfn(void);

__thread int counter = 1;

#if defined(__x86_64__)
__asm__(".text\n"
        "_trap:\n"
        "	movl $0x2000004, %eax\n"
        "	movq %rcx, %r10\n"
        "	syscall\n"
        "	retq\n");
#elif defined(__aarch64__)
__asm__(".text\n"
        ".p2align 2\n"
        "_trap:\n"
        "	mov x16, #4\n"
        "	svc #0x80\n"
        "	ret\n");
#endif

int main(void)
{
    int sum = puts("x") + extra() + only_umbrella() + gone() + zfn() + peerfn() + counter;
    if (optional)
        sum += optional();
    if (weakfn)
        sum += weakfn();
    return sum;
}
