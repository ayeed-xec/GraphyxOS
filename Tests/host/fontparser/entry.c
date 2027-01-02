/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Makes the fuzzer of fuzz.c a program for one entry, whose name ENTRY gives when this file
 * is compiled: Tools/ci/fuzz-run.sh starts a program for each entry and gives it no
 * environment. A FONTPARSER_ENTRY that is set already stays.
 */

#include <stdlib.h>

#define TEXT_OF(name) #name
#define TEXT(name) TEXT_OF(name)

__attribute__((constructor)) static void name_entry(void)
{
    if (setenv("FONTPARSER_ENTRY", TEXT(ENTRY), 0) != 0)
        abort();
}
