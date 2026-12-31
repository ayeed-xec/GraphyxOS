// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef XPC_IMAGE_H
#define XPC_IMAGE_H

#include <limits.h>
#include <stdbool.h>

/* What libxpc asks about the program it is loaded in. */

/* The program's own path, as the kernel has it now: the one launchd's xpcproxy
 * compares a bundle with. */
bool xpc_program_path(char out[PATH_MAX]);

/*
 * Calls xpc_bundles_note_image() with the path of every image loaded now and
 * of each one loaded later. dyld holds its locks during these calls, so the
 * caller must hold none that xpc_bundles_note_image() takes, nor any that an
 * initializer of an image can want.
 */
void xpc_images_watch(void);

/* CFRunLoopRun() when CoreFoundation is loaded, else NULL. */
void (*xpc_run_loop_function(void))(void);

#endif
