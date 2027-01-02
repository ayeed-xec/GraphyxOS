/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#pragma once

/* For each file of CoreFoundation: what the headers of macOS bring with them. */
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>

/* A thread names only itself on macOS. */
#define pthread_setname_np(name) pthread_setname_np(pthread_self(), (name))

#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>

/* MSan does not see what these write when its library was built for a glibc before 2.33. */
static inline int seen(int result, struct stat *info)
{
    if (result == 0)
        __msan_unpoison(info, sizeof(*info));
    return result;
}

#define stat(path, info) seen(stat((path), (info)), (info))
#define lstat(path, info) seen(lstat((path), (info)), (info))
#define fstat(file, info) seen(fstat((file), (info)), (info))
#endif
