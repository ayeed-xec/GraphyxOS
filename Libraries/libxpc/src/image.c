// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "image.h"

#include <dlfcn.h>
#include <libproc.h>
#include <mach-o/dyld_priv.h>
#include <unistd.h>

#include "bundles.h"

#define CORE_FOUNDATION                                                                            \
    "/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation"

bool xpc_program_path(char out[PATH_MAX])
{
    int length = proc_pidpath(getpid(), out, PATH_MAX);

    if (length <= 0 || length >= PATH_MAX) {
        return false;
    }
    out[length] = '\0';
    return true;
}

static void images_loaded(unsigned int count, const struct mach_header *headers[],
                          const char *paths[])
{
    (void)headers;
    for (unsigned int i = 0; i < count; i++) {
        if (paths[i] != NULL) {
            xpc_bundles_note_image(paths[i]);
        }
    }
}

void xpc_images_watch(void)
{
    /* dyld first calls the function for the images it has and then, under
     * another lock, notes it for later ones. The second call reports an image
     * that another thread loaded in between. */
    _dyld_register_for_bulk_image_loads(images_loaded);
    _dyld_register_for_bulk_image_loads(images_loaded);
}

void (*xpc_run_loop_function(void))(void)
{
    /* The library itself and not RTLD_DEFAULT, which does not see one loaded
     * with RTLD_LOCAL and would take the name from any other image. */
    void *library = dlopen(CORE_FOUNDATION, RTLD_LAZY | RTLD_NOLOAD);

    return library != NULL ? (void (*)(void))dlsym(library, "CFRunLoopRun") : NULL;
}
