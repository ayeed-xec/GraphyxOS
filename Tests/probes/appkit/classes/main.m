// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/classes: which image AppKit is, which classes that image defines, their
// superclasses and sizes, and in which image the classes are that AppKit's public
// headers declare but another library may own. Names come from the Objective-C
// runtime's public functions; no method is listed and no code is read.

#include "../ak.h"

#include <mach-o/dyld.h>
#include <objc/runtime.h>

static const char *base(const char *path)
{
    const char *slash = path != NULL ? strrchr(path, '/') : NULL;
    return slash != NULL ? slash + 1 : (path != NULL ? path : "none");
}

static const char *appkit_image(void)
{
    return class_getImageName([NSApplication class]);
}

static void image(void)
{
    const char *path = appkit_image();
    probe_note("image", "path=%s", path != NULL ? path : "none");
    // The libraries AppKit's own classes come from, by the classes documented as AppKit's
    // that are most likely to live elsewhere.
    NSArray<NSString *> *names = @[
        @"NSFont",
        @"NSFontDescriptor",
        @"NSColor",
        @"NSImage",
        @"NSLayoutManager",
        @"NSTextStorage",
        @"NSTextContainer",
        @"NSParagraphStyle",
        @"NSTextLayoutManager",
        @"NSTextContentStorage",
        @"NSTextAttachment",
        @"NSShadow",
        @"NSStringDrawingContext",
        @"NSLayoutConstraint",
        @"NSLayoutAnchor",
        @"NSCollectionViewLayout",
        @"NSDataAsset",
        @"NSTextList",
        @"NSTextTab",
        @"NSTextBlock",
        @"NSCursor",
        @"NSPasteboard",
        @"NSWorkspace",
        @"NSRunningApplication",
        @"NSOpenPanel",
        @"NSSavePanel",
        @"NSPrintInfo",
        @"NSSpellChecker",
        @"NSAccessibilityElement",
        @"NSDiffableDataSourceSnapshot",
        @"NSUserInterfaceCompressionOptions"
    ];
    for (NSString *name in names) {
        Class c = NSClassFromString(name);
        probe_note("owner", "class=%s image=%s", name.UTF8String,
                   c != Nil ? base(class_getImageName(c)) : "absent");
    }
}

static void classes(void)
{
    const char *path = appkit_image();
    unsigned int count = 0;
    const char **names = path != NULL ? objc_copyClassNamesForImage(path, &count) : NULL;
    unsigned int public_count = 0;

    for (unsigned int i = 0; i < count; i++) {
        const char *name = names[i];
        Class c = objc_getClass(name);
        Class super = c != Nil ? class_getSuperclass(c) : Nil;
        // A leading underscore marks a class that is not public; it is counted, not named.
        if (name[0] == '_')
            continue;
        public_count++;
        probe_note("class", "name=%s super=%s super-image=%s instance-size=%zu", name,
                   super != Nil ? class_getName(super) : "none",
                   super != Nil ? base(class_getImageName(super)) : "none",
                   c != Nil ? class_getInstanceSize(c) : (size_t)0);
    }
    probe_note("class-count", "all=%u named=%u underscored=%u", count, public_count,
               count - public_count);
    free(names);
}

// The libraries AppKit is linked with, as the loader lists them: names only.
static void images(void)
{
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name != NULL && strncmp(name, "/System/Library/", 16) == 0)
            probe_note("loaded", "image=%s", name);
    }
    probe_note("loaded-count", "images=%u", count);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        ak_start(argc, argv);
        image();
        classes();
        images();
    }
    return 0;
}
