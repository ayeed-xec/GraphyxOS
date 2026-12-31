// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef XPC_FILES_H
#define XPC_FILES_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * All that libxpc does with files, for the search for service bundles. Each
 * call returns 0 or an errno value.
 */

/* Whether the error says that the process ran out of something, and so nothing
 * about the file. */
bool xpc_error_is_shortage(int error);

/* The path without symbolic links, `.` and `..`. */
int xpc_file_canonical(const char *path, char out[PATH_MAX]);

/* A regular file of at most `limit` bytes. The caller frees `*bytes`. */
int xpc_file_read(const char *path, size_t limit, unsigned char **bytes, size_t *length);

struct xpc_names {
    char **names;
    size_t count;
};

/*
 * The names in a directory that end in `suffix`, in byte order. Looks at no
 * more than `entries` entries and takes no more than `limit` names.
 */
int xpc_directory_names(const char *path, const char *suffix, size_t entries, size_t limit,
                        struct xpc_names *out);
void xpc_names_free(struct xpc_names *names);

bool xpc_has_suffix(const char *string, const char *suffix);

#endif
