// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What CoreServices is made of: the identity, links and exported names of the umbrella and of
// the parts inside it, where the names that programs bind live, and the services behind it.
// Load commands and export lists only; no instruction bytes are read.

#include "../../windowserver/macho.h"
#include "../coreservices.h"

#include <dirent.h>

#define UMBRELLA "/System/Library/Frameworks/CoreServices.framework/Versions/A/"
#define LIBRARIES_MAX 256

static const char umbrella_path[] = UMBRELLA "CoreServices";

// Names of the census (Docs/spec/coreservices.md).
static const char *const wanted[] = {
    "FSEventStreamCreate",
    "FSEventStreamCreateRelativeToDevice",
    "FSEventStreamSetDispatchQueue",
    "FSEventStreamScheduleWithRunLoop",
    "FSEventStreamUnscheduleFromRunLoop",
    "FSEventStreamSetExclusionPaths",
    "FSEventStreamStart",
    "FSEventStreamStop",
    "FSEventStreamInvalidate",
    "FSEventStreamRelease",
    "FSEventStreamRetain",
    "FSEventStreamFlushSync",
    "FSEventStreamFlushAsync",
    "FSEventStreamGetLatestEventId",
    "FSEventStreamCopyPathsBeingWatched",
    "FSEventStreamShow",
    "FSEventsGetCurrentEventId",
    "FSEventsCopyUUIDForDevice",
    "FSEventsGetLastEventIdForDeviceBeforeTime",
    "FSFindFolder",
    "FSPathMakeRef",
    "FSRefMakePath",
    "FSCompareFSRefs",
    "TECCreateConverter",
    "TECDisposeConverter",
    "TECConvertText",
    "TECCreateSniffer",
    "TECSniffTextEncoding",
    "TECDisposeSniffer",
    "TECClearSnifferContextInfo",
    "TECCountAvailableTextEncodings",
    "TECGetAvailableTextEncodings",
    "UCKeyTranslate",
    "Gestalt",
    "UTTypeConformsTo",
    "UTTypeCopyPreferredTagWithClass",
    "UTTypeCreatePreferredIdentifierForTag",
    "UTTypeCreateAllIdentifiersForTag",
    "UTTypeEqual",
    "UTTypeIsDynamic",
    "UTCreateStringForOSType",
    "kUTTagClassOSType",
    "kUTTagClassFilenameExtension",
    "kUTTagClassMIMEType",
    "kUTTypeJPEG",
    "LSCopyApplicationURLsForURL",
    "LSCopyApplicationURLsForBundleIdentifier",
    "LSCopyDefaultApplicationURLForURL",
    "LSCopyDefaultHandlerForURLScheme",
    "LSSetDefaultHandlerForURLScheme",
    "LSOpenCFURLRef",
    "LSOpenFromURLSpec",
    "LSRegisterURL",
    "LSSharedFileListCreate",
    "LSSharedFileListInsertItemURL",
    "kLSQuarantineAgentNameKey",
    "kLSQuarantineTypeWebDownload",
    "AEGetAttributePtr",
    "AECreateDesc",
    "AESendMessage",
    "AEDeterminePermissionToAutomateTarget",
    "MDItemCreate",
    "MDItemCopyAttribute",
    "MDQueryCreate",
    "SKIndexCreateWithURL",
    "DCSCopyTextDefinition",
    "AEGetParamDesc",
    "FSCloseIterator",
    "FSGetCatalogInfoBulk",
    "FSMoveObjectToTrashSync",
    "FSOpenIterator",
    "FSPathMakeRefWithOptions",
    "GetMacOSStatusCommentString",
    "LSCopyAllHandlersForURLScheme",
    "LSCopyAllRoleHandlersForContentType",
    "LSCopyDefaultRoleHandlerForContentType",
    "LSCopyDisplayNameForURL",
    "LSGetApplicationForInfo",
    "LSSetDefaultRoleHandlerForContentType",
    "UTTypeCopyDeclaration",
    "UTTypeCopyDescription",
    "kUTTypeArchive",
    "kUTTypeContact",
    "kUTTypeContent",
    "kUTTypeItem",
    "kUTTypeMessage",
    "OBJC_CLASS_$_NSUserActivity",
};

static const char *leaf(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void version_text(uint32_t value, char out[32])
{
    snprintf(out, 32, "%u.%u.%u", value >> 16, (value >> 8) & 0xff, value & 0xff);
}

// Prints each library command of an image. The re-exports that lie inside the umbrella go to
// `parts` when it is not NULL.
static void report_links(const struct mach_header_64 *header, const char *image, const char **parts,
                         unsigned *part_count)
{
    const uint8_t *at = (const uint8_t *)(header + 1);
    unsigned count = 0;

    for (uint32_t i = 0; i < header->ncmds; i++) {
        const struct load_command *command = (const struct load_command *)at;
        const struct dylib_command *dylib = (const struct dylib_command *)at;
        const struct dylib_use_command *use = (const struct dylib_use_command *)at;
        char current[32];
        char compatible[32];
        const char *kind = NULL;
        uint32_t flags = 0;

        switch (command->cmd) {
        case LC_ID_DYLIB:
            kind = "id";
            break;
        case LC_LOAD_DYLIB:
            kind = "load";
            break;
        case LC_LOAD_WEAK_DYLIB:
            kind = "weak";
            break;
        case LC_REEXPORT_DYLIB:
            kind = "reexport";
            break;
        case LC_LOAD_UPWARD_DYLIB:
            kind = "upward";
            break;
        default:
            break;
        }
        if (kind != NULL) {
            const char *name = (const char *)at + dylib->dylib.name.offset;
            version_text(dylib->dylib.current_version, current);
            version_text(dylib->dylib.compatibility_version, compatible);
            if (command->cmd == LC_ID_DYLIB) {
                probe_note("id", "image=%s current=%s compatibility=%s name=%s", image, current,
                           compatible, name);
            }
            else {
                if ((command->cmd == LC_LOAD_DYLIB || command->cmd == LC_LOAD_WEAK_DYLIB) &&
                    use->nameoff == sizeof(*use) && use->marker == DYLIB_USE_MARKER)
                    flags = use->flags;
                probe_note("link", "image=%s kind=%s use-flags=%#x built-against=%s name=%s", image,
                           kind, flags, current, name);
                count++;
                if (parts != NULL && command->cmd == LC_REEXPORT_DYLIB &&
                    strncmp(name, UMBRELLA, strlen(UMBRELLA)) == 0 && *part_count < LIBRARIES_MAX)
                    parts[(*part_count)++] = name;
            }
        }
        at += command->cmdsize;
    }
    probe_note("link-count", "image=%s count=%u", image, count);
}

static void report_exports(const struct mach_header_64 *header, intptr_t slide, const char *image)
{
    static const char *libraries[LIBRARIES_MAX];
    __block unsigned library_count = 0;
    __block unsigned total = 0;
    __block unsigned passed_on = 0;

    macho_dylibs(header,
                 ^(const char *kind, const char *name, uint32_t current, uint32_t compatibility) {
                   (void)current;
                   (void)compatibility;
                   if (strcmp(kind, "id") != 0 && library_count < LIBRARIES_MAX)
                       libraries[library_count++] = name;
                 });
    const bool found = macho_exports(
        header, slide, ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
          total++;
          if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0) {
              const bool known = ordinal >= 1 && ordinal <= library_count;
              passed_on++;
              probe_note("reexport", "image=%s from=%s name=%s to=%s", image,
                         known ? leaf(libraries[ordinal - 1]) : "unknown", name,
                         imported[0] != '\0' ? imported : name);
          }
          else {
              probe_note("export", "image=%s name=%s", image, name);
          }
        });
    probe_note("export-total", "image=%s list=%s count=%u reexports=%u", image,
               found ? "yes" : "no", total, passed_on);
}

static void report_homes(void)
{
    void *const umbrella = dlopen(umbrella_path, RTLD_LAZY);
    must(umbrella != NULL, "dlopen CoreServices");
    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        Dl_info info;
        void *const address = dlsym(umbrella, wanted[i]);
        if (address == NULL)
            probe_note("home", "name=%s found=no", wanted[i]);
        else if (dladdr(address, &info) == 0 || info.dli_fname == NULL)
            probe_note("home", "name=%s found=yes image=unknown", wanted[i]);
        else
            probe_note("home", "name=%s found=yes image=%s", wanted[i], info.dli_fname);
    }
}

static CFDictionaryRef read_plist(const char *path)
{
    CFURLRef const url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path,
                                                                 (CFIndex)strlen(path), false);
    CFReadStreamRef const stream = url != NULL ? CFReadStreamCreateWithFile(NULL, url) : NULL;
    CFPropertyListRef plist = NULL;

    if (stream != NULL && CFReadStreamOpen(stream)) {
        plist =
            CFPropertyListCreateWithStream(NULL, stream, 0, kCFPropertyListImmutable, NULL, NULL);
        CFReadStreamClose(stream);
    }
    if (stream != NULL)
        CFRelease(stream);
    if (url != NULL)
        CFRelease(url);
    if (plist != NULL && CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
        CFRelease(plist);
        plist = NULL;
    }
    return plist;
}

static const char *string_in(CFDictionaryRef plist, CFStringRef key, char out[TEXT_SIZE])
{
    CFTypeRef value = CFDictionaryGetValue(plist, key);
    if (value != NULL && CFGetTypeID(value) == CFArrayGetTypeID() && CFArrayGetCount(value) > 0)
        value = CFArrayGetValueAtIndex(value, 0);
    if (value == NULL || CFGetTypeID(value) != CFStringGetTypeID())
        return "-";
    return text_of(value, out);
}

// The property lists of macOS's own jobs that belong to this framework. Only the system's two
// folders are read.
static void report_services(const char *folder)
{
    static const char *const parts[] = {"fsevents", "coreservices", "launchservices", ".lsd"};
    DIR *const directory = opendir(folder);

    must(directory != NULL, folder);
    for (struct dirent *entry; (entry = readdir(directory)) != NULL;) {
        bool ours = false;
        for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
            ours = ours || strcasestr(entry->d_name, parts[i]) != NULL;
        if (!ours)
            continue;
        char path[1200];
        char label[TEXT_SIZE];
        char program[TEXT_SIZE];
        char arguments[TEXT_SIZE];
        char user[TEXT_SIZE];
        snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        CFDictionaryRef const plist = read_plist(path);
        if (plist == NULL) {
            probe_note("service", "file=%s readable=no", entry->d_name);
            continue;
        }
        const char *const name = string_in(plist, CFSTR("Label"), label);
        probe_note("service", "label=%s folder=%s program=%s first-argument=%s user=%s", name,
                   leaf(folder), string_in(plist, CFSTR("Program"), program),
                   string_in(plist, CFSTR("ProgramArguments"), arguments),
                   string_in(plist, CFSTR("UserName"), user));
        CFTypeRef const services = CFDictionaryGetValue(plist, CFSTR("MachServices"));
        if (services != NULL && CFGetTypeID(services) == CFDictionaryGetTypeID()) {
            const CFIndex count = CFDictionaryGetCount(services);
            const void **const keys = calloc((size_t)count + 1, sizeof(*keys));
            must(keys != NULL, "calloc");
            CFDictionaryGetKeysAndValues(services, keys, NULL);
            for (CFIndex i = 0; i < count; i++)
                probe_note("mach-service", "label=%s name=%s", name, text_of(keys[i], program));
            free(keys);
        }
        CFRelease(plist);
    }
    closedir(directory);
}

int main(int argc, char **argv)
{
    const char *parts[LIBRARIES_MAX];
    unsigned part_count = 0;
    intptr_t slide = 0;

    probe_enter(argc, argv);
    const struct mach_header_64 *const umbrella = macho_image(umbrella_path, &slide);
    must(umbrella != NULL, umbrella_path);
    report_links(umbrella, "CoreServices", parts, &part_count);
    report_exports(umbrella, slide, "CoreServices");
    report_homes();
    for (unsigned i = 0; i < part_count; i++) {
        const struct mach_header_64 *const part = macho_image(parts[i], &slide);
        if (part == NULL) {
            probe_note("part", "name=%s loaded=no", parts[i]);
            continue;
        }
        report_links(part, leaf(parts[i]), NULL, NULL);
        report_exports(part, slide, leaf(parts[i]));
    }
    report_services("/System/Library/LaunchDaemons");
    report_services("/System/Library/LaunchAgents");
    return 0;
}
