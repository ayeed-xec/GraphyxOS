/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Linked into the program under test. Linux lets nobody look into a process that has changed
 * its uid, and the leak check at the end of it does look. So this is allowed again right before.
 */

#include <stdlib.h>
#include <sys/prctl.h>

static void allow(void)
{
    if (prctl(PR_SET_DUMPABLE, 1) != 0) {
        abort();
    }
}

/* What is registered last runs first: the check was registered before main. */
__attribute__((constructor)) static void at_start(void)
{
    if (atexit(allow) != 0) {
        abort();
    }
}
