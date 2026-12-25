// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

int fixture_has_protocol(void);

#if defined(__x86_64__)
__attribute__((noreturn)) static void sys_exit(long code)
{
    __asm__ volatile("syscall" ::"a"(60L), "D"(code) : "rcx", "r11", "memory");
    __builtin_unreachable();
}
#elif defined(__aarch64__)
__attribute__((noreturn)) static void sys_exit(long code)
{
    register long x8 __asm__("x8") = 93;
    register long x0 __asm__("x0") = code;
    __asm__ volatile("svc 0" ::"r"(x8), "r"(x0) : "memory");
    __builtin_unreachable();
}
#else
#error "toolchain fixture: no syscall path for this architecture"
#endif

// Called from start.S, the entry point.
__attribute__((noreturn)) void fixture_main(void)
{
    sys_exit(fixture_has_protocol() ? 0 : 1);
}
