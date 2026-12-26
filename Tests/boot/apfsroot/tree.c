/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* tree <directory>: fills it, on the machine that builds, with what apfsroot.c looks for. */

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pattern.h"

static void need(int ok, const char *what)
{
    if (!ok) {
        perror(what);
        exit(1);
    }
}

static void write_pattern(const char *name, unsigned long long size)
{
    FILE *f = fopen(name, "wbx");

    need(f != NULL, name);
    for (unsigned long long i = 0; i < size; i++)
        putc(pattern_byte(i), f);
    need(fclose(f) == 0, name);
}

int main(int argc, char **argv)
{
    char name[64];

    if (argc != 2)
        return 2;
    need(chdir(argv[1]) == 0, argv[1]);
    need(mkdir("dev", 0755) == 0 && mkdir("data", 0755) == 0 && mkdir("many", 0755) == 0, "mkdir");
    write_pattern("data/large", PATTERN_LARGE);
    write_pattern("data/MixedCase", PATTERN_SMALL);
    write_pattern("data/empty", 0);
    need(chmod("data/MixedCase", 0640) == 0, "chmod");
    need(link("data/large", "data/second") == 0, "link");
    need(symlink("../data/MixedCase", "data/pointer") == 0, "symlink");
    for (int i = 1; i <= PATTERN_ENTRIES; i++) {
        FILE *f;

        snprintf(name, sizeof(name), "many/entry-%d", i);
        f = fopen(name, "wbx");
        need(f != NULL && fclose(f) == 0, name);
    }
    return 0;
}
