/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the two fuzzers share: an input is a list of steps, each a byte that says which
 * and the bytes that the step takes. Without libFuzzer (FUZZ_ALONE) the program takes
 * inputs from files, so that every lane of run.sh runs the seeds.
 */

#ifndef FUZZ_H
#define FUZZ_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "world.h"

#if defined(__has_feature) && !defined(__SANITIZE_ADDRESS__)
#if __has_feature(address_sanitizer)
#define __SANITIZE_ADDRESS__ 1
#endif
#endif
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/lsan_interface.h>
#endif

struct input {
    const uint8_t *bytes;
    size_t size;
};

static uint8_t next(struct input *input)
{
    if (input->size == 0)
        return 0;
    input->size--;
    return *input->bytes++;
}

/* The bytes of a step behind their number, which may be more than there are. */
static struct input part(struct input *input, size_t wanted)
{
    struct input taken = {input->bytes, wanted < input->size ? wanted : input->size};

    input->bytes += taken.size;
    input->size -= taken.size;
    return taken;
}

static struct input block(struct input *input)
{
    size_t size = (size_t)next(input) << 8;

    size |= next(input);
    return part(input, size);
}

/* After an input nothing is left. */
static void finish(void)
{
    world_close();
    if (world_blocks != 0 || world_sockets != 0 || world_watched != 0) {
        fprintf(stderr, "left behind: %zu blocks, %zu sockets, %zu watched\n", world_blocks,
                world_sockets, world_watched);
#ifdef __SANITIZE_ADDRESS__
        memset(&mDNSStorage, 0, sizeof(mDNSStorage));
        __lsan_do_leak_check(); /* says where it was allocated */
#endif
        abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

#ifdef FUZZ_ALONE
int main(int count, char **names)
{
    static uint8_t bytes[1 << 20];

    LLVMFuzzerTestOneInput(bytes, 0);
    for (int i = 1; i < count; i++) {
        FILE *file = fopen(names[i], "rb");
        size_t size;
        if (file == NULL) {
            perror(names[i]);
            return 1;
        }
        size = fread(bytes, 1, sizeof(bytes), file);
        fclose(file);
        LLVMFuzzerTestOneInput(bytes, size);
    }
    return 0;
}
#endif

#endif
