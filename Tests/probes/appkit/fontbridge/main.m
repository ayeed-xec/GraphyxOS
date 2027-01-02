// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/fontbridge: which Objective-C class a CTFont and a CTFontDescriptor have before and
// after AppKit (and with it UIFoundation) is loaded, and what NSFont's own objects are. This
// program links CoreText and Foundation only and loads AppKit itself, half way. Class names
// come from the runtime's public functions. It also asks, each in a process of its own, what
// CoreText's functions do with an object of a subclass of NSFont that CoreText did not make.

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <spawn.h>

#include "../../probe.h"

__asm__(".linker_option \"-framework\", \"CoreText\"");

extern char **environ;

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

// A font class that CoreText did not make: a subclass of NSFont made at run time, whose
// pointSize and ascender answer values no real font has. Each override counts its calls, so
// the lines show whether CoreText's functions send messages to such an object, and which.
static int size_calls;
static int ascent_calls;

static CGFloat odd_size(id self, SEL command)
{
    (void)self;
    (void)command;
    size_calls++;
    return 77.25;
}

static CGFloat odd_ascent(id self, SEL command)
{
    (void)self;
    (void)command;
    ascent_calls++;
    return 33.5;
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

// NSFont's own objects and CoreText's calls on them, in a process where AppKit is loaded before
// CoreText makes its first font. In the other order macOS 26.6.2 ends the program at
// systemFontOfSize: (CTFont's class was settled without UIFoundation).
static int appkit_first_child(void)
{
    alarm(30);
    void *handle = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW);
    probe_note("load", "when=appkit-first AppKit=%s", handle != NULL ? "loaded" : "failed");
    probe_note("type-id", "when=appkit-first CTFont=%lu CTFontDescriptor=%lu",
               (unsigned long)CTFontGetTypeID(), (unsigned long)CTFontDescriptorGetTypeID());
    id early_font = CFBridgingRelease(CTFontCreateWithName(CFSTR("Helvetica"), 13, NULL));
    id descriptor =
        CFBridgingRelease(CTFontDescriptorCreateWithNameAndSize(CFSTR("Helvetica"), 13));
    id ui = CFBridgingRelease(CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 13, NULL));
    chain("appkit-first", "CTFont", early_font);
    chain("appkit-first", "CTFontDescriptor", descriptor);
    chain("appkit-first", "CTFont-ui-system", ui);
    Class font_class = NSClassFromString(@"NSFont");
    if (font_class == Nil) {
        probe_note("nsfont", "class=absent");
        return 0;
    }
    SEL system = NSSelectorFromString(@"systemFontOfSize:");
    SEL named = NSSelectorFromString(@"fontWithName:size:");
    SEL descriptor_of = NSSelectorFromString(@"fontDescriptor");
    id ns_system = ((id(*)(id, SEL, CGFloat))objc_msgSend)(font_class, system, (CGFloat)13);
    id ns_named =
        ((id(*)(id, SEL, id, CGFloat))objc_msgSend)(font_class, named, @"Helvetica", (CGFloat)13);
    chain("appkit-first", "NSFont-system", ns_system);
    chain("appkit-first", "NSFont-named", ns_named);
    if (ns_named != nil) {
        id ns_descriptor = ((id(*)(id, SEL))objc_msgSend)(ns_named, descriptor_of);
        chain("appkit-first", "NSFontDescriptor-of-NSFont", ns_descriptor);
        // The same object asked as a CTFont: CoreText's calls on an NSFont.
        CTFontRef as_ct = (__bridge CTFontRef)ns_named;
        CFStringRef name = CTFontCopyPostScriptName(as_ct);
        probe_note("cast", "NSFont-as-CTFont size=%g name-length=%ld type-id=%lu same-as-early=%d",
                   CTFontGetSize(as_ct), name != NULL ? (long)CFStringGetLength(name) : -1L,
                   (unsigned long)CFGetTypeID(as_ct), ns_named == early_font);
        if (name != NULL)
            CFRelease(name);
    }
    probe_note("size", "NSFont-instance=%zu NSFontDescriptor-instance=%zu",
               class_getInstanceSize(font_class),
               class_getInstanceSize(NSClassFromString(@"NSFontDescriptor")));
    return 0;
}

// One question in a process of its own, since any of them may end it. "made" is how the
// object came to be: "alloc" is the subclass's bare allocation, "named" is what the subclass
// answers to fontWithName:size:.
static int subclass_child(const char *made, const char *step)
{
    quiet_signals();
    alarm(30);
    if (dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW) == NULL) {
        probe_note("subclass", "made=%s step=%s AppKit=failed", made, step);
        return 0;
    }
    Class font_class = NSClassFromString(@"NSFont");
    Class odd = font_class != Nil ? objc_allocateClassPair(font_class, "ProbeOddFont", 0) : Nil;
    if (odd == Nil) {
        probe_note("subclass", "made=%s step=%s class=not-made", made, step);
        return 0;
    }
    class_addMethod(odd, NSSelectorFromString(@"pointSize"), (IMP)odd_size, "d@:");
    class_addMethod(odd, NSSelectorFromString(@"ascender"), (IMP)odd_ascent, "d@:");
    objc_registerClassPair(odd);

    id font = nil;
    if (strcmp(made, "alloc") == 0)
        font = ((id(*)(id, SEL))objc_msgSend)(odd, NSSelectorFromString(@"alloc"));
    else
        font = ((id(*)(id, SEL, id, CGFloat))objc_msgSend)(
            odd, NSSelectorFromString(@"fontWithName:size:"), @"Helvetica", (CGFloat)13);
    if (font == nil) {
        probe_note("subclass", "made=%s step=%s object=nil", made, step);
        _exit(0);
    }
    // A line before the call, so that a call which ends the process is still seen.
    probe_note("subclass", "made=%s step=%s stage=calling", made, step);
    if (strcmp(step, "class") == 0) {
        chain("subclass", made, font);
    }
    else if (strcmp(step, "size") == 0) {
        CGFloat size = CTFontGetSize((__bridge CTFontRef)font);
        probe_note("subclass", "made=%s step=size value=%g pointSize-calls=%d ascender-calls=%d",
                   made, size, size_calls, ascent_calls);
    }
    else if (strcmp(step, "ascent") == 0) {
        CGFloat ascent = CTFontGetAscent((__bridge CTFontRef)font);
        probe_note("subclass", "made=%s step=ascent value=%g pointSize-calls=%d ascender-calls=%d",
                   made, ascent, size_calls, ascent_calls);
    }
    else if (strcmp(step, "glyphs") == 0) {
        UniChar characters[2] = {'A', 'g'};
        CGGlyph glyphs[2] = {0, 0};
        bool all = CTFontGetGlyphsForCharacters((__bridge CTFontRef)font, characters, glyphs, 2);
        probe_note("subclass",
                   "made=%s step=glyphs all=%d both-found=%d pointSize-calls=%d ascender-calls=%d",
                   made, all, glyphs[0] != 0 && glyphs[1] != 0, size_calls, ascent_calls);
    }
    else if (strcmp(step, "name") == 0) {
        CFStringRef name = CTFontCopyPostScriptName((__bridge CTFontRef)font);
        probe_note("subclass", "made=%s step=name length=%ld pointSize-calls=%d ascender-calls=%d",
                   made, name != NULL ? (long)CFStringGetLength(name) : -1L, size_calls,
                   ascent_calls);
    }
    // No release of an object that may never have been set up.
    _exit(0);
}

static void subclass(const char *work)
{
    char self[4096];
    uint32_t room = sizeof(self);
    if (_NSGetExecutablePath(self, &room) != 0) {
        probe_note("subclass", "self=not-found");
        return;
    }
    static const char *const makes[] = {"alloc", "named"};
    static const char *const steps[] = {"class", "size", "ascent", "glyphs", "name"};
    for (size_t m = 0; m < sizeof(makes) / sizeof(makes[0]); m++) {
        for (size_t s = 0; s < sizeof(steps) / sizeof(steps[0]); s++) {
            char *const arguments[] = {self,
                                       (char *)(uintptr_t)work,
                                       "--subclass",
                                       (char *)(uintptr_t)makes[m],
                                       (char *)(uintptr_t)steps[s],
                                       NULL};
            pid_t child;
            fflush(stdout);
            if (posix_spawn(&child, self, NULL, NULL, arguments, environ) != 0) {
                probe_note("subclass", "made=%s step=%s spawn=failed", makes[m], steps[s]);
                continue;
            }
            int status = 0;
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
            }
            probe_note("subclass", "made=%s step=%s child-exit=%d child-signal=%d", makes[m],
                       steps[s], WIFEXITED(status) ? WEXITSTATUS(status) : -1, signal_of(status));
        }
    }
}

static void appkit_first(const char *work)
{
    char self[4096];
    uint32_t room = sizeof(self);
    if (_NSGetExecutablePath(self, &room) != 0)
        return;
    char *const arguments[] = {self, (char *)(uintptr_t)work, "--appkit-first", NULL};
    pid_t child;
    fflush(stdout);
    if (posix_spawn(&child, self, NULL, NULL, arguments, environ) != 0) {
        probe_note("appkit-first", "spawn=failed");
        return;
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    probe_note("appkit-first", "child-exit=%d child-signal=%d",
               WIFEXITED(status) ? WEXITSTATUS(status) : -1, signal_of(status));
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[2], "--appkit-first") == 0) {
        @autoreleasepool {
            return appkit_first_child();
        }
    }
    if (argc == 5 && strcmp(argv[2], "--subclass") == 0) {
        @autoreleasepool {
            return subclass_child(argv[3], argv[4]);
        }
    }
    @autoreleasepool {
        probe_enter(argc, argv);
        subclass(argv[1]);
        appkit_first(argv[1]);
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
    }
    return 0;
}
