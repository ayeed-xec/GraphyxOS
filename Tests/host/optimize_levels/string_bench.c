// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// libplatform's portable string functions at one optimisation level.
//
//   string_bench <function>|none <bytes> <repetitions>
//
// Each repetition calls the function 64 times on strings of <bytes> characters.
#include "bench.h"

#include <platform/string.h>
#include <stdlib.h>
#include <string.h>

/* The memory functions are xnu's assembly in the system (ADR-274) and not what is
 * measured; the string functions that call them get the host's here. */
void *_platform_memmove(void *dst, const void *src, size_t n)
{
    return memmove(dst, src, n);
}

void *_platform_memset(void *b, int c, size_t len)
{
    return memset(b, c, len);
}

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    const char *what = argv[1];
    size_t size = (size_t)strtoul(argv[2], NULL, 10);
    int reps = atoi(argv[3]);
    char *a = malloc(size + 1), *b = malloc(size + 1), *to = malloc(size + 1);
    if (a == NULL || b == NULL || to == NULL)
        return 1;
    bench_text((unsigned char *)a, size);
    for (size_t i = 0; i < size; i++)
        if (a[i] == '\n' || a[i] == 'z')
            a[i] = ' ';
    a[size] = '\0';
    memcpy(b, a, size + 1);
    /* What strstr looks for: at the end only. */
    if (size >= 4)
        memcpy(a + size - 4, "zzzz", 4);

    uint64_t best = UINT64_MAX, check = 0;
    for (int r = 0; r < reps; r++) {
        uint64_t start = bench_now();
        for (int call = 0; call < 64; call++) {
            if (strcmp(what, "strlen") == 0)
                check += _platform_strlen(a);
            else if (strcmp(what, "strnlen") == 0)
                check += _platform_strnlen(a, size);
            else if (strcmp(what, "strchr") == 0)
                check += (uint64_t)(_platform_strchr(a, 'z') - a);
            else if (strcmp(what, "memchr") == 0)
                check += (uint64_t)((char *)_platform_memchr(a, 'z', size) - a);
            else if (strcmp(what, "strcmp") == 0)
                check += (uint64_t)(_platform_strcmp(b, b + 0) == 0) +
                         (uint64_t)(_platform_strcmp(a, b) != 0);
            else if (strcmp(what, "strncmp") == 0)
                check += (uint64_t)(_platform_strncmp(a, b, size) != 0);
            else if (strcmp(what, "memcmp") == 0)
                check += (uint64_t)(_platform_memcmp(a, b, size) != 0);
            else if (strcmp(what, "strstr") == 0)
                check += (uint64_t)(_platform_strstr(a, "zzzz") - a);
            else if (strcmp(what, "strlcpy") == 0)
                check += _platform_strlcpy(to, a, size + 1);
            else if (strcmp(what, "strcpy") == 0)
                check += (uint64_t)(_platform_strcpy(to, a) == to);
            else if (strcmp(what, "none") != 0)
                return 2;
            /* The next call must not be folded into this one. */
            __asm__ volatile("" : : "r"(a), "r"(b), "r"(to) : "memory");
        }
        uint64_t took = bench_now() - start;
        if (took < best)
            best = took;
    }
    bench_report(best, check);
    return 0;
}
