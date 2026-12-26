/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The first program: it needs dyld, libSystem's start-up and stdio, and no more. */

#include <stdio.h>

int main(int argc, char **argv)
{
    printf("hello: %s was started with %d argument%s\n", argv[0], argc, argc == 1 ? "" : "s");
    return 0;
}
