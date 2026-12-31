/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The program of the services and jobs that proxy_check.c starts: it says what it got. */

#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <unistd.h>

extern char **environ;

int main(int argc, char **argv)
{
    gid_t groups[64];
    char cwd[4096];
    int count = getgroups(64, groups);
    int i;

    printf("uid %d %d\n", (int)getuid(), (int)geteuid());
    printf("gid %d %d\n", (int)getgid(), (int)getegid());
    printf("groups");
    for (i = 0; i < count; i++) {
        printf(" %u", groups[i]);
    }
    printf("\ncwd %s\n", getcwd(cwd, sizeof(cwd)));
    for (i = 0; i < argc; i++) {
        printf("arg %s\n", argv[i]);
    }
    for (i = 0; environ[i] != NULL; i++) {
        printf("env %s\n", environ[i]);
    }
    printf("fds");
    for (i = 0; i < 256; i++) {
        if (fcntl(i, F_GETFD) >= 0) {
            printf(" %d", i);
        }
    }
    printf("\n");
    return 42;
}
