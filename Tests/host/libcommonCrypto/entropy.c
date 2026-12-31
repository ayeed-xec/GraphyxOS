/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The linker sends the library's getentropy() through here: LLVM's MSan does not
 * know that it fills the buffer. Ubuntu's does.
 */

#include <stddef.h>

int __real_getentropy(void *buffer, size_t size);
int __wrap_getentropy(void *buffer, size_t size);

#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>
#define FILLED(_buffer_, _size_) __msan_unpoison(_buffer_, _size_)
#endif
#endif
#if !defined(FILLED)
#define FILLED(_buffer_, _size_) ((void)0)
#endif

int __wrap_getentropy(void *buffer, size_t size)
{
    int status = __real_getentropy(buffer, size);

    if (status == 0) {
        FILLED(buffer, size);
    }
    return status;
}
