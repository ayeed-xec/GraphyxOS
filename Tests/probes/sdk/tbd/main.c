// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R283: what the macOS 26.5 SDK says about single libraries and symbols. A Mac
// that has moved on to a later macOS still has the SDK, whose text stubs (.tbd)
// state what a program built for 26.5 links against. From the two lists below
// it prints, for a library, its versions and the libraries it re-exports, and for
// a symbol, which library lists it and for which targets. It prints nothing that
// the lists do not name. Any session may add lines to them.
//
// A library inside an umbrella has its stub in the file of the umbrella, so each
// name is looked for in its own file and then in libSystem's.
// "unstated" is a version the stub leaves out; the format then means 1.

#include "../../probe.h"
#include "tbd.h"

static const char umbrella[] = "/usr/lib/libSystem.B.dylib";

#define APPKIT "/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit"
#define FOUNDATION "/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation"
#define AUTO_LAYOUT                                                                                \
    "/System/Library/PrivateFrameworks/CoreAutoLayout.framework/Versions/A/CoreAutoLayout"
#define COLLECTION_VIEW                                                                            \
    "/System/Library/PrivateFrameworks/CollectionViewCore.framework/Versions/A/CollectionViewCore"
#define CORE_SERVICES "/System/Library/Frameworks/CoreServices.framework/Versions/A/CoreServices"
#define CORE_SERVICES_PART(name)                                                                   \
    "/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/" name                \
    ".framework/Versions/A/" name
#define TYPE_IDENTIFIERS                                                                           \
    "/System/Library/Frameworks/UniformTypeIdentifiers.framework/Versions/A/"                      \
    "UniformTypeIdentifiers"
#define CHARSET "/usr/lib/libcharset.1.dylib"
#define ICONV "/usr/lib/libiconv.2.dylib"
#define UI_FOUNDATION                                                                              \
    "/System/Library/PrivateFrameworks/UIFoundation.framework/Versions/A/UIFoundation"

static const char *const libraries[] = {
    "/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation",
    FOUNDATION,
    "/usr/lib/libSystem.B.dylib",
    "/usr/lib/libbz2.1.0.dylib",
    "/usr/lib/libc++.1.dylib",
    "/usr/lib/libc++abi.dylib",
    "/usr/lib/libedit.3.dylib",
    "/usr/lib/libicucore.A.dylib",
    "/usr/lib/liblzma.5.dylib",
    "/usr/lib/libncurses.5.4.dylib",
    "/usr/lib/libobjc-trampolines.dylib",
    "/usr/lib/libobjc.A.dylib",
    "/usr/lib/libutil.dylib",
    "/usr/lib/libxo.dylib",
    "/usr/lib/libz.1.dylib",
    "/usr/lib/system/libcache.dylib",
    "/usr/lib/system/libcommonCrypto.dylib",
    "/usr/lib/system/libcompiler_rt.dylib",
    "/usr/lib/system/libcopyfile.dylib",
    "/usr/lib/system/libcorecrypto.dylib",
    "/usr/lib/system/libdispatch.dylib",
    "/usr/lib/system/libdyld.dylib",
    "/usr/lib/system/libkeymgr.dylib",
    "/usr/lib/system/libmacho.dylib",
    "/usr/lib/system/libremovefile.dylib",
    "/usr/lib/system/libsystem_asl.dylib",
    "/usr/lib/system/libsystem_blocks.dylib",
    "/usr/lib/system/libsystem_c.dylib",
    "/usr/lib/system/libsystem_collections.dylib",
    "/usr/lib/system/libsystem_configuration.dylib",
    "/usr/lib/system/libsystem_coreservices.dylib",
    "/usr/lib/system/libsystem_darwin.dylib",
    "/usr/lib/system/libsystem_dnssd.dylib",
    "/usr/lib/system/libsystem_info.dylib",
    "/usr/lib/system/libsystem_kernel.dylib",
    "/usr/lib/system/libsystem_m.dylib",
    "/usr/lib/system/libsystem_malloc.dylib",
    "/usr/lib/system/libsystem_notify.dylib",
    "/usr/lib/system/libsystem_platform.dylib",
    "/usr/lib/system/libsystem_pthread.dylib",
    "/usr/lib/system/libsystem_sandbox.dylib",
    "/usr/lib/system/libsystem_trace.dylib",
    "/usr/lib/system/libunwind.dylib",
    "/usr/lib/system/libxpc.dylib",
    APPKIT,
    "/System/Library/Frameworks/ApplicationServices.framework/Versions/A/ApplicationServices",
    AUTO_LAYOUT,
    COLLECTION_VIEW,
    UI_FOUNDATION,
    CHARSET,
    ICONV,
    "/usr/lib/libresolv.9.dylib",
    CORE_SERVICES,
    CORE_SERVICES_PART("FSEvents"),
    CORE_SERVICES_PART("CarbonCore"),
    CORE_SERVICES_PART("LaunchServices"),
    CORE_SERVICES_PART("AE"),
    CORE_SERVICES_PART("Metadata"),
    CORE_SERVICES_PART("OSServices"),
    CORE_SERVICES_PART("SearchKit"),
    CORE_SERVICES_PART("DictionaryServices"),
    CORE_SERVICES_PART("SharedFileList"),
    TYPE_IDENTIFIERS,
};

// The symbol is written as the linker sees it, with its leading underscore. Every
// part of an umbrella's file is searched.
static const struct {
    const char *library;
    const char *symbol;
} symbols[] = {
    {umbrella, "___chkstk_darwin"},
    {umbrella, "____chkstk_darwin"},
    {umbrella, "_thread_chkstk_darwin"},
    {APPKIT, "_OBJC_CLASS_$_NSLayoutConstraint"},
    {FOUNDATION, "_OBJC_CLASS_$_NSLayoutConstraint"},
    {AUTO_LAYOUT, "_OBJC_CLASS_$_NSLayoutConstraint"},
    {APPKIT, "_OBJC_CLASS_$_NSLayoutAnchor"},
    {FOUNDATION, "_OBJC_CLASS_$_NSLayoutAnchor"},
    {AUTO_LAYOUT, "_OBJC_CLASS_$_NSLayoutAnchor"},
    {APPKIT, "_OBJC_CLASS_$_NSLayoutDimension"},
    {FOUNDATION, "_OBJC_CLASS_$_NSLayoutDimension"},
    {AUTO_LAYOUT, "_OBJC_CLASS_$_NSLayoutDimension"},
    {APPKIT, "_OBJC_CLASS_$_NSLayoutGuide"},
    {AUTO_LAYOUT, "_OBJC_CLASS_$_NSLayoutGuide"},
    {APPKIT, "_OBJC_CLASS_$_NSFont"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSFont"},
    {APPKIT, "_OBJC_CLASS_$_NSFontDescriptor"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSFontDescriptor"},
    {APPKIT, "_OBJC_CLASS_$_NSLayoutManager"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSLayoutManager"},
    {APPKIT, "_OBJC_CLASS_$_NSTextStorage"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSTextStorage"},
    {APPKIT, "_OBJC_CLASS_$_NSTextContainer"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSTextContainer"},
    {APPKIT, "_OBJC_CLASS_$_NSParagraphStyle"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSParagraphStyle"},
    {APPKIT, "_OBJC_CLASS_$_NSMutableParagraphStyle"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSMutableParagraphStyle"},
    {APPKIT, "_OBJC_CLASS_$_NSTextAttachment"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSTextAttachment"},
    {APPKIT, "_OBJC_CLASS_$_NSShadow"},
    {UI_FOUNDATION, "_OBJC_CLASS_$_NSShadow"},
    {APPKIT, "_NSFontAttributeName"},
    {UI_FOUNDATION, "_NSFontAttributeName"},
    {APPKIT, "_NSForegroundColorAttributeName"},
    {UI_FOUNDATION, "_NSForegroundColorAttributeName"},
    {APPKIT, "_NSParagraphStyleAttributeName"},
    {UI_FOUNDATION, "_NSParagraphStyleAttributeName"},
    {APPKIT, "_OBJC_CLASS_$_NSDiffableDataSourceSnapshot"},
    {COLLECTION_VIEW, "_OBJC_CLASS_$_NSDiffableDataSourceSnapshot"},
    {APPKIT, "_OBJC_CLASS_$_NSCollectionLayoutSection"},
    {COLLECTION_VIEW, "_OBJC_CLASS_$_NSCollectionLayoutSection"},
    {APPKIT, "_OBJC_CLASS_$_NSView"},
    {APPKIT, "_OBJC_CLASS_$_NSWorkspace"},
    {APPKIT, "_NSApp"},
    {APPKIT, "_NSApplicationMain"},
    {ICONV, "_iconv"},
    {ICONV, "_iconv_open"},
    {ICONV, "_iconv_close"},
    {ICONV, "_iconvctl"},
    {ICONV, "_iconv_open_into"},
    {ICONV, "_libiconv_open"},
    {ICONV, "__libiconv_version"},
    {ICONV, "__citrus_db_open"},
    {ICONV, "_locale_charset"},
    {CHARSET, "_locale_charset"},
    {CHARSET, "_libcharset_set_relocation_prefix"},
    {CORE_SERVICES, "_FSEventStreamCreate"},
    {CORE_SERVICES, "_FSEventStreamCreateRelativeToDevice"},
    {CORE_SERVICES, "_FSEventStreamSetDispatchQueue"},
    {CORE_SERVICES, "_FSEventStreamSetExclusionPaths"},
    {CORE_SERVICES, "_FSEventStreamFlushSync"},
    {CORE_SERVICES, "_FSEventStreamCopyDescription"},
    {CORE_SERVICES, "_FSEventsGetCurrentEventId"},
    {CORE_SERVICES, "_FSEventsCopyUUIDForDevice"},
    {CORE_SERVICES, "_FSEventsGetLastEventIdForDeviceBeforeTime"},
    {CORE_SERVICES, "_FSEventsPurgeEventsForDeviceUpToEventId"},
    {CORE_SERVICES, "_UTTypeConformsTo"},
    {CORE_SERVICES, "_UTTypeCreatePreferredIdentifierForTag"},
    {CORE_SERVICES, "_LSCopyDefaultApplicationURLForURL"},
    {CORE_SERVICES, "_LSOpenCFURLRef"},
    {CORE_SERVICES, "_FSFindFolder"},
    {CORE_SERVICES, "_FSPathMakeRef"},
    {CORE_SERVICES, "_TECCreateConverter"},
    {CORE_SERVICES, "_UCKeyTranslate"},
    {CORE_SERVICES, "_AEDeterminePermissionToAutomateTarget"},
    {CORE_SERVICES, "_OBJC_CLASS_$_NSUserActivity"},
    {TYPE_IDENTIFIERS, "_OBJC_CLASS_$_UTType"},
};

enum { MAX_STUB = 64 * 1024 * 1024 };

struct stub {
    char *data;
    size_t size;
};

enum stub_state { STUB_READ, STUB_ABSENT, STUB_FAILED };

static enum stub_state load(const char *sdk, const char *install_name, struct stub *stub)
{
    char relative[1024];
    char path[2048];

    stub->data = NULL;
    stub->size = 0;
    if (!tbd_path(install_name, relative, sizeof(relative)) ||
        snprintf(path, sizeof(path), "%s%s", sdk, relative) >= (int)sizeof(path))
        return STUB_FAILED;
    FILE *file = fopen(path, "r");
    if (file == NULL)
        return errno == ENOENT ? STUB_ABSENT : STUB_FAILED;
    bool good = false;
    if (fseek(file, 0, SEEK_END) == 0) {
        long const size = ftell(file);
        if (size > 0 && size <= MAX_STUB && fseek(file, 0, SEEK_SET) == 0) {
            stub->data = malloc((size_t)size);
            stub->size = (size_t)size;
            good = stub->data != NULL && fread(stub->data, 1, stub->size, file) == stub->size;
        }
    }
    fclose(file);
    if (!good) {
        free(stub->data);
        stub->data = NULL;
    }
    return good ? STUB_READ : STUB_FAILED;
}

static const char *result_name(enum tbd_result result)
{
    switch (result) {
    case TBD_OK:
        return "ok";
    case TBD_NOT_V4:
        return "not-version-4";
    case TBD_MALFORMED:
        return "malformed";
    }
    return "unknown";
}

// One library: the document that states its name is found first, then printed,
// because the format does not fix the order of the keys.
struct library_search {
    const char *name;
    int document;
    int found;
    char current[TBD_TEXT];
    char compatibility[TBD_TEXT];
    bool printing;
};

static void visit_library(void *context, const struct tbd_value *value)
{
    struct library_search *search = context;

    if (strcmp(value->key, "---") == 0) {
        search->document++;
        return;
    }
    if (strcmp(value->section, "install-name") == 0 && strcmp(value->text, search->name) == 0 &&
        search->found == 0)
        search->found = search->document;
    if (!search->printing || search->document != search->found)
        return;
    if (strcmp(value->section, "current-version") == 0)
        strcpy(search->current, value->text);
    else if (strcmp(value->section, "compatibility-version") == 0)
        strcpy(search->compatibility, value->text);
    else if (strcmp(value->section, "reexported-libraries") == 0 &&
             strcmp(value->key, "libraries") == 0)
        printf("reexport library=%s of=%s targets=%s\n", value->text, search->name, value->targets);
}

// Returns whether the stub has a document for the library.
static bool print_library(const char *name, const char *file, const struct stub *stub)
{
    struct library_search search = {.name = name};
    enum tbd_result const result = tbd_read(stub->data, stub->size, visit_library, &search);

    if (result != TBD_OK) {
        printf("library name=%s file=%s unreadable=%s\n", name, file, result_name(result));
        return true;
    }
    if (search.found == 0)
        return false;
    search.document = 0;
    search.printing = true;
    strcpy(search.current, "unstated");
    strcpy(search.compatibility, "unstated");
    (void)tbd_read(stub->data, stub->size, visit_library, &search);
    printf("library name=%s file=%s current=%s compatibility=%s\n", name, file, search.current,
           search.compatibility);
    return true;
}

struct symbol_search {
    const char *symbol;
    const char *asked;
    char in[TBD_TEXT];
    unsigned found;
};

static void visit_symbol(void *context, const struct tbd_value *value)
{
    struct symbol_search *search = context;

    if (strcmp(value->key, "---") == 0) {
        strcpy(search->in, "unstated");
    }
    else if (strcmp(value->section, "install-name") == 0) {
        strcpy(search->in, value->text);
    }
    else if (tbd_is_symbol(value, search->symbol)) {
        printf("symbol name=%s asked=%s listed=yes in=%s section=%s kind=%s targets=%s\n",
               search->symbol, search->asked, search->in, value->section, value->key,
               value->targets);
        search->found++;
    }
}

static void print_symbol(const char *sdk, const char *library, const char *symbol)
{
    struct symbol_search search = {.symbol = symbol, .asked = library};
    struct stub stub;
    enum stub_state const state = load(sdk, library, &stub);

    if (state != STUB_READ) {
        printf("symbol name=%s asked=%s listed=%s\n", symbol, library,
               state == STUB_ABSENT ? "library-not-in-the-SDK" : "library-unreadable");
        return;
    }
    enum tbd_result const result = tbd_read(stub.data, stub.size, visit_symbol, &search);
    if (result != TBD_OK)
        printf("symbol name=%s asked=%s unreadable=%s\n", symbol, library, result_name(result));
    else if (search.found == 0)
        printf("symbol name=%s asked=%s listed=no\n", symbol, library);
    free(stub.data);
}

// The first line a command prints, without its newline.
static bool first_line(const char *command, char *line, size_t size)
{
    FILE *pipe = popen(command, "r");

    if (pipe == NULL)
        return false;
    bool const read = fgets(line, (int)size, pipe) != NULL;
    int const status = pclose(pipe);
    if (!read || status != 0)
        return false;
    line[strcspn(line, "\n")] = '\0';
    return line[0] != '\0';
}

// The path of the SDK is not printed: it can hold the name of the user.
int main(void)
{
    char sdk[1024];
    char version[64];
    char build[64];
    struct stub parts;

    if (!first_line("xcrun --sdk macosx --show-sdk-path", sdk, sizeof(sdk)) ||
        !first_line("xcrun --sdk macosx --show-sdk-version", version, sizeof(version)) ||
        !first_line("xcrun --sdk macosx --show-sdk-build-version", build, sizeof(build))) {
        printf("sdk found=no\n");
        return 1;
    }
    printf("sdk version=%s build=%s wanted=26.5 match=%s\n", version, build,
           strcmp(version, "26.5") == 0 ? "yes" : "no");

    enum stub_state const parts_state = load(sdk, umbrella, &parts);
    if (parts_state != STUB_READ)
        printf("umbrella name=%s %s\n", umbrella,
               parts_state == STUB_ABSENT ? "not in the SDK" : "unreadable");
    for (size_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i++) {
        struct stub stub;
        enum stub_state const state = load(sdk, libraries[i], &stub);
        bool found = false;
        if (state == STUB_FAILED)
            printf("library name=%s file=own unreadable=file\n", libraries[i]);
        if (state == STUB_READ) {
            found = print_library(libraries[i], "own", &stub);
            // A stub may state another name than the one its path suggests.
            if (!found)
                printf("library name=%s file=own states-another-name\n", libraries[i]);
            free(stub.data);
        }
        if (!found && parts_state == STUB_READ)
            found = print_library(libraries[i], "umbrella", &parts);
        if (!found)
            printf("library name=%s not in the SDK\n", libraries[i]);
    }
    free(parts.data);

    for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++)
        print_symbol(sdk, symbols[i].library, symbols[i].symbol);
    fflush(stdout);
    return 0;
}
