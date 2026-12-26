/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* index(), the older name of strchr(). Apple's Libc makes it an alias of a
 * function its project does not publish the source of. */

#include <string.h>
#include <strings.h>

#undef index

char *index(const char *string, int character)
{
    return strchr(string, character);
}
