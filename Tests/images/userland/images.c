/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What dyld answers at run time. */

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <string.h>

#include "check.h"

static void *read_value(void *function)
{
    return (void *)(long)*((int *(*)(void))function)();
}

int main(int argc, char **argv)
{
    char path[1024];
    uint32_t size = sizeof(path);
    void *library = dlopen("/usr/lib/libplugin.dylib", RTLD_NOW | RTLD_LOCAL);
    Dl_info info;
    int found = 0;

    (void)argc;
    if (library == NULL)
        printf("images: %s\n", dlerror());
    CHECK(library != NULL);
    if (library != NULL) {
        const char *(*const message)(void) =
            (const char *(*)(void))dlsym(library, "plugin_message");
        int *(*const value)(void) = (int *(*)(void))dlsym(library, "plugin_thread_value");
        pthread_t thread;
        void *other = NULL;

        CHECK(message != NULL && strcmp(message(), "the plugin was started") == 0);
        CHECK(message != NULL && dladdr((const void *)message, &info) != 0 &&
              strcmp(info.dli_fname, "/usr/lib/libplugin.dylib") == 0 &&
              strcmp(info.dli_sname, "plugin_message") == 0);
        CHECK(value != NULL && *value() == 3 && ++*value() == 4);
        CHECK(value != NULL && pthread_create(&thread, NULL, read_value, (void *)value) == 0 &&
              pthread_join(thread, &other) == 0 && other == (void *)3);
        CHECK(dlsym(library, "no_such_symbol") == NULL && dlerror() != NULL);
        CHECK(dlclose(library) == 0);
    }
    CHECK(dlopen("/usr/lib/libmissing.dylib", RTLD_NOW) == NULL);
    CHECK(dlerror() != NULL);
    CHECK(dlsym(RTLD_DEFAULT, "printf") == (void *)printf);
    CHECK(_NSGetExecutablePath(path, &size) == 0 && strcmp(path, argv[0]) == 0);
    for (uint32_t i = 0; i < _dyld_image_count(); i++)
        found += strcmp(_dyld_get_image_name(i), "/usr/lib/libSystem.B.dylib") == 0;
    CHECK(found == 1);
    return finish("images");
}
