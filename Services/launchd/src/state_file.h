/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One small file that is either the old or the new one after any crash. Used by
 * launchd_state, with real system calls behind struct state_files, and by the
 * host suite, which stops it at every step.
 */

#ifndef LAUNCHD_STATE_FILE_H
#define LAUNCHD_STATE_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct state_files; /* openat, fstat, read, write, fsync, renameat, unlinkat: state_file.c */

#define STATE_DIRECTORY_PATH "/private/var/db/com.apple.xpc.launchd"

/*
 * directory is an open directory, name one component. When there is no file of that name,
 * the previous copy is read in its place: a crash can leave only that one. The file must be a
 * regular one of root that group and others cannot write, of at most cap bytes: else EPERM or
 * EFBIG. *bytes is from malloc.
 */
int state_file_read(const struct state_files *files, int directory, const char *name, size_t cap,
                    unsigned char **bytes, size_t *length);
/*
 * The copy that the last write kept, "<name>.previous", under the same rules. For a file
 * that is there and cannot be used.
 */
int state_file_read_previous(const struct state_files *files, int directory, const char *name,
                             size_t cap, unsigned char **bytes, size_t *length);
/*
 * Returns 0 when the new file will survive.
 *
 * Without set_aside the caller has read the old file and it was good, or there is none: it
 * becomes "<name>.previous" in one rename of a second link, before the new file takes the
 * name. After a crash at any step the name is the old or the new file, and the previous one
 * is a file that was good. The write does not fail because no copy could be kept.
 *
 * With set_aside the old file is not a good one: the previous copy stays as it is, and the
 * old file, whatever it is, is kept as "<name>.damaged" if there is a way. What is in the
 * way there and cannot be replaced becomes "<name>.damaged-<16 hex digits>".
 */
int state_file_write(const struct state_files *files, int directory, const char *name,
                     const unsigned char *bytes, size_t length, bool set_aside);

extern const struct state_files state_files_system;

/*
 * The exit status of launchd_state for an error. Those that say something about the file
 * have a number of their own, so that a program that ends with 1 for another reason
 * does not make a file a damaged one.
 */
#define STATE_EXIT_MISSING 200
#define STATE_EXIT_REFUSED 201
#define STATE_EXIT_LARGE 202
#define STATE_EXIT_ERROR_MAX 125 /* any other error is its own status up to here */

int state_exit_of_error(int error);
int state_error_of_exit(int status);

#endif
