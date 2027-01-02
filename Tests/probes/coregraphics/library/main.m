// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks what the CoreGraphics library is as a file: its install name and versions, the
// libraries it links and what they re-export, which of its exported C names the public
// headers of the SDK mention, which header holds each basic type, and which image holds
// the code of a few public functions. Names the public headers do not mention are
// counted by prefix and never printed.

#import <Foundation/Foundation.h>

#include "../../windowserver/macho.h"

#include "../../probe.h"

__asm__(".linker_option \"-framework\", \"CoreGraphics\"");

static const char *const graphics_path =
    "/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics";

static const char *text(NSString *string)
{
    return string != nil ? string.UTF8String : "(null)";
}

static NSString *version_text(uint32_t version)
{
    return [NSString
        stringWithFormat:@"%u.%u.%u", version >> 16, (version >> 8) & 0xff, version & 0xff];
}

static NSString *use_text(const struct dylib_command *command, const char *kind)
{
    const struct dylib_use_command *use = (const struct dylib_use_command *)command;
    if (command->cmd == LC_ID_DYLIB || use->marker != DYLIB_USE_MARKER)
        return @(kind);
    NSMutableArray *parts = [NSMutableArray array];
    if ((use->flags & DYLIB_USE_WEAK_LINK) != 0)
        [parts addObject:@"weak"];
    if ((use->flags & DYLIB_USE_REEXPORT) != 0)
        [parts addObject:@"reexport"];
    if ((use->flags & DYLIB_USE_UPWARD) != 0)
        [parts addObject:@"upward"];
    if ((use->flags & DYLIB_USE_DELAYED_INIT) != 0)
        [parts addObject:@"delayed-init"];
    return parts.count > 0 ? [parts componentsJoinedByString:@"+"] : @"load";
}

typedef void (^link_block)(NSString *kind, NSString *path, uint32_t current, uint32_t compatible);

static void each_link(const struct mach_header_64 *header, link_block block)
{
    const uint8_t *p = (const uint8_t *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const struct load_command *)p;
        const char *kind = command->cmd == LC_ID_DYLIB            ? "id"
                           : command->cmd == LC_LOAD_DYLIB        ? "load"
                           : command->cmd == LC_LOAD_WEAK_DYLIB   ? "weak"
                           : command->cmd == LC_REEXPORT_DYLIB    ? "reexport"
                           : command->cmd == LC_LOAD_UPWARD_DYLIB ? "upward"
                                                                  : NULL;
        if (kind != NULL) {
            const struct dylib_command *library = (const struct dylib_command *)p;
            block(use_text(library, kind), @((const char *)p + library->dylib.name.offset),
                  library->dylib.current_version, library->dylib.compatibility_version);
        }
        p += command->cmdsize;
    }
}

static const struct mach_header_64 *loaded(NSString *path)
{
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *const name = _dyld_get_image_name(i);
        if (name != NULL && strcmp(name, path.UTF8String) == 0)
            return (const struct mach_header_64 *)_dyld_get_image_header(i);
    }
    return NULL;
}

static void report_links(const struct mach_header_64 *graphics)
{
    NSMutableArray *const libraries = [NSMutableArray array];
    each_link(graphics, ^(NSString *kind, NSString *path, uint32_t current, uint32_t compatible) {
      if ([kind isEqual:@"id"]) {
          probe_note("library", "name=%s current=%s compatibility=%s", text(path),
                     text(version_text(current)), text(version_text(compatible)));
          return;
      }
      probe_note("link", "from=CoreGraphics kind=%s built-against=%s name=%s", text(kind),
                 text(version_text(current)), text(path));
      [libraries addObject:path];
    });
    for (NSString *path in libraries) {
        const struct mach_header_64 *const header = loaded(path);
        if (header == NULL) {
            probe_note("dependency", "loaded=0 name=%s", text(path));
            continue;
        }
        NSMutableArray *const reexports = [NSMutableArray array];
        __block NSString *version = @"none";
        __block unsigned count = 0;
        __block BOOL back = NO;
        each_link(header, ^(NSString *kind, NSString *name, uint32_t current, uint32_t compatible) {
          if ([kind isEqual:@"id"]) {
              version = [NSString stringWithFormat:@"%@ compatibility=%@", version_text(current),
                                                   version_text(compatible)];
              return;
          }
          count++;
          back |= [name isEqual:@(graphics_path)];
          if ([kind containsString:@"reexport"])
              [reexports addObject:name.lastPathComponent];
        });
        probe_note("dependency",
                   "loaded=1 name=%s current=%s links=%u links-coregraphics=%d reexports=%s",
                   text(path), text(version), count, back,
                   reexports.count > 0 ? text([reexports componentsJoinedByString:@","]) : "-");
    }
}

// The libraries that the neighbouring frameworks link: their names and nothing else.
static void report_neighbours(void)
{
    NSArray *const neighbours = @[
        @"/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/SkyLight",
        @"/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO",
        @"/System/Library/Frameworks/ColorSync.framework/Versions/A/ColorSync",
        @"/System/Library/Frameworks/CoreText.framework/Versions/A/CoreText",
        @"/System/Library/Frameworks/QuartzCore.framework/Versions/A/QuartzCore"
    ];
    for (NSString *path in neighbours) {
        NSString *const from = path.lastPathComponent;
        intptr_t slide = 0;
        const struct mach_header_64 *const header = macho_image(path.UTF8String, &slide);
        if (header == NULL) {
            probe_note("link", "from=%s loaded=0", text(from));
            continue;
        }
        each_link(header, ^(NSString *kind, NSString *name, uint32_t current, uint32_t compatible) {
          (void)current;
          (void)compatible;
          if (![kind isEqual:@"id"])
              probe_note("link", "from=%s kind=%s name=%s", text(from), text(kind), text(name));
        });
    }
}

static NSString *sdk_path(void)
{
    char path[1024] = "";
    FILE *pipe = popen("/usr/bin/xcrun --show-sdk-path 2>/dev/null", "r");
    must(pipe != NULL, "xcrun");
    char *got = fgets(path, sizeof(path), pipe);
    pclose(pipe);
    must(got != NULL, "sdk path");
    path[strcspn(path, "\n")] = '\0';
    return @(path);
}

static NSString *without_comments(NSString *source)
{
    NSRegularExpression *const comment = [NSRegularExpression
        regularExpressionWithPattern:@"/\\*.*?\\*/|//[^\\n]*"
                             options:NSRegularExpressionDotMatchesLineSeparators
                               error:nil];
    return [comment stringByReplacingMatchesInString:source
                                             options:0
                                               range:NSMakeRange(0, source.length)
                                        withTemplate:@" "];
}

static NSSet *matches(NSString *source, NSString *pattern)
{
    NSMutableSet *const found = [NSMutableSet set];
    NSRegularExpression *const expression =
        [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:nil];
    [expression
        enumerateMatchesInString:source
                         options:0
                           range:NSMakeRange(0, source.length)
                      usingBlock:^(NSTextCheckingResult *match, NSMatchingFlags flags, BOOL *stop) {
                        (void)flags;
                        (void)stop;
                        [found addObject:[source substringWithRange:[match rangeAtIndex:1]]];
                      }];
    return found;
}

static BOOL found_in(NSString *source, NSString *pattern)
{
    NSRegularExpression *const expression =
        [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:nil];
    return [expression numberOfMatchesInString:source
                                       options:0
                                         range:NSMakeRange(0, source.length)] > 0;
}

// A header of the SDK as text without its comments, or nil when there is no such file.
static NSString *header_source(NSString *path)
{
    NSData *const data = [NSData dataWithContentsOfFile:path];
    if (data == nil)
        return nil;
    return without_comments([[NSString alloc] initWithData:data
                                                  encoding:NSISOLatin1StringEncoding]);
}

static BOOL is_c_name(NSString *name)
{
    return [name hasPrefix:@"_"] && ![name hasPrefix:@"__Z"] && ![name hasPrefix:@"___Z"] &&
           ![name hasPrefix:@"_OBJC_"] && ![name hasPrefix:@"_$s"];
}

static NSString *family(NSString *name)
{
    static NSArray *prefixes;
    if (prefixes == nil)
        prefixes = @[
            @"kCGSession",
            @"kCGWindow",
            @"kCGDisplay",
            @"kCGColorSpace",
            @"kCGColor",
            @"kCGImage",
            @"kCGPDF",
            @"kCGFont",
            @"kCGContext",
            @"kCGEvent",
            @"kCGS",
            @"kCG",
            @"kSLS",
            @"kCA",
            @"CGSession",
            @"CGSSpace",
            @"CGSWindow",
            @"CGSEvent",
            @"CGSDisplay",
            @"CGSRegion",
            @"CGSTransaction",
            @"CGSSurface",
            @"CGS",
            @"CGXType",
            @"CGX",
            @"CGContext",
            @"CGColorSpace",
            @"CGColorConversion",
            @"CGColorTransform",
            @"CGColor",
            @"CGPath",
            @"CGImage",
            @"CGFont",
            @"CGGlyph",
            @"CGPDF",
            @"CGPS",
            @"CGDisplay",
            @"CGEvent",
            @"CGWindow",
            @"CGData",
            @"CGBitmap",
            @"CGGradient",
            @"CGShading",
            @"CGPattern",
            @"CGLayer",
            @"CGFunction",
            @"CGRect",
            @"CGPoint",
            @"CGSize",
            @"CGAffineTransform",
            @"CGStyle",
            @"CGSoftMask",
            @"CGRegion",
            @"CGIOSurface",
            @"CGAccess",
            @"CGRender",
            @"CGClip",
            @"CGGState",
            @"CGDash",
            @"CGCMS",
            @"CGType",
            @"CGCF",
            @"CGL",
            @"CGBlt",
            @"CGText",
            @"CGNotification",
            @"CGPreferences",
            @"CGRelease",
            @"CGConfigure",
            @"CGBegin",
            @"CGComplete",
            @"CGCancel",
            @"CGCapture",
            @"CGSet",
            @"CGGet",
            @"CGPost",
            @"CGWarp",
            @"CGCursor",
            @"CGShield",
            @"CGMain",
            @"CGOpenGL",
            @"CGVector",
            @"CG",
            @"SLS",
            @"SL",
            @"CPDF",
            @"PDF",
            @"RIP",
            @"rip",
            @"CA",
            @"cg_",
            @"cg",
            @"cmap",
            @"cff",
            @"pdf",
            @"png",
            @"jbig2",
            @"aa_",
            @"art_",
            @"path_",
            @"shape_",
            @"color_",
            @"img_",
            @"x_",
            @"k"
        ];
    NSString *const bare = [name substringFromIndex:1];
    for (NSString *prefix in prefixes) {
        if ([bare hasPrefix:prefix])
            return prefix;
    }
    return @"other";
}

// Whether an address lies in a section of instructions of the image, in another of its
// sections, or outside the image. Only the section table is read.
static const char *kind_of(const struct mach_header_64 *header, intptr_t slide, const void *address)
{
    const uint64_t where = (uint64_t)(uintptr_t)address - (uint64_t)slide;
    const uint8_t *p = (const uint8_t *)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const struct load_command *)p;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *segment = (const struct segment_command_64 *)p;
            const struct section_64 *section = (const struct section_64 *)(segment + 1);
            for (uint32_t j = 0; j < segment->nsects; j++) {
                if (where >= section[j].addr && where - section[j].addr < section[j].size) {
                    return (section[j].flags &
                            (S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS)) != 0
                               ? "function"
                               : "data";
                }
            }
        }
        p += command->cmdsize;
    }
    return "elsewhere";
}

static void report_type_homes(NSString *sdk, NSDictionary *graphics_headers)
{
    NSMutableDictionary *const sources = [NSMutableDictionary dictionary];
    for (NSString *name in graphics_headers)
        sources[[@"CoreGraphics/" stringByAppendingString:name]] = graphics_headers[name];
    NSString *const foundation_types =
        header_source([sdk stringByAppendingPathComponent:@"System/Library/Frameworks/"
                                                          @"CoreFoundation.framework/Versions/A/"
                                                          @"Headers/CFCGTypes.h"]);
    probe_note("type-home", "name=CFCGTypes.h present=%d", foundation_types != nil);
    if (foundation_types != nil)
        sources[@"CoreFoundation/CFCGTypes.h"] = foundation_types;

    NSString *const record = @"struct\\s+%@\\s*\\{";
    NSString *const edge = @"enum\\s+CGRectEdge\\s*[:{]|"
                           @"CF_(?:CLOSED_)?ENUM\\s*\\(\\s*[A-Za-z0-9_]+\\s*,\\s*CGRectEdge\\s*\\)";
    NSArray *const types = @[
        @[ @"CGFloat", @"typedef\\s+[A-Za-z_][A-Za-z0-9_ \\t]*\\s+CGFloat\\s*;" ],
        @[ @"CGPoint", [NSString stringWithFormat:record, @"CGPoint"] ],
        @[ @"CGSize", [NSString stringWithFormat:record, @"CGSize"] ],
        @[ @"CGVector", [NSString stringWithFormat:record, @"CGVector"] ],
        @[ @"CGRect", [NSString stringWithFormat:record, @"CGRect"] ], @[ @"CGRectEdge", edge ],
        @[ @"CGAffineTransform", [NSString stringWithFormat:record, @"CGAffineTransform"] ],
        @[
            @"CGAffineTransformComponents",
            [NSString stringWithFormat:record, @"CGAffineTransformComponents"]
        ]
    ];
    NSArray *const names = [sources.allKeys sortedArrayUsingSelector:@selector(compare:)];
    for (NSArray *type in types) {
        NSMutableArray *const homes = [NSMutableArray array];
        for (NSString *name in names) {
            if (found_in(sources[name], type[1]))
                [homes addObject:name];
        }
        probe_note("type-home", "name=%s count=%lu headers=%s", text(type[0]),
                   (unsigned long)homes.count,
                   homes.count > 0 ? text([homes componentsJoinedByString:@","]) : "-");
    }
}

static void report_exports(const struct mach_header_64 *graphics, intptr_t slide)
{
    NSString *const sdk = sdk_path();
    NSString *const root =
        [sdk stringByAppendingPathComponent:@"System/Library/Frameworks/CoreGraphics.framework/"
                                            @"Versions/A"];
    NSString *const word = @"\\b([A-Za-z_][A-Za-z0-9_]*)\\b";
    NSMutableDictionary *const sources = [NSMutableDictionary dictionary];
    NSMutableDictionary *const header_words = [NSMutableDictionary dictionary];
    NSMutableSet *const words = [NSMutableSet set];
    NSString *const header_path = [root stringByAppendingPathComponent:@"Headers"];
    for (NSString *item in [[NSFileManager defaultManager] contentsOfDirectoryAtPath:header_path
                                                                               error:nil]) {
        if (![item hasSuffix:@".h"])
            continue;
        NSString *const source = header_source([header_path stringByAppendingPathComponent:item]);
        if (source == nil)
            continue;
        sources[item] = source;
        header_words[item] = matches(source, word);
        [words unionSet:header_words[item]];
    }
    NSString *const stub =
        [NSString stringWithContentsOfFile:[root stringByAppendingPathComponent:@"CoreGraphics.tbd"]
                                  encoding:NSUTF8StringEncoding
                                     error:nil];
    must(sources.count > 0 && stub != nil, "sdk files");
    NSSet *const stub_names = matches(stub, @"[\\s\\[]'?(_[A-Za-z0-9_$.]+)'?[,\\s]");
    probe_note("sdk", "name=%s headers=%lu stub-version=%s stub-names=%lu",
               text(sdk.lastPathComponent), (unsigned long)sources.count,
               text([matches(stub, @"current-version: ([0-9.]+)") anyObject]),
               (unsigned long)stub_names.count);

    NSMutableDictionary *const exports = [NSMutableDictionary dictionary];
    must(macho_exports(graphics, slide,
                       ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
                         (void)ordinal;
                         NSString *target = @"-";
                         if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0)
                             target = imported[0] != '\0' ? @(imported) : @"same-name";
                         exports[@(name)] = target;
                       }),
         "export trie");
    NSArray *const export_names = [exports.allKeys sortedArrayUsingSelector:@selector(compare:)];

    // The names the headers mention, each with where its address lies. The address is
    // looked up and never called.
    void *const handle = dlopen(graphics_path, RTLD_LAZY);
    must(handle != NULL, "dlopen CoreGraphics");
    NSMutableDictionary *const kinds = [NSMutableDictionary dictionary];
    for (NSString *name in export_names) {
        if (!is_c_name(name) || ![words containsObject:[name substringFromIndex:1]])
            continue;
        const void *const address = dlsym(handle, name.UTF8String + 1);
        kinds[name] = address != NULL ? @(kind_of(graphics, slide, address)) : @"unresolved";
    }

    for (NSString *item in [sources.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        NSCountedSet *const counts = [NSCountedSet set];
        for (NSString *name in kinds) {
            if ([header_words[item] containsObject:[name substringFromIndex:1]])
                [counts addObject:kinds[name]];
        }
        probe_note("header", "name=%s functions=%lu data=%lu elsewhere=%lu unresolved=%lu",
                   text(item), (unsigned long)[counts countForObject:@"function"],
                   (unsigned long)[counts countForObject:@"data"],
                   (unsigned long)[counts countForObject:@"elsewhere"],
                   (unsigned long)[counts countForObject:@"unresolved"]);
    }
    report_type_homes(sdk, sources);

    NSCountedSet *const languages = [NSCountedSet set];
    NSCountedSet *const private_families = [NSCountedSet set];
    NSCountedSet *const public_kinds = [NSCountedSet set];
    unsigned public_count = 0;
    unsigned missing_from_stub = 0;
    unsigned reexported = 0;
    unsigned swift = 0;
    for (NSString *name in export_names) {
        [languages addObject:is_c_name(name)                                       ? @"C"
                             : [name hasPrefix:@"_OBJC_"]                          ? @"Objective-C"
                             : [name hasPrefix:@"__Z"] || [name hasPrefix:@"___Z"] ? @"C++"
                             : [name hasPrefix:@"_$s"]                             ? @"Swift"
                                                                                   : @"other"];
        swift += [name hasPrefix:@"_$s"];
        reexported += ![exports[name] isEqual:@"-"];
        if (!is_c_name(name))
            continue;
        BOOL const in_stub = [stub_names containsObject:name];
        missing_from_stub += !in_stub;
        if (kinds[name] != nil) {
            public_count++;
            [public_kinds addObject:kinds[name]];
            probe_note("export", "name=%s kind=%s in-stub=%d reexport=%s", text(name),
                       text(kinds[name]), in_stub, text(exports[name]));
        }
        else {
            [private_families addObject:family(name)];
        }
    }
    for (NSString *language in [languages.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("export-count", "language=%s count=%lu", text(language),
                   (unsigned long)[languages countForObject:language]);
    for (NSString *kind in [public_kinds.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("export-count", "public-kind=%s count=%lu", text(kind),
                   (unsigned long)[public_kinds countForObject:kind]);
    probe_note("export-total", "all=%lu public=%u reexported=%u c-not-in-stub=%u",
               (unsigned long)exports.count, public_count, reexported, missing_from_stub);
    probe_note("swift-count", "count=%u", swift);
    for (NSString *prefix in
         [private_families.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("private-family", "prefix=%s count=%lu", text(prefix),
                   (unsigned long)[private_families countForObject:prefix]);

    // The differences from the SDK's stub: a name the headers mention is printed, the
    // others are counted by prefix.
    NSCountedSet *const unlisted = [NSCountedSet set];
    for (NSString *name in export_names) {
        if (!is_c_name(name) || [stub_names containsObject:name])
            continue;
        if (kinds[name] != nil)
            probe_note("not-in-stub", "public=1 name=%s", text(name));
        else
            [unlisted addObject:family(name)];
    }
    for (NSString *prefix in [unlisted.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("not-in-stub", "public=0 prefix=%s count=%lu", text(prefix),
                   (unsigned long)[unlisted countForObject:prefix]);
    NSCountedSet *const absent = [NSCountedSet set];
    for (NSString *name in [stub_names.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
        if (!is_c_name(name) || exports[name] != nil)
            continue;
        if ([words containsObject:[name substringFromIndex:1]])
            probe_note("stub-only", "public=1 name=%s", text(name));
        else
            [absent addObject:family(name)];
    }
    for (NSString *prefix in [absent.allObjects sortedArrayUsingSelector:@selector(compare:)])
        probe_note("stub-only", "public=0 prefix=%s count=%lu", text(prefix),
                   (unsigned long)[absent countForObject:prefix]);
}

// The image that holds the address of each function. Nothing is called.
static void report_owners(void)
{
    static const char *const functions[] = {
        "CGMainDisplayID",
        "CGDisplayBounds",
        "CGWindowListCopyWindowInfo",
        "CGEventCreate",
        "CGEventPost",
        "CGContextFillRect",
        "CGPathCreateMutable",
        "CGColorSpaceCreateWithName",
        "CGImageCreateWithPNGDataProvider",
        "CGImageCreateWithJPEGDataProvider",
        "CGFontCreateWithDataProvider",
        "CGPDFDocumentCreateWithProvider",
        "CGColorConversionInfoCreate",
        "CGAffineTransformMake",
        "CGRectIntersection",
        "CGContextShowGlyphsAtPositions",
    };
    for (size_t i = 0; i < sizeof(functions) / sizeof(functions[0]); i++) {
        const void *const address = dlsym(RTLD_DEFAULT, functions[i]);
        Dl_info info;
        if (address == NULL) {
            probe_note("owner", "name=%s found=0", functions[i]);
            continue;
        }
        if (dladdr(address, &info) == 0 || info.dli_fname == NULL) {
            probe_note("owner", "name=%s found=1 image=(none)", functions[i]);
            continue;
        }
        const char *const slash = strrchr(info.dli_fname, '/');
        probe_note("owner", "name=%s found=1 image=%s", functions[i],
                   slash != NULL ? slash + 1 : info.dli_fname);
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        intptr_t slide = 0;
        const struct mach_header_64 *const graphics = macho_image(graphics_path, &slide);
        must(graphics != NULL, "CoreGraphics");
        report_links(graphics);
        report_owners();
        report_exports(graphics, slide);
        report_neighbours();
    }
    return 0;
}
