/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * T0: the first Darwin program. It reads the argument vector and environment
 * the kernel placed on the stack, prints both, and exits 42, so a boot can be
 * judged by what reaches the serial line and by the status the kernel records.
 *
 * The kernel starts init with no open descriptors: launchd opens its own. So
 * T0 opens /dev/console three times, which gives it descriptors 0, 1 and 2
 * because open returns the lowest one not in use
 * (Docs/spec/syscall/open-close.md), and exits 43 without printing when the
 * console cannot be had that way; the status tells the two failures apart
 * from the success on a machine that shows nothing else.
 */

/* start.S: the result of the call, or the errno value negated. */
extern long t0_write(int fd, const void *buf, unsigned long len);
extern long t0_open(const char *path, int flags, int mode);

#define T0_O_RDWR 2
#define T0_EXIT_DONE 42
#define T0_EXIT_NO_CONSOLE 43

static void put(int fd, const char *s, unsigned long n)
{
    while (n > 0) {
        const long wrote = t0_write(fd, s, n);
        if (wrote <= 0) {
            return;
        }
        s += wrote;
        n -= (unsigned long)wrote;
    }
}

static unsigned long length(const char *s)
{
    unsigned long n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static void puts(const char *s)
{
    put(1, s, length(s));
}

static void put_unsigned(unsigned long v)
{
    char digits[24];
    int i = 0;

    do {
        digits[i++] = (char)('0' + (v % 10));
        v /= 10;
    } while (v != 0);
    while (i > 0) {
        put(1, &digits[--i], 1);
    }
}

static void put_entry(const char *name, unsigned long index, const char *value)
{
    puts(name);
    puts("[");
    put_unsigned(index);
    puts("]=");
    puts(value);
    puts("\n");
}

int t0_main(long *stack)
{
    const int argc = (int)stack[0];
    char **argv = (char **)(stack + 1);
    char **envp = argv + argc + 1;
    int i;

    for (i = 0; i < 3; i++) {
        if (t0_open("/dev/console", T0_O_RDWR, 0) != i) {
            return T0_EXIT_NO_CONSOLE;
        }
    }
    puts("t0: begin\n");
    for (i = 0; i < argc; i++) {
        put_entry("argv", (unsigned long)i, argv[i]);
    }
    for (i = 0; envp[i] != (char *)0; i++) {
        put_entry("env", (unsigned long)i, envp[i]);
    }
    puts("t0: exit 42\n");
    return T0_EXIT_DONE;
}
