// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/fontbridge: which Objective-C class a CTFont and a CTFontDescriptor have before and
// after AppKit (and with it UIFoundation) is loaded, and what NSFont's own objects are. This
// program links CoreText and Foundation only and loads AppKit itself, half way. Class names
// come from the runtime's public functions.

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include "../../probe.h"

__asm__(".linker_option \"-framework\", \"CoreText\"");

static const char *base(const char *path)
{
    const char *slash = path != NULL ? strrchr(path, '/') : NULL;
    return slash != NULL ? slash + 1 : (path != NULL ? path : "none");
}

static bool loaded(const char *framework)
{
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name != NULL && strcmp(base(name), framework) == 0)
            return true;
    }
    return false;
}

static void images(const char *when)
{
    probe_note("image", "when=%s AppKit=%d UIFoundation=%d CoreText=%d", when, loaded("AppKit"),
               loaded("UIFoundation"), loaded("CoreText"));
}

// The class of an object and the classes above it, with the image of each.
static void chain(const char *when, const char *what, id object)
{
    char line[512] = "";
    size_t used = 0;
    for (Class c = object_getClass(object); c != Nil && used < sizeof(line) - 1;
         c = class_getSuperclass(c)) {
        int n = snprintf(line + used, sizeof(line) - used, "%s%s(%s)", used > 0 ? ">" : "",
                         class_getName(c), base(class_getImageName(c)));
        if (n < 0 || (size_t)n >= sizeof(line) - used)
            break;
        used += (size_t)n;
    }
    Class font = NSClassFromString(@"NSFont");
    Class descriptor = NSClassFromString(@"NSFontDescriptor");
    probe_note("class",
               "when=%s object=%s chain=%s type-id=%lu is-NSFont=%d is-NSFontDescriptor=%d", when,
               what, line, (unsigned long)CFGetTypeID((__bridge CFTypeRef)object),
               font != Nil && [object isKindOfClass:font],
               descriptor != Nil && [object isKindOfClass:descriptor]);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        images("before");
        probe_note("type-id", "CTFont=%lu CTFontDescriptor=%lu", (unsigned long)CTFontGetTypeID(),
                   (unsigned long)CTFontDescriptorGetTypeID());

        // A font every Mac has, by its PostScript name; no system font's own name is needed.
        id early_font = CFBridgingRelease(CTFontCreateWithName(CFSTR("Helvetica"), 13, NULL));
        id early_descriptor =
            CFBridgingRelease(CTFontDescriptorCreateWithNameAndSize(CFSTR("Helvetica"), 13));
        id early_ui =
            CFBridgingRelease(CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 13, NULL));
        chain("before", "CTFont", early_font);
        chain("before", "CTFontDescriptor", early_descriptor);
        chain("before", "CTFont-ui-system", early_ui);

        void *handle = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW);
        probe_note("load", "AppKit=%s", handle != NULL ? "loaded" : "failed");
        images("after");

        chain("after", "CTFont-made-before", early_font);
        chain("after", "CTFontDescriptor-made-before", early_descriptor);
        id late_font = CFBridgingRelease(CTFontCreateWithName(CFSTR("Helvetica"), 13, NULL));
        id late_descriptor =
            CFBridgingRelease(CTFontDescriptorCreateWithNameAndSize(CFSTR("Helvetica"), 13));
        chain("after", "CTFont", late_font);
        chain("after", "CTFontDescriptor", late_descriptor);

        Class font_class = NSClassFromString(@"NSFont");
        if (font_class == Nil) {
            probe_note("nsfont", "class=absent");
            return 0;
        }
        SEL system = NSSelectorFromString(@"systemFontOfSize:");
        SEL named = NSSelectorFromString(@"fontWithName:size:");
        SEL descriptor_of = NSSelectorFromString(@"fontDescriptor");
        id ns_system = ((id(*)(id, SEL, CGFloat))objc_msgSend)(font_class, system, (CGFloat)13);
        id ns_named = ((id(*)(id, SEL, id, CGFloat))objc_msgSend)(font_class, named, @"Helvetica",
                                                                  (CGFloat)13);
        chain("after", "NSFont-system", ns_system);
        chain("after", "NSFont-named", ns_named);
        if (ns_named != nil) {
            id ns_descriptor = ((id(*)(id, SEL))objc_msgSend)(ns_named, descriptor_of);
            chain("after", "NSFontDescriptor-of-NSFont", ns_descriptor);
            // The same object asked as a CTFont: CoreText's calls on an NSFont.
            CTFontRef as_ct = (__bridge CTFontRef)ns_named;
            CFStringRef name = CTFontCopyPostScriptName(as_ct);
            probe_note("cast",
                       "NSFont-as-CTFont size=%g name-length=%ld type-id=%lu same-as-early=%d",
                       CTFontGetSize(as_ct), name != NULL ? (long)CFStringGetLength(name) : -1L,
                       (unsigned long)CFGetTypeID(as_ct), ns_named == early_font);
            if (name != NULL)
                CFRelease(name);
        }
        probe_note("size", "NSFont-instance=%zu NSFontDescriptor-instance=%zu",
                   class_getInstanceSize(font_class),
                   class_getInstanceSize(NSClassFromString(@"NSFontDescriptor")));
    }
    return 0;
}
