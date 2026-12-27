/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test for libsystem_coreservices: the paths, their order and the
 * environment of sysdir(3), against src/sysdir.c built for the host
 * (Docs/spec/libsystem_coreservices.md, Behavior 6-9).
 */

#include <NSSystemDirectories.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sysdir.h>

static const char *root = "";
static int checks, failures;

/* wanted has the paths, with a newline after each and + for the root. */
static void expect(unsigned int dir, unsigned int domains, const char *wanted)
{
    char path[PATH_MAX], got[4096] = "", want[4096] = "";
    unsigned int state = sysdir_start_search_path_enumeration(dir, domains);

    while ((state = sysdir_get_next_search_path_enumeration(state, path)) != 0) {
        strcat(got, path);
        strcat(got, "\n");
    }
    for (const char *p = wanted; *p != '\0'; p++)
        if (*p == '+')
            strcat(want, root);
        else
            strncat(want, p, 1);
    checks++;
    if (strcmp(got, want) != 0) {
        failures++;
        fprintf(stderr, "FAIL: directory %u, domains %#x: got\n%swanted\n%s", dir, domains, got,
                want);
    }
}

int main(int argc, char **argv)
{
    enum { user = 1, local = 2, network = 4, system = 8, all = 0xffff };
    char path[PATH_MAX];

    if (argc > 1)
        root = argv[1];
    expect(SYSDIR_DIRECTORY_LIBRARY, all,
           "~/Library\n+/Library\n+/Network/Library\n+/System/Library\n");
    expect(SYSDIR_DIRECTORY_LIBRARY, user | system, "~/Library\n+/System/Library\n");
    expect(SYSDIR_DIRECTORY_APPLICATION, local | system, "+/Applications\n+/System/Applications\n");
    expect(SYSDIR_DIRECTORY_CACHES, all,
           "~/Library/Caches\n+/Library/Caches\n+/System/Library/Caches\n");
    expect(SYSDIR_DIRECTORY_APPLICATION_SUPPORT, all,
           "~/Library/Application Support\n+/Library/Application Support\n"
           "+/Network/Library/Application Support\n");
    expect(SYSDIR_DIRECTORY_APPLICATION_SUPPORT, system, "+/Library/Application Support\n");
    expect(SYSDIR_DIRECTORY_DOCUMENT, all, "~/Documents\n");
    expect(SYSDIR_DIRECTORY_DOCUMENT, local | network | system, "");
    expect(SYSDIR_DIRECTORY_USER, all, "+/Users\n+/Network/Users\n");
    expect(SYSDIR_DIRECTORY_CORESERVICE, all, "+/System/Library/CoreServices\n");
    expect(SYSDIR_DIRECTORY_PRINTER_DESCRIPTION, all, "+/System/Library/Printers/PPDs\n");
    expect(
        SYSDIR_DIRECTORY_PREFERENCE_PANES, all,
        "~/Library/PreferencePanes\n+/Library/PreferencePanes\n+/System/Library/PreferencePanes\n");
    expect(SYSDIR_DIRECTORY_ALL_LIBRARIES, all,
           "~/Library\n~/Developer\n+/Library\n+/Developer\n+/Network/Library\n"
           "+/Network/Developer\n+/System/Library\n");
    expect(SYSDIR_DIRECTORY_ALL_LIBRARIES, system, "+/System/Library\n+/Developer\n");
    expect(SYSDIR_DIRECTORY_ALL_APPLICATIONS, user,
           "~/Applications\n~/Applications/Utilities\n~/Developer/Applications\n"
           "~/Applications/Demos\n");
    expect(0, all, "");
    expect(23, all, "");
    expect(99, all, "");
    expect(102, all, "");
    expect(SYSDIR_DIRECTORY_LIBRARY, 0, "");
    expect(SYSDIR_DIRECTORY_LIBRARY, 0xfff0, "");

    checks++;
    if (NSGetNextSearchPathEnumeration(
            NSStartSearchPathEnumeration(NSDesktopDirectory, NSUserDomainMask), path) == 0 ||
        strcmp(path, "~/Desktop") != 0) {
        failures++;
        fprintf(stderr, "FAIL: NSSystemDirectories names\n");
    }
    printf("host_sysdir: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
