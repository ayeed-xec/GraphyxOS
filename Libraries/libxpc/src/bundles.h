// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef XPC_BUNDLES_H
#define XPC_BUNDLES_H

#include <xpc/base.h>

#include "bootstrap_protocol_types.h"

/*
 * The XPC services in the program's own bundle and in the frameworks it has
 * loaded, by their CFBundleIdentifier (Docs/spec/libxpc.md, "Service
 * bundles"). Nothing here is a security check: launchd's xpcproxy does those.
 */

enum xpc_bundle_search {
    XPC_BUNDLE_FOUND,
    XPC_BUNDLE_NONE,
    /* The process ran out of memory or descriptors; the next search goes on. */
    XPC_BUNDLE_SHORTAGE,
};

/* The canonical path of the bundle whose identifier is `name`. */
enum xpc_bundle_search xpc_bundle_find(const char *name, bundle_path_t path);

/* Notes an image; its framework is looked at by the next search. */
void xpc_bundles_note_image(const char *path);

/* The bundle's Contents/Info.plist, which the caller releases; NONE if there is
 * none that is a dictionary. */
enum xpc_bundle_search xpc_bundle_copy_info(const char *bundle, xpc_object_t *info);

/* The bundle whose main program this process runs. */
bool xpc_bundle_main(bundle_path_t path);

void xpc_bundles_fork_child(void);

#endif
