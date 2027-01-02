// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What CoreText is on this Mac, seen from a program that links it: its version number,
// the font and text libraries that come loaded with it, which of the publicly
// documented names (../names.h) it exports and from which image, the values of its
// exported constants, and the Core Foundation type and Objective-C class behind one
// object of each CoreText type.

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/runtime.h>

#include "../../probe.h"

#include "../names.h"
#include "../testfont.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static const char *text_of(CFStringRef string, char *buffer, size_t size)
{
    if (string == NULL)
        return "(null)";
    if (!CFStringGetCString(string, buffer, (CFIndex)size, kCFStringEncodingUTF8))
        return "(unconvertible)";
    return buffer;
}

static void release(CFTypeRef object)
{
    if (object != NULL)
        CFRelease(object);
}

// The call is deprecated since macOS 11, and programs still make it.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static void report_version(void)
{
    probe_note("version", "value=0x%08x", (unsigned)CTGetCoreTextVersion());
}
#pragma clang diagnostic pop

static void report_images(void)
{
    static const char *const words[] = {
        "Font", "Text", "CoreGraphics", "ATS", "libFontParser", "FontServices", "harfbuzz",
    };

    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *const path = _dyld_get_image_name(i);
        if (path == NULL)
            continue;
        for (size_t w = 0; w < COUNT(words); w++) {
            if (strstr(path, words[w]) != NULL) {
                probe_note("image", "path=%s", path);
                break;
            }
        }
    }
}

// The file name of the image that holds an address, which tells a CoreText export from
// one that another library provides under the same name.
static const char *image_of(const void *address)
{
    Dl_info info;

    if (dladdr(address, &info) == 0 || info.dli_fname == NULL)
        return "(unknown)";
    const char *const slash = strrchr(info.dli_fname, '/');
    return slash != NULL ? slash + 1 : info.dli_fname;
}

static void report_exports(const char *const *names, size_t count, const char *kind)
{
    for (size_t i = 0; i < count; i++) {
        const void *const address = dlsym(RTLD_DEFAULT, names[i]);
        probe_note("export", "name=%s present=%d kind=%s image=%s", names[i], address != NULL, kind,
                   address != NULL ? image_of(address) : "-");
    }
}

static void report_constants(void)
{
    char buffer[512];

    for (size_t i = 0; i < COUNT(coretext_string_constant_names); i++) {
        const CFStringRef *const address = dlsym(RTLD_DEFAULT, coretext_string_constant_names[i]);
        if (address != NULL)
            probe_note("constant", "name=%s value=%s", coretext_string_constant_names[i],
                       text_of(*address, buffer, sizeof(buffer)));
    }
    for (size_t i = 0; i < COUNT(coretext_number_constant_names); i++) {
        const CGFloat *const address = dlsym(RTLD_DEFAULT, coretext_number_constant_names[i]);
        if (address != NULL)
            probe_note("constant", "name=%s number=%.17g", coretext_number_constant_names[i],
                       (double)*address);
    }
}

static void report_type(const char *name, CFTypeID type)
{
    char buffer[256];
    CFStringRef description = CFCopyTypeIDDescription(type);

    probe_note("type", "name=%s description=%s", name,
               text_of(description, buffer, sizeof(buffer)));
    release(description);
}

static void report_types(void)
{
    report_type("CTFont", CTFontGetTypeID());
    report_type("CTFontDescriptor", CTFontDescriptorGetTypeID());
    report_type("CTFontCollection", CTFontCollectionGetTypeID());
    report_type("CTLine", CTLineGetTypeID());
    report_type("CTRun", CTRunGetTypeID());
    report_type("CTFrame", CTFrameGetTypeID());
    report_type("CTFramesetter", CTFramesetterGetTypeID());
    report_type("CTTypesetter", CTTypesetterGetTypeID());
    report_type("CTParagraphStyle", CTParagraphStyleGetTypeID());
    report_type("CTTextTab", CTTextTabGetTypeID());
    report_type("CTGlyphInfo", CTGlyphInfoGetTypeID());
    report_type("CTRunDelegate", CTRunDelegateGetTypeID());
    report_type("CTRubyAnnotation", CTRubyAnnotationGetTypeID());
}

// class: the Objective-C class of one object, and the description of its CF type.
static void report_class(const char *kind, CFTypeRef object)
{
    char buffer[256];

    if (object == NULL) {
        probe_note("class", "kind=%s object=null", kind);
        return;
    }
    CFStringRef description = CFCopyTypeIDDescription(CFGetTypeID(object));
    probe_note("class", "kind=%s name=%s type=%s", kind, object_getClassName((id)object),
               text_of(description, buffer, sizeof(buffer)));
    release(description);
}

static void delegate_release(void *context)
{
    (void)context;
}

static CGFloat delegate_metric(void *context)
{
    (void)context;
    return 1.0;
}

static void report_classes(void)
{
    CTFontRef font = testfont_font(NULL, 12.0);
    if (font == NULL) {
        probe_note("font", "status=refused");
        font = CTFontCreateWithName(CFSTR("Helvetica"), 12.0, NULL);
    }
    else {
        probe_note("font", "status=created");
    }
    must(font != NULL, "a font");

    CTFontDescriptorRef descriptor = CTFontCopyFontDescriptor(font);
    CFArrayRef descriptors = descriptor != NULL
                                 ? CFArrayCreate(kCFAllocatorDefault, (const void **)&descriptor, 1,
                                                 &kCFTypeArrayCallBacks)
                                 : NULL;
    CTFontCollectionRef collection =
        descriptors != NULL ? CTFontCollectionCreateWithFontDescriptors(descriptors, NULL) : NULL;

    const void *keys[] = {kCTFontAttributeName};
    const void *values[] = {font};
    CFDictionaryRef attributes =
        CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                           &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef string =
        CFAttributedStringCreate(kCFAllocatorDefault, CFSTR("AV"), attributes);
    must(string != NULL, "an attributed string");
    CTLineRef line = CTLineCreateWithAttributedString(string);
    CFArrayRef runs = line != NULL ? CTLineGetGlyphRuns(line) : NULL;
    CTRunRef run = runs != NULL && CFArrayGetCount(runs) > 0
                       ? (CTRunRef)CFArrayGetValueAtIndex(runs, 0)
                       : NULL;
    CTTypesetterRef typesetter = CTTypesetterCreateWithAttributedString(string);
    CTFramesetterRef framesetter = CTFramesetterCreateWithAttributedString(string);
    CGPathRef path = CGPathCreateWithRect(CGRectMake(0.0, 0.0, 200.0, 100.0), NULL);
    CTFrameRef frame = framesetter != NULL && path != NULL
                           ? CTFramesetterCreateFrame(framesetter, CFRangeMake(0, 0), path, NULL)
                           : NULL;
    CTParagraphStyleRef style = CTParagraphStyleCreate(NULL, 0);
    CTTextTabRef tab = CTTextTabCreate(kCTTextAlignmentLeft, 10.0, NULL);
    CTGlyphInfoRef info = CTGlyphInfoCreateWithGlyph(TESTFONT_GLYPH_A, font, CFSTR("A"));
    const CTRunDelegateCallbacks callbacks = {
        kCTRunDelegateCurrentVersion,
        delegate_release,
        delegate_metric,
        delegate_metric,
        delegate_metric,
    };
    CTRunDelegateRef delegate = CTRunDelegateCreate(&callbacks, NULL);
    CFStringRef ruby[kCTRubyPositionCount] = {CFSTR("a"), NULL, NULL, NULL};
    CTRubyAnnotationRef annotation =
        CTRubyAnnotationCreate(kCTRubyAlignmentAuto, kCTRubyOverhangAuto, 0.5, ruby);

    report_class("font", font);
    report_class("descriptor", descriptor);
    report_class("collection", collection);
    report_class("line", line);
    report_class("run", run);
    report_class("frame", frame);
    report_class("framesetter", framesetter);
    report_class("typesetter", typesetter);
    report_class("paragraph-style", style);
    report_class("text-tab", tab);
    report_class("glyph-info", info);
    report_class("run-delegate", delegate);
    report_class("ruby-annotation", annotation);

    release(annotation);
    release(delegate);
    release(info);
    release(tab);
    release(style);
    release(frame);
    release(path);
    release(framesetter);
    release(typesetter);
    release(line);
    release(string);
    release(attributes);
    release(collection);
    release(descriptors);
    release(descriptor);
    release(font);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    report_version();
    report_types();
    report_classes();
    report_images();
    report_exports(coretext_function_names, COUNT(coretext_function_names), "function");
    report_exports(coretext_string_constant_names, COUNT(coretext_string_constant_names), "data");
    report_exports(coretext_number_constant_names, COUNT(coretext_number_constant_names), "data");
    report_constants();
    return 0;
}
