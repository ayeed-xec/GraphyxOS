// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which library holds each name of the stack probe that Apple's clang calls in
// a function with a large frame. Programs bind `___chkstk_darwin` through
// libSystem, so they do not say. Only the names are looked up; none is called.
// Spec: Docs/spec/real-binaries.md, "The stack probe".

#include <dlfcn.h>
#include <stdio.h>

int main(void)
{
    // dlsym adds the leading underscore that a Mach-O name has.
    static const char *const names[] = {"__chkstk_darwin", "___chkstk_darwin",
                                        "thread_chkstk_darwin"};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        void *address = dlsym(RTLD_DEFAULT, names[i]);
        Dl_info info = {0};

        if (address == NULL || dladdr(address, &info) == 0) {
            printf("_%s absent\n", names[i]);
            continue;
        }
        printf("_%s image=%s nearest=%s offset=%td\n", names[i], info.dli_fname,
               info.dli_sname != NULL ? info.dli_sname : "-",
               (const char *)address - (const char *)info.dli_saddr);
    }
    return 0;
}
