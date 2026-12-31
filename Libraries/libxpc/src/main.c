// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/* xpc_main(): the program of an XPC service (ADR-261). */

#include <bootstrap_priv.h>
#include <stdio.h>
#include <unistd.h>

#include "bundles.h"
#include "image.h"
#include "internal.h"

/* For a program that cannot be a service: one line, then abort(). */
__attribute__((format(printf, 1, 2))) static _Noreturn void refuse(const char *format, ...)
{
    char line[512] = "xpc_main: ";
    size_t length = strlen(line);
    va_list arguments;
    int added;

    va_start(arguments, format);
    added = vsnprintf(line + length, sizeof(line) - length - 1, format, arguments);
    va_end(arguments);
    if (added > 0) {
        length = strlen(line);
    }
    line[length++] = '\n';
    (void)!write(STDERR_FILENO, line, length);
    abort();
}

/* Whether RunLoopType in the program's own Info.plist is NSRunLoop. */
static bool wants_run_loop(void)
{
    bundle_path_t bundle;
    xpc_object_t info;
    const char *type;
    bool wanted;

    if (!xpc_bundle_main(bundle)) {
        return false;
    }
    if (xpc_bundle_copy_info(bundle, &info) == XPC_BUNDLE_SHORTAGE) {
        refuse("out of memory or file descriptors");
    }
    type = xpc_dictionary_get_string(xpc_dictionary_get_value(info, "XPCService"), "RunLoopType");
    wanted = type != NULL && strcmp(type, "NSRunLoop") == 0;
    xpc_release(info);
    return wanted;
}

void xpc_main(xpc_connection_handler_t handler)
{
    const char *name = getenv("XPC_SERVICE_NAME");
    void (*run_loop)(void) = NULL;
    xpc_connection_t listener;
    kern_return_t kr;

    if (name == NULL || name[0] == '\0') {
        refuse("XPC_SERVICE_NAME is not set: launchd did not start this program");
    }
    if (wants_run_loop()) {
        run_loop = xpc_run_loop_function();
        if (run_loop == NULL) {
            refuse("%s: RunLoopType is NSRunLoop, but CoreFoundation is not loaded", name);
        }
    }
    kr = xpc_connection_create_service(name, dispatch_get_main_queue(), &listener);
    if (kr != KERN_SUCCESS) {
        refuse("%s: launchd refused the check-in: %s", name, bootstrap_strerror(kr));
    }
    xpc_connection_set_event_handler(listener, ^(xpc_object_t event) {
      if (xpc_get_type(event) != XPC_TYPE_CONNECTION) {
          refuse("the service's port is gone");
      }
      handler(event);
    });
    xpc_connection_resume(listener);
    if (run_loop == NULL) {
        dispatch_main();
    }
    /* It returns when someone stops the run loop, and the service goes on. */
    for (;;) {
        run_loop();
    }
}
