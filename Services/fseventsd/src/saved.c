/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "saved.h"

#include "state_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define DIRECTORY "/private/var/db/fseventsd"
#define NAME "ids"

static int open_directory(void)
{
    if (mkdir(DIRECTORY, 0700) != 0 && errno != EEXIST) {
        return -1;
    }
    return open(DIRECTORY, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

uint64_t saved_read(void)
{
    const int directory = open_directory();
    unsigned char *bytes = NULL;
    size_t length = 0;
    uint64_t end = 0;

    if (directory < 0) {
        return 0;
    }
    if (state_file_read(&state_files_system, directory, NAME, SAVED_BYTES, &bytes, &length) == 0) {
        end = saved_parse(bytes, length);
        free(bytes);
    }
    close(directory);
    return end;
}

int saved_write(uint64_t end)
{
    const int directory = open_directory();
    unsigned char bytes[SAVED_BYTES];
    int error;

    if (directory < 0) {
        return errno;
    }
    saved_make(bytes, end);
    error = state_file_write(&state_files_system, directory, NAME, bytes, sizeof(bytes), false);
    close(directory);
    return error;
}
