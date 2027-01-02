/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/launchd_state: reads and writes the files that say which labels are
 * enabled or disabled, so that launchd never waits for a disk (Docs/spec/launchd.md,
 * "Enabled and disabled", ADR-414). launchd starts it as root for one file and one step:
 *
 *   launchd_state read <name>            the bytes of the file go to standard output
 *   launchd_state read-previous <name>   those of the copy that the last write kept
 *   launchd_state write <name> [aside]   the new content comes from standard input
 *
 * <name> is "disabled.plist" or "disabled.<uid>.plist" with a decimal uid without
 * leading zeros, in /private/var/db/com.apple.xpc.launchd. "aside" keeps the old file as
 * "<name>.damaged"; without it the old file becomes "<name>.previous", which a read gives
 * when the file itself is missing. A write makes the directory (mode 0755) when it is
 * missing.
 *
 * Standard input is 8 bytes with the length, most significant first, then as many bytes,
 * then the end of the file. Fewer bytes are EPIPE and more are EINVAL, and nothing is
 * written. A length of 0 is EINVAL, one above STATE_BYTES_MAX is EFBIG. Both ends that
 * the program gets block. Nothing but the bytes of the file is ever written to standard
 * output, and nothing to standard error.
 *
 * The exit status is 0 when the step was done, else an errno value (EIO for one above
 * 125): ENOENT when there is no file, EPERM when it or its directory is not root's alone
 * to write. What came from a read is the whole file only when the status is 0. When the
 * program was killed by a signal the file is the old or the new one; launchd has to reap
 * it before it starts another write of the same file.
 */

#include "state_file.h"
#include "state_file_ops.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The host suite sets another one. */
#ifndef STATE_PARENT
#define STATE_PARENT "/private/var/db"
#endif
#define STATE_DIRECTORY "com.apple.xpc.launchd"
#define STATE_BYTES_MAX (1024u * 1024u) /* OVERRIDES_BYTES_MAX of overrides.h */
#define LENGTH_BYTES 8

static bool name_allowed(const char *name)
{
    static const char start[] = "disabled.";
    static const char end[] = "plist";
    uint64_t uid = 0;
    size_t digits = 0;

    if (strncmp(name, start, sizeof(start) - 1) != 0) {
        return false;
    }
    name += sizeof(start) - 1;
    if (strcmp(name, end) == 0) {
        return true;
    }
    for (; name[digits] >= '0' && name[digits] <= '9'; digits++) {
        uid = uid * 10 + (uint64_t)(name[digits] - '0');
        /* The last uid means "no user". */
        if (uid >= UINT32_MAX || (digits > 0 && name[0] == '0')) {
            return false;
        }
    }
    return digits != 0 && name[digits] == '.' && strcmp(name + digits + 1, end) == 0;
}

/* Up to length bytes, fewer only at the end of the input. */
static int input_read(unsigned char *bytes, size_t length, size_t *got)
{
    *got = 0;
    while (*got < length) {
        ssize_t n = read(STDIN_FILENO, bytes + *got, length - *got);

        if (n == 0) {
            break;
        }
        if (n > 0) {
            *got += (size_t)n;
        }
        else if (errno != EINTR) {
            return errno;
        }
    }
    return 0;
}

static int input_take(unsigned char **bytes, size_t *length)
{
    unsigned char header[LENGTH_BYTES];
    uint64_t want = 0;
    size_t got;
    int error = input_read(header, sizeof(header), &got);

    if (error != 0 || got != sizeof(header)) {
        return error != 0 ? error : EPIPE;
    }
    for (size_t i = 0; i < sizeof(header); i++) {
        want = want << 8 | header[i];
    }
    if (want == 0 || want > STATE_BYTES_MAX) {
        return want == 0 ? EINVAL : EFBIG;
    }
    /* Room for one more, to see that no more comes. */
    *bytes = malloc((size_t)want + 1);
    if (*bytes == NULL) {
        return ENOMEM;
    }
    *length = (size_t)want;
    error = input_read(*bytes, (size_t)want + 1, &got);
    if (error == 0 && got != want) {
        error = got < want ? EPIPE : EINVAL;
    }
    return error;
}

static int output_write(const unsigned char *bytes, size_t length)
{
    while (length != 0) {
        ssize_t n = write(STDOUT_FILENO, bytes, length);

        if (n >= 0) {
            bytes += n;
            length -= (size_t)n;
        }
        else if (errno != EINTR) {
            return errno;
        }
    }
    return 0;
}

static int directory_open(bool make, int *directory)
{
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int parent = open(STATE_PARENT, flags);
    int error = 0;

    if (parent < 0) {
        return errno;
    }
    if (make) {
        if (mkdirat(parent, STATE_DIRECTORY, 0755) == 0) {
            /* A file in a directory that a power cut takes away is not saved. */
            error = state_file_sync(&state_files_system, parent);
            if (error != 0) {
                /* So that the next write does this again. */
                (void)unlinkat(parent, STATE_DIRECTORY, AT_REMOVEDIR);
            }
        }
        else if (errno != EEXIST) {
            error = errno;
        }
    }
    if (error == 0) {
        *directory = openat(parent, STATE_DIRECTORY, flags);
        error = *directory < 0 ? errno : 0;
    }
    (void)close(parent);
    return error;
}

static int file_read(const char *name, bool previous)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    int directory = -1;
    int error = directory_open(false, &directory);

    if (error == 0) {
        error = previous ? state_file_read_previous(&state_files_system, directory, name,
                                                    STATE_BYTES_MAX, &bytes, &length)
                         : state_file_read(&state_files_system, directory, name, STATE_BYTES_MAX,
                                           &bytes, &length);
        (void)close(directory);
    }
    if (error == 0) {
        error = output_write(bytes, length);
    }
    free(bytes);
    return error;
}

static int file_write(const char *name, bool set_aside)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    int directory = -1;
    int error = input_take(&bytes, &length);

    if (error == 0) {
        error = directory_open(true, &directory);
    }
    if (error == 0) {
        error = state_file_write(&state_files_system, directory, name, bytes, length, set_aside);
        (void)close(directory);
    }
    free(bytes);
    return error;
}

int main(int argc, char **argv)
{
    int error = EINVAL;

    (void)umask(022);
    /* A reader that went away is an error like any other. */
    (void)signal(SIGPIPE, SIG_IGN);
    if (argc >= 3 && name_allowed(argv[2])) {
        if (argc == 3 && strcmp(argv[1], "read") == 0) {
            error = file_read(argv[2], false);
        }
        else if (argc == 3 && strcmp(argv[1], "read-previous") == 0) {
            error = file_read(argv[2], true);
        }
        else if (strcmp(argv[1], "write") == 0 &&
                 (argc == 3 || (argc == 4 && strcmp(argv[3], "aside") == 0))) {
            error = file_write(argv[2], argc == 4);
        }
    }
    return state_exit_of_error(error);
}
