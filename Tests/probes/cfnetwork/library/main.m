// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../../windowserver/macho.h"
#include "../cfnetwork.h"

static const char cfnetwork_path[] =
    "/System/Library/Frameworks/CFNetwork.framework/Versions/A/CFNetwork";
static const char foundation_path[] =
    "/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation";
static const char coreservices_path[] =
    "/System/Library/Frameworks/CoreServices.framework/Versions/A/CoreServices";

static NSString *version(uint32_t value)
{
    return [NSString stringWithFormat:@"%u.%u.%u", value >> 16, (value >> 8) & 0xff, value & 0xff];
}

static void links(const char *path, const char *only)
{
    intptr_t slide = 0;
    const struct mach_header_64 *header = macho_image(path, &slide);
    must(header != NULL, path);
    const uint8_t *at = (const uint8_t *)(header + 1);
    unsigned count = 0;
    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const struct load_command *)at;
        const struct dylib_command *dylib = (const struct dylib_command *)at;
        const struct dylib_use_command *use = (const struct dylib_use_command *)at;
        NSMutableArray *kinds = [NSMutableArray array];
        bool link = true;
        switch (command->cmd) {
        case LC_LOAD_DYLIB:
            break;
        case LC_LOAD_WEAK_DYLIB:
            [kinds addObject:@"weak"];
            break;
        case LC_REEXPORT_DYLIB:
            [kinds addObject:@"reexport"];
            break;
        case LC_LOAD_UPWARD_DYLIB:
            [kinds addObject:@"upward"];
            break;
        case LC_ID_DYLIB:
            if (only == NULL)
                say("id", @"name=%s current=%@ compatibility=%@",
                    (const char *)at + dylib->dylib.name.offset,
                    version(dylib->dylib.current_version),
                    version(dylib->dylib.compatibility_version));
            link = false;
            break;
        default:
            link = false;
            break;
        }
        if (link) {
            const char *name = (const char *)at + dylib->dylib.name.offset;
            if ((command->cmd == LC_LOAD_DYLIB || command->cmd == LC_LOAD_WEAK_DYLIB) &&
                use->nameoff == sizeof(*use) && use->marker == DYLIB_USE_MARKER) {
                if ((use->flags & DYLIB_USE_WEAK_LINK) != 0 && ![kinds containsObject:@"weak"])
                    [kinds addObject:@"weak"];
                if ((use->flags & DYLIB_USE_REEXPORT) != 0)
                    [kinds addObject:@"reexport"];
                if ((use->flags & DYLIB_USE_UPWARD) != 0)
                    [kinds addObject:@"upward"];
                if ((use->flags & DYLIB_USE_DELAYED_INIT) != 0)
                    [kinds addObject:@"delayed-init"];
            }
            count++;
            if (only == NULL || strcmp(only, name) == 0)
                say("link", @"image=%s kind=%@ compatibility=%@ to=%s", strrchr(path, '/') + 1,
                    kinds.count ? [kinds componentsJoinedByString:@"+"] : @"load",
                    version(dylib->dylib.compatibility_version), name);
        }
        at += command->cmdsize;
    }
    say("link-count", @"image=%s count=%u", strrchr(path, '/') + 1, count);
}

static NSString *sdk_frameworks(void)
{
    char path[1024] = "";
    FILE *pipe = popen("/usr/bin/xcrun --show-sdk-path 2>/dev/null", "r");
    must(pipe != NULL, "xcrun");
    char *got = fgets(path, sizeof(path), pipe);
    pclose(pipe);
    must(got != NULL, "sdk path");
    path[strcspn(path, "\n")] = '\0';
    return [@(path) stringByAppendingPathComponent:@"System/Library/Frameworks"];
}

static NSSet *words(NSString *text, NSString *extra)
{
    NSMutableCharacterSet *letters = [NSMutableCharacterSet alphanumericCharacterSet];
    [letters addCharactersInString:extra];
    return [NSSet setWithArray:[text componentsSeparatedByCharactersInSet:letters.invertedSet]];
}

static NSString *without_comments(NSString *text)
{
    NSRegularExpression *comment =
        [NSRegularExpression regularExpressionWithPattern:@"/\\*[\\s\\S]*?\\*/|//[^\\n]*"
                                                  options:0
                                                    error:NULL];
    return [comment stringByReplacingMatchesInString:text
                                             options:0
                                               range:NSMakeRange(0, text.length)
                                        withTemplate:@" "];
}

static NSDictionary<NSString *, NSSet *> *header_words(NSString *root)
{
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    NSRegularExpression *interface =
        [NSRegularExpression regularExpressionWithPattern:@"@interface\\s+(\\w+)"
                                                  options:0
                                                    error:NULL];
    for (NSString *framework in
         @[ @"CFNetwork", @"Foundation", @"CoreFoundation", @"AVFoundation" ]) {
        NSMutableSet *all = [NSMutableSet set];
        NSString *folder = [root stringByAppendingFormat:@"/%@.framework/Headers", framework];
        NSArray *files = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:folder
                                                                             error:NULL];
        must(files.count > 0, "sdk headers");
        for (NSString *file in files) {
            @autoreleasepool {
                NSString *text =
                    [NSString stringWithContentsOfFile:[folder stringByAppendingPathComponent:file]
                                              encoding:NSUTF8StringEncoding
                                                 error:NULL];
                if (text == nil)
                    continue;
                text = without_comments(text);
                [all unionSet:words(text, @"_")];
                for (NSTextCheckingResult *match in
                     [interface matchesInString:text options:0 range:NSMakeRange(0, text.length)])
                    [all addObject:[@"@" stringByAppendingString:
                                             [text substringWithRange:[match rangeAtIndex:1]]]];
            }
        }
        result[framework] = all;
    }
    return result;
}

static NSString *public_in(NSDictionary<NSString *, NSSet *> *headers, NSString *source)
{
    NSMutableArray *found = [NSMutableArray array];
    for (NSString *framework in [headers.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        if ([headers[framework] containsObject:source])
            [found addObject:framework];
    }
    return found.count ? [found componentsJoinedByString:@","] : @"no";
}

static NSString *public_class(NSDictionary *headers, NSString *name)
{
    return public_in(headers, [@"@" stringByAppendingString:name]);
}

static NSSet *tbd_names(NSString *root)
{
    NSString *text =
        [NSString stringWithContentsOfFile:
                      [root stringByAppendingPathComponent:@"CFNetwork.framework/CFNetwork.tbd"]
                                  encoding:NSUTF8StringEncoding
                                     error:NULL];
    must(text != nil, "tbd");
    NSMutableSet *names = [NSMutableSet set];
    NSRegularExpression *list = [NSRegularExpression
        regularExpressionWithPattern:
            @"(symbols|weak-symbols|objc-classes|objc-eh-types|objc-ivars): *\\[([^\\]]*)\\]"
                             options:0
                               error:NULL];
    for (NSTextCheckingResult *match in [list matchesInString:text
                                                      options:0
                                                        range:NSMakeRange(0, text.length)]) {
        NSString *kind = [text substringWithRange:[match rangeAtIndex:1]];
        for (NSString *name in words([text substringWithRange:[match rangeAtIndex:2]], @"_$.")) {
            if (name.length == 0)
                continue;
            if ([kind isEqualToString:@"objc-classes"]) {
                [names addObject:[@"_OBJC_CLASS_$_" stringByAppendingString:name]];
                [names addObject:[@"_OBJC_METACLASS_$_" stringByAppendingString:name]];
            }
            else if ([kind isEqualToString:@"objc-ivars"]) {
                [names addObject:[@"_OBJC_IVAR_$_" stringByAppendingString:name]];
            }
            else if ([kind isEqualToString:@"objc-eh-types"]) {
                [names addObject:[@"_OBJC_EHTYPE_$_" stringByAppendingString:name]];
            }
            else {
                [names addObject:name];
            }
        }
    }
    NSRange current = [text rangeOfString:@"current-version: *[0-9.]+"
                                  options:NSRegularExpressionSearch];
    say("tbd", @"%@ names=%lu",
        current.length
            ? [[text substringWithRange:current] stringByReplacingOccurrencesOfString:@" "
                                                                           withString:@""]
            : @"current-version:none",
        (unsigned long)names.count);
    return names;
}

static NSString *language(NSString *name)
{
    if ([name hasPrefix:@"__Z"] || [name hasPrefix:@"___Z"])
        return @"C++";
    if ([name hasPrefix:@"_OBJC_"])
        return @"Objective-C";
    if ([name hasPrefix:@"_$s"] || [name hasPrefix:@"_$e"] || [name hasPrefix:@"__swift"])
        return @"Swift";
    return @"C";
}

static void exports(NSDictionary *headers, NSSet *tbd)
{
    intptr_t slide = 0;
    const struct mach_header_64 *header = macho_image(cfnetwork_path, &slide);
    NSMutableSet *names = [NSMutableSet set];
    __block unsigned reexports = 0;
    bool ok = macho_exports(
        header, slide, ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
          (void)ordinal;
          (void)imported;
          reexports += (flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0;
          [names addObject:@(name)];
        });
    must(ok, "export trie");
    NSCountedSet *languages = [NSCountedSet set];
    NSCountedSet *published = [NSCountedSet set];
    for (NSString *name in [names.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
        NSString *kind = language(name);
        NSString *source = [name hasPrefix:@"_OBJC_"]
                               ? [name componentsSeparatedByString:@"$_"].lastObject
                               : [name substringFromIndex:1];
        NSString *where = [kind isEqualToString:@"Objective-C"] ? public_class(headers, source)
                                                                : public_in(headers, source);
        [languages addObject:kind];
        if (![where isEqualToString:@"no"])
            [published addObject:kind];
        if ([name hasPrefix:@"_OBJC_METACLASS_"])
            continue;
        say("export", @"lang=%@ header=%@ tbd=%@ name=%@", kind, where,
            [tbd containsObject:name] ? @"yes" : @"no", name);
    }
    for (NSString *kind in @[ @"C", @"C++", @"Objective-C", @"Swift" ])
        say("export-count", @"lang=%@ count=%lu in-header=%lu", kind,
            (unsigned long)[languages countForObject:kind],
            (unsigned long)[published countForObject:kind]);
    say("export-total", @"count=%lu reexports=%u", (unsigned long)names.count, reexports);
    NSMutableSet *absent = [tbd mutableCopy];
    [absent minusSet:names];
    for (NSString *name in [absent.allObjects sortedArrayUsingSelector:@selector(compare:)])
        say("tbd-only", @"name=%@", name);
}

static void reexports(void)
{
    intptr_t slide = 0;
    const struct mach_header_64 *header = macho_image(foundation_path, &slide);
    must(header != NULL, foundation_path);
    NSMutableArray *libraries = [NSMutableArray array];
    macho_dylibs(header,
                 ^(const char *kind, const char *name, uint32_t current, uint32_t compatibility) {
                   (void)current;
                   (void)compatibility;
                   if (strcmp(kind, "id") != 0)
                       [libraries addObject:@(name)];
                 });
    NSMutableDictionary *names = [NSMutableDictionary dictionary];
    __block bool known = true;
    bool ok = macho_exports(
        header, slide, ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
          if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) == 0)
              return;
          if (ordinal == 0 || ordinal > libraries.count)
              known = false;
          else if ([libraries[ordinal - 1] isEqualToString:@(cfnetwork_path)])
              names[@(name)] = imported[0] != '\0' ? @(imported) : @(name);
        });
    must(ok, "export trie");
    must(known, "re-export ordinal");
    for (NSString *name in [names.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        if ([names[name] isEqualToString:name])
            say("reexport", @"image=Foundation from=CFNetwork name=%@", name);
        else
            say("reexport", @"image=Foundation from=CFNetwork name=%@ to=%@", name, names[name]);
    }
    say("reexport-count", @"image=Foundation from=CFNetwork count=%lu", (unsigned long)names.count);
}

static NSString *image_of(Class class)
{
    const char *image = class_getImageName(class);
    return image ? @(image).lastPathComponent : @"none";
}

static void classes(NSDictionary *headers)
{
    unsigned count = 0;
    unsigned hidden = 0;
    unsigned swift = 0;
    const char **names = objc_copyClassNamesForImage(cfnetwork_path, &count);
    NSMutableArray *open = [NSMutableArray array];
    for (unsigned i = 0; i < count; i++) {
        NSString *name = @(names[i]);
        swift += [name hasPrefix:@"_Tt"] || [name containsString:@"."];
        if ([public_class(headers, name) isEqualToString:@"no"])
            hidden++;
        else
            [open addObject:name];
    }
    free(names);
    for (NSString *name in [open sortedArrayUsingSelector:@selector(compare:)]) {
        Class class = objc_getClass(name.UTF8String);
        Class super = class_getSuperclass(class);
        say("class", @"name=%@ super=%s super-image=%@ super-public=%@ size=%zu header=%@", name,
            super ? class_getName(super) : "none", super ? image_of(super) : @"none",
            super ? public_class(headers, @(class_getName(super))) : @"no",
            class_getInstanceSize(class), public_class(headers, name));
        unsigned protocols = 0;
        Protocol *__unsafe_unretained *list = class_copyProtocolList(class, &protocols);
        NSMutableArray *adopted = [NSMutableArray array];
        for (unsigned i = 0; i < protocols; i++) {
            NSString *protocol = @(protocol_getName(list[i]));
            if (![public_in(headers, protocol) isEqualToString:@"no"])
                [adopted addObject:protocol];
        }
        free(list);
        say("class-protocols", @"name=%@ public=%@", name,
            [[adopted sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@","]);
    }
    say("class-count", @"count=%u public=%lu private=%u swift-named=%u", count,
        (unsigned long)open.count, hidden, swift);
    for (NSString *name in
         @[ @"NSURL", @"NSURLHandle", @"NSStream", @"NSURLSessionDataTask", @"NSURLSession" ])
        say("class-image", @"name=%@ image=%@", name, image_of(NSClassFromString(name)));
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        links(cfnetwork_path, NULL);
        links(foundation_path, cfnetwork_path);
        links(coreservices_path, cfnetwork_path);
        NSString *root = sdk_frameworks();
        NSDictionary *headers = header_words(root);
        exports(headers, tbd_names(root));
        reexports();
        classes(headers);
    }
    return 0;
}
