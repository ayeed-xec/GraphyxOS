/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A job launchd starts in the L1 test image: reports its arguments, the
 * environment launchd merged for it and its umask, then exits 3 when asked
 * to fail so the throttle can be observed. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
    const char *tag = argc > 1 ? argv[1] : "none";
    const char *env = getenv("GRAPH_TEST");
    mode_t mask;
    int i;

    mask = umask(0);
    (void)umask(mask);
    printf("job: %s argc=%d umask=%03o env=%s\n", tag, argc,
        (unsigned)mask, env != NULL ? env : "(unset)");
    for (i = 1; i < argc; i++) {
        printf("job: arg %d [%s]\n", i, argv[i]);
    }
    fflush(stdout);
    if (strcmp(tag, "fail") == 0) {
        return 3;
    }
    return 0;
}
