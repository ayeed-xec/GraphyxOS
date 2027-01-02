/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Over the model's allocator, which can make an allocation fail. */

#include "counted.h"

#include "model.h"

#include <stdlib.h>
#include <string.h>

static long live;
static _Thread_local bool exempt;

void counted_exempt(bool is)
{
    exempt = is;
}

static void *count(void *memory)
{
    if (memory != NULL) {
        __atomic_add_fetch(&live, 1, __ATOMIC_RELAXED);
    }
    return memory;
}

void *counted_malloc(size_t size)
{
    return count(exempt ? malloc(size) : library_malloc(size));
}

void *counted_calloc(size_t number, size_t size)
{
    return count(exempt ? calloc(number, size) : library_calloc(number, size));
}

void *counted_realloc(void *memory, size_t size)
{
    void *moved = exempt ? realloc(memory, size) : library_realloc(memory, size);

    return memory == NULL ? count(moved) : moved;
}

char *counted_strdup(const char *string)
{
    return count(exempt ? strdup(string) : library_strdup(string));
}

int counted_posix_memalign(void **memory, size_t alignment, size_t size)
{
    int error = posix_memalign(memory, alignment, size);

    if (error == 0) {
        (void)count(*memory);
    }
    return error;
}

void counted_free(void *memory)
{
    if (memory != NULL) {
        __atomic_sub_fetch(&live, 1, __ATOMIC_RELAXED);
    }
    free(memory);
}

long counted_live(void)
{
    return __atomic_load_n(&live, __ATOMIC_RELAXED);
}
