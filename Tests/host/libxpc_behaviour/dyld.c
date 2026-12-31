/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The program and its images. As in dyld (DyldRuntimeState.cpp), functions are
 * called with a recursive lock held that dlopen() holds too, also while it runs
 * an image's initializer, and a registration lists the images before it notes
 * the function. The library's allocations in the calling thread can be made to fail here.
 */

#include "model.h"

#include <dlfcn.h>
#include <errno.h>
#include <libproc.h>
#include <mach-o/dyld_priv.h>
#include <stdlib.h>
#include <string.h>

#define MAX_IMAGES 1024
#define MAX_WATCHERS 256

typedef void (*watcher_t)(unsigned int count, const struct mach_header *headers[],
                          const char *paths[]);

static pthread_mutex_t loader = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static const char *images[MAX_IMAGES];
static unsigned int image_count;
static watcher_t watchers[MAX_WATCHERS];
static unsigned int watcher_count;
static char program[4096];
static void (*run_loop)(void);
static void (*between)(void);

void program_set(const char *path)
{
    strcpy(program, path);
}

int proc_pidpath(int pid, void *buffer, uint32_t size)
{
    size_t length = strlen(program);

    (void)pid;
    if (length == 0 || length >= size) {
        errno = ESRCH;
        return 0;
    }
    memcpy(buffer, program, length);
    return (int)length;
}

void image_load(const char *path, void (*initializer)(void))
{
    const struct mach_header *headers[1] = {NULL};

    pthread_mutex_lock(&loader);
    images[image_count++] = path;
    for (unsigned int i = 0; i < watcher_count; i++) {
        watchers[i](1, headers, &path);
    }
    if (initializer != NULL) {
        initializer();
    }
    pthread_mutex_unlock(&loader);
}

void image_load_between(void (*load)(void))
{
    between = load;
}

unsigned int image_watchers(void)
{
    return watcher_count;
}

void _dyld_register_for_bulk_image_loads(watcher_t function)
{
    static const struct mach_header *headers[MAX_IMAGES];
    void (*load)(void);

    pthread_mutex_lock(&loader);
    function(image_count, headers, images);
    pthread_mutex_unlock(&loader);
    load = __atomic_exchange_n(&between, NULL, __ATOMIC_ACQ_REL);
    if (load != NULL) {
        load();
    }
    pthread_mutex_lock(&loader);
    if (watcher_count == MAX_WATCHERS) {
        abort();
    }
    watchers[watcher_count++] = function;
    pthread_mutex_unlock(&loader);
}

/* dyld gives a child its locks unlocked. */
static void unlock_in_child(void)
{
    static const pthread_mutex_t fresh = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

    loader = fresh;
}

__attribute__((constructor)) static void watch_forks(void)
{
    pthread_atfork(NULL, NULL, unlock_in_child);
}

void core_foundation_set(void (*function)(void))
{
    run_loop = function;
}

void *model_dlopen(const char *path, int mode)
{
    if (run_loop == NULL || (mode & RTLD_NOLOAD) == 0 ||
        strcmp(path, "/System/Library/Frameworks/CoreFoundation.framework/Versions/A/"
                     "CoreFoundation") != 0) {
        return NULL;
    }
    return &run_loop;
}

void *model_dlsym(void *library, const char *name)
{
    if (library != &run_loop || strcmp(name, "CFRunLoopRun") != 0) {
        return NULL;
    }
    return (void *)(uintptr_t)run_loop;
}

static _Thread_local long until_failure;

void fail_allocation(long nth)
{
    until_failure = nth;
}

bool allocation_failed(void)
{
    bool failed = until_failure == -1;

    until_failure = 0;
    return failed;
}

static _Thread_local long until_call;
static _Thread_local void (*called)(void);

void call_at_allocation(long nth, void (*function)(void))
{
    until_call = nth;
    called = function;
}

static bool fails(void)
{
    if (until_call > 0 && --until_call == 0) {
        called();
    }
    if (until_failure > 0 && --until_failure == 0) {
        until_failure = -1;
        errno = ENOMEM;
        return true;
    }
    return false;
}

void *library_malloc(size_t size)
{
    return fails() ? NULL : malloc(size);
}

void *library_calloc(size_t count, size_t size)
{
    return fails() ? NULL : calloc(count, size);
}

void *library_realloc(void *memory, size_t size)
{
    return fails() ? NULL : realloc(memory, size);
}

char *library_strdup(const char *string)
{
    return fails() ? NULL : strdup(string);
}
