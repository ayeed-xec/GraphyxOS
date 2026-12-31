/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* inspected <image>: what the inspector of the crash tests, which shares no code with fsck_apfs or
   the library, finds in an image. */

#include <stdio.h>
#include <stdlib.h>

#include "../apfs_crash/inspect.h"

int main(int argc, char **argv)
{
    struct inspector *inspector;
    struct inspection seen;
    uint8_t *image;
    FILE *f;
    long size;

    if (argc != 2 || (f = fopen(argv[1], "rb")) == NULL || fseek(f, 0, SEEK_END) != 0 ||
        (size = ftell(f)) <= 0)
        return 2;
    rewind(f);
    image = malloc((size_t)size);
    if (image == NULL || fread(image, 1, (size_t)size, f) != (size_t)size)
        return 2;
    fclose(f);
    inspector = inspector_new((uint64_t)size / 4096u);
    if (!inspect(inspector, image, &seen)) {
        fprintf(stderr, "%s: %s\n", argv[1], seen.problem);
        return 1;
    }
    inspector_free(inspector);
    free(image);
    return 0;
}
