// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/layoutlink: how Foundation and CoreAutoLayout are joined. Programs bind the layout
// classes from Foundation, and the classes' image is CoreAutoLayout (ADR-1005). This program
// links Foundation and nothing above it, and says whether CoreAutoLayout is loaded before
// main, after a layout class is asked for by name, and by which kind of link the two name
// each other. It reads load commands of images the loader has in memory: names and kinds.

#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>

#include "../../probe.h"

static bool ends_with(const char *text, const char *end)
{
    size_t length = strlen(text), tail = strlen(end);
    return length >= tail && strcmp(text + length - tail, end) == 0;
}

static const struct mach_header *image(const char *end)
{
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name != NULL && ends_with(name, end))
            return _dyld_get_image_header(i);
    }
    return NULL;
}

static void loaded(const char *when)
{
    probe_note("loaded",
               "when=%s Foundation=%d CoreAutoLayout=%d UIFoundation=%d AppKit=%d images=%u", when,
               image("/Foundation") != NULL, image("/CoreAutoLayout") != NULL,
               image("/UIFoundation") != NULL, image("/AppKit") != NULL, _dyld_image_count());
}

static const char *kind_of(uint32_t command)
{
    switch (command) {
    case LC_LOAD_DYLIB:
        return "load";
    case LC_LOAD_WEAK_DYLIB:
        return "weak";
    case LC_REEXPORT_DYLIB:
        return "reexport";
    case LC_LOAD_UPWARD_DYLIB:
        return "upward";
    case LC_LAZY_LOAD_DYLIB:
        return "lazy";
    default:
        return NULL;
    }
}

// How `from` names `to`. Newer links carry flags after the usual fields, marked by a fixed
// number where the time stamp was (struct dylib_use_command of the public loader.h: 1 weak,
// 2 re-export, 4 upward, 8 delayed). Both are printed as they stand, so that this builds
// with an older SDK too.
static void link_between(const char *from, const char *to)
{
    const struct mach_header *header = image(from);
    if (header == NULL || header->magic != MH_MAGIC_64) {
        probe_note("link", "from=%s to=%s from-not-loaded", from + 1, to + 1);
        return;
    }
    const char *at = (const char *)header + sizeof(struct mach_header_64);
    unsigned found = 0;
    for (uint32_t i = 0; i < header->ncmds; i++) {
        struct dylib_command command;
        struct load_command head;
        memcpy(&head, at, sizeof(head));
        const char *kind = kind_of(head.cmd);
        if (kind != NULL && head.cmdsize >= sizeof(command)) {
            memcpy(&command, at, sizeof(command));
            uint32_t offset = command.dylib.name.offset;
            if (offset < head.cmdsize && ends_with(at + offset, to)) {
                uint32_t flags = 0;
                bool has_flags = offset >= sizeof(command) + sizeof(flags);
                if (has_flags)
                    memcpy(&flags, at + sizeof(command), sizeof(flags));
                probe_note("link", "from=%s to=%s kind=%s stamp=%#x has-flags=%d flags=%#x",
                           from + 1, to + 1, kind, command.dylib.timestamp, has_flags, flags);
                found++;
            }
        }
        at += head.cmdsize;
    }
    probe_note("link-count", "from=%s to=%s found=%u", from + 1, to + 1, found);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        // Foundation is used, so that no linker setting drops it.
        probe_note("start", "foundation-class=%s", class_getName([NSUUID class]));
        loaded("main");
        link_between("/Foundation", "/CoreAutoLayout");

        static const char *const names[] = {"NSLayoutConstraint", "NSLayoutAnchor",
                                            "NSLayoutDimension"};
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            Class found = objc_getClass(names[i]);
            const char *path = found != Nil ? class_getImageName(found) : NULL;
            probe_note("class", "name=%s found=%d image=%s", names[i], found != Nil,
                       path != NULL ? path : "none");
        }
        loaded("classes-asked-by-name");

        // The symbol a program binds, looked up in Foundation itself.
        void *foundation = dlopen("/System/Library/Frameworks/Foundation.framework/Foundation",
                                  RTLD_LAZY | RTLD_NOLOAD);
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            char symbol[64];
            snprintf(symbol, sizeof(symbol), "OBJC_CLASS_$_%s", names[i]);
            probe_note("symbol", "name=%s handle=%d in-foundation=%d", symbol, foundation != NULL,
                       foundation != NULL && dlsym(foundation, symbol) != NULL);
        }
        loaded("symbols-asked");
        link_between("/CoreAutoLayout", "/Foundation");
    }
    return 0;
}
