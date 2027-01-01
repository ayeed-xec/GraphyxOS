// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The font manager. What registering and unregistering a font file answers, and with which
// error, for a good file, the same file again, another file of the same PostScript name, a
// missing file, a file that is no font, a directory and a two-face collection; what the
// manager's lists, scopes and lookups by name say before and after; which notification
// centre tells a program that the registered fonts changed; and the values of the error
// constants.
//
// Every group of questions runs in a process of its own, started anew and not only forked,
// because CoreFoundation may not be used in a forked copy. A group that a call stops ends with
// "stopped group=... signal=... call=...", which is then the answer, and the others still
// report.
//
// Every registration is for this process only (kCTFontManagerScopeProcess) and is undone
// before its group ends. The auto-activation setting is read and never set. The font
// files are the test font, in a fresh directory under $TMPDIR that the first process makes
// and removes, also when a group was stopped.

#include <spawn.h>

#include "../../probe.h"
#include "../describe.h"
#include "../testfont.h"
#include "ttc.h"

// Programs still call CTFontManagerRegisterGraphicsFont and its like after Apple marked
// them deprecated, so the probe asks about them too.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#define PLAIN_NAME CFSTR("ProbeManager-Regular")
#define PLAIN_FAMILY CFSTR("Probe Manager")

extern char **environ;

// The call a group is about to make, for the line that says where it was stopped.
static const char *volatile asking = "none";

// The files, and the URL of each.
static struct {
    CFURLRef plain;      // ProbeManager-Regular
    CFURLRef same_name;  // other bytes, also ProbeManager-Regular
    CFURLRef never;      // a good font that is never registered
    CFURLRef collection; // ProbeCollection-One and ProbeCollection-Two in one .ttc
    CFURLRef garbage;    // bytes that are no font
    CFURLRef missing;    // no file at all
    CFURLRef directory;  // an empty directory
    CFURLRef listed;     // ProbeListed-Regular, for the calls that take an array of URLs
    CFURLRef described;  // ProbeDescribed-Regular, for the calls that take descriptors
} files;

static CFDataRef plain_data;
static CFDataRef collection_data;
static CFDataRef garbage_data;

static unsigned char *font_bytes(const char *family, const char *style, const char *postscript_name,
                                 unsigned weight_class, size_t *length)
{
    struct testfont_options const options = {
        .weight_class = weight_class,
        .family = family,
        .style = style,
        .postscript_name = postscript_name,
    };
    unsigned char *const bytes = testfont_build(&options, length);

    must(bytes != NULL, "testfont_build");
    return bytes;
}

static CFDataRef data_of(const void *bytes, size_t length)
{
    return CFDataCreate(NULL, bytes, (CFIndex)length);
}

static const char garbage[64] = "these bytes are not a font file of any kind";

static unsigned char *plain_bytes(size_t *length)
{
    return font_bytes("Probe Manager", "Regular", "ProbeManager-Regular", 400, length);
}

static unsigned char *collection_bytes(size_t *length)
{
    size_t one_length = 0, two_length = 0;
    unsigned char *const one =
        font_bytes("Probe Collection", "One", "ProbeCollection-One", 400, &one_length);
    unsigned char *const two =
        font_bytes("Probe Collection", "Two", "ProbeCollection-Two", 700, &two_length);
    unsigned char *const collection = ttc_wrap(one, one_length, two, two_length, length);

    must(collection != NULL, "ttc_wrap");
    return collection;
}

// make_files writes the files; the first process does it once for all groups.
static void make_files(struct scratch *scratch)
{
    size_t length = 0;
    unsigned char *bytes = plain_bytes(&length);

    scratch_file(scratch, "probe-manager-plain.ttf", bytes, length);
    bytes = font_bytes("Probe Manager", "Regular", "ProbeManager-Regular", 500, &length);
    scratch_file(scratch, "probe-manager-same-name.ttf", bytes, length);
    bytes = font_bytes("Probe Manager", "Never", "ProbeManager-Never", 400, &length);
    scratch_file(scratch, "probe-manager-never.ttf", bytes, length);
    bytes = collection_bytes(&length);
    scratch_file(scratch, "probe-manager-collection.ttc", bytes, length);
    scratch_file(scratch, "probe-manager-garbage.ttf", garbage, sizeof(garbage));
    scratch_directory(scratch, "probe-manager-directory");
    bytes = font_bytes("Probe Listed", "Regular", "ProbeListed-Regular", 400, &length);
    scratch_file(scratch, "probe-manager-listed.ttf", bytes, length);
    bytes = font_bytes("Probe Described", "Regular", "ProbeDescribed-Regular", 400, &length);
    scratch_file(scratch, "probe-manager-described.ttf", bytes, length);
}

static CFURLRef file_in(const char *directory, const char *name, bool is_directory)
{
    char path[PATH_MAX];

    must(snprintf(path, sizeof(path), "%s/%s", directory, name) < (int)sizeof(path), "path length");
    return url_of(path, is_directory);
}

// find_files is the other half, in the process of a group.
static void find_files(const char *directory)
{
    size_t length = 0;
    unsigned char *bytes = plain_bytes(&length);

    plain_data = data_of(bytes, length);
    bytes = collection_bytes(&length);
    collection_data = data_of(bytes, length);
    garbage_data = data_of(garbage, sizeof(garbage));
    files.plain = file_in(directory, "probe-manager-plain.ttf", false);
    files.same_name = file_in(directory, "probe-manager-same-name.ttf", false);
    files.never = file_in(directory, "probe-manager-never.ttf", false);
    files.collection = file_in(directory, "probe-manager-collection.ttc", false);
    files.garbage = file_in(directory, "probe-manager-garbage.ttf", false);
    files.missing = file_in(directory, "probe-manager-missing.ttf", false);
    files.directory = file_in(directory, "probe-manager-directory", true);
    files.listed = file_in(directory, "probe-manager-listed.ttf", false);
    files.described = file_in(directory, "probe-manager-described.ttf", false);
}

static void constants(int unused)
{
#define CONSTANT(name)                                                                             \
    {                                                                                              \
        #name, name                                                                                \
    }
    static const struct {
        const char *label;
        long value;
    } values[] = {
        CONSTANT(kCTFontManagerErrorFileNotFound),
        CONSTANT(kCTFontManagerErrorInsufficientPermissions),
        CONSTANT(kCTFontManagerErrorUnrecognizedFormat),
        CONSTANT(kCTFontManagerErrorInvalidFontData),
        CONSTANT(kCTFontManagerErrorAlreadyRegistered),
        CONSTANT(kCTFontManagerErrorExceededResourceLimit),
        CONSTANT(kCTFontManagerErrorAssetNotFound),
        CONSTANT(kCTFontManagerErrorNotRegistered),
        CONSTANT(kCTFontManagerErrorInUse),
        CONSTANT(kCTFontManagerErrorSystemRequired),
        CONSTANT(kCTFontManagerErrorRegistrationFailed),
        CONSTANT(kCTFontManagerErrorMissingEntitlement),
        CONSTANT(kCTFontManagerErrorInsufficientInfo),
        CONSTANT(kCTFontManagerErrorCancelledByUser),
        CONSTANT(kCTFontManagerErrorDuplicatedName),
        CONSTANT(kCTFontManagerErrorInvalidFilePath),
        CONSTANT(kCTFontManagerErrorUnsupportedScope),
        CONSTANT(kCTFontManagerScopeNone),
        CONSTANT(kCTFontManagerScopeProcess),
        CONSTANT(kCTFontManagerScopePersistent),
        CONSTANT(kCTFontManagerScopeSession),
        CONSTANT(kCTFontManagerScopeUser),
        CONSTANT(kCTFontManagerAutoActivationDefault),
        CONSTANT(kCTFontManagerAutoActivationDisabled),
        CONSTANT(kCTFontManagerAutoActivationEnabled),
    };
#undef CONSTANT

    (void)unused;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        probe_note("constant", "name=%s value=%ld", values[i].label, values[i].value);
    line_begin("constant-string");
    put_string("kCTFontManagerErrorDomain", kCTFontManagerErrorDomain);
    put_string("kCTFontManagerErrorFontURLsKey", kCTFontManagerErrorFontURLsKey);
    put_string("kCTFontManagerRegisteredFontsChangedNotification",
               kCTFontManagerRegisteredFontsChangedNotification);
    put_string("kCTFontManagerBundleIdentifier", kCTFontManagerBundleIdentifier);
    line_end();
}

// put_failure writes an error's domain, code and userInfo keys, and the files it names
// under kCTFontManagerErrorFontURLsKey.
static void put_failure(CFErrorRef error)
{
    put_error(error);
    if (error != NULL) {
        CFDictionaryRef const info = CFErrorCopyUserInfo(error);

        if (info != NULL)
            put_keyed("urls", CFDictionaryGetValue(info, kCTFontManagerErrorFontURLsKey));
    }
}

// outcome writes what a call that registers or unregisters answered.
static void outcome(const char *check, const char *name, bool ok, CFErrorRef error)
{
    line_begin(check);
    put_word("case", name);
    put_word("ok", ok ? "true" : "false");
    put_failure(error);
    line_end();
}

static void register_url(const char *name, CFURLRef url)
{
    CFErrorRef error = NULL;

    asking = name;
    bool const ok = CTFontManagerRegisterFontsForURL(url, kCTFontManagerScopeProcess, &error);

    outcome("register", name, ok, error);
}

static void unregister_url(const char *name, CFURLRef url)
{
    CFErrorRef error = NULL;

    asking = name;
    bool const ok = CTFontManagerUnregisterFontsForURL(url, kCTFontManagerScopeProcess, &error);

    outcome("unregister", name, ok, error);
}

// The notification that the registered fonts changed, counted for each centre it might
// come through.
struct tally {
    const char *centre;
    long count;
    bool object;
    CFDictionaryRef info;
};

static struct tally local = {.centre = "local"};
static struct tally distributed = {.centre = "distributed"};

static void heard(CFNotificationCenterRef centre, void *observer, CFNotificationName name,
                  const void *object, CFDictionaryRef info)
{
    struct tally *const tally = observer;

    (void)centre;
    (void)name;
    tally->count++;
    tally->object = object != NULL;
    tally->info = info == NULL ? NULL : CFRetain(info);
}

static void observe(void)
{
    CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), &local, heard,
                                    kCTFontManagerRegisteredFontsChangedNotification, NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), &distributed, heard,
                                    kCTFontManagerRegisteredFontsChangedNotification, NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
}

static void stop_observing(void)
{
    CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetLocalCenter(), &local);
    CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetDistributedCenter(),
                                            &distributed);
}

static void put_tally(const char *phase, struct tally *tally)
{
    line_begin("notification");
    put_word("phase", phase);
    put_word("centre", tally->centre);
    put_long("count", tally->count);
    if (tally->count > 0) {
        put_word("object", tally->object ? "yes" : "no");
        fputs(" info=", stdout);
        put_keys(tally->info);
    }
    line_end();
    tally->count = 0;
    tally->object = false;
    tally->info = NULL;
}

// listen_for runs the run loop for half a second and writes what each centre delivered since
// the last call.
static void listen_for(const char *phase)
{
    asking = "CFRunLoopRunInMode";
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
    put_tally(phase, &local);
    put_tally(phase, &distributed);
}

static void supported(int unused)
{
    const struct {
        const char *label;
        CFURLRef url;
    } asked[] = {
        {"ttf", files.plain},       {"ttc", files.collection},      {"garbage", files.garbage},
        {"missing", files.missing}, {"directory", files.directory},
    };

    (void)unused;
    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        asking = asked[i].label;
        probe_note("supported", "case=%s value=%s", asked[i].label,
                   CTFontManagerIsSupportedFont(asked[i].url) ? "true" : "false");
    }
}

static void scopes(const char *when)
{
    const struct {
        const char *label;
        CFURLRef url;
    } asked[] = {
        {"plain", files.plain},           {"same-name", files.same_name}, {"never", files.never},
        {"collection", files.collection}, {"missing", files.missing},
    };

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        asking = asked[i].label;
        probe_note("scope", "when=%s case=%s value=%ld", when, asked[i].label,
                   (long)CTFontManagerGetScopeForURL(asked[i].url));
    }
}

static void described(const char *check, const char *name, CFArrayRef descriptors)
{
    line_begin(check);
    put_word("case", name);
    put_names(descriptors, 8);
    line_end();
}

// descriptions asks for the descriptors of one file and of its bytes, without registering
// anything.
static void descriptions(int which)
{
    const struct {
        const char *label;
        CFURLRef url;
        CFDataRef data;
    } asked[] = {
        {"ttf", files.plain, plain_data},         {"ttc", files.collection, collection_data},
        {"garbage", files.garbage, garbage_data}, {"missing", files.missing, NULL},
        {"directory", files.directory, NULL},
    };

    asking = "CTFontManagerCreateFontDescriptorsFromURL";
    described("descriptors-from-url", asked[which].label,
              CTFontManagerCreateFontDescriptorsFromURL(asked[which].url));
    if (asked[which].data == NULL)
        return;
    asking = "CTFontManagerCreateFontDescriptorsFromData";
    described("descriptors-from-data", asked[which].label,
              CTFontManagerCreateFontDescriptorsFromData(asked[which].data));
    asking = "CTFontManagerCreateFontDescriptorFromData";
    line_begin("descriptor-from-data");
    put_word("case", asked[which].label);
    put_descriptor(CTFontManagerCreateFontDescriptorFromData(asked[which].data));
    line_end();
}

static void lookup(const char *name, CFStringRef postscript_name)
{
    asking = "CTFontCreateWithName";
    line_begin("lookup");
    put_word("case", name);
    put_string("asked", postscript_name);
    put_font(CTFontCreateWithName(postscript_name, 12, NULL));
    line_end();
}

// data_only asks whether a font that exists only as a descriptor made from data, and was
// never registered, is found by name.
static void data_only(int unused)
{
    size_t length = 0;
    unsigned char *const bytes =
        font_bytes("Probe Data", "Regular", "ProbeData-Regular", 400, &length);

    (void)unused;
    asking = "CTFontManagerCreateFontDescriptorFromData";
    CTFontDescriptorRef const descriptor =
        CTFontManagerCreateFontDescriptorFromData(data_of(bytes, length));

    line_begin("data-only");
    put_word("case", "font-from-descriptor");
    put_font(descriptor == NULL ? NULL : CTFontCreateWithFontDescriptor(descriptor, 12, NULL));
    line_end();
    lookup("data-only-by-name", CFSTR("ProbeData-Regular"));
}

static bool holds_file(CFArrayRef urls, CFURLRef wanted)
{
    CFStringRef const name = CFURLCopyLastPathComponent(wanted);

    if (urls == NULL)
        return false;
    for (CFIndex i = 0; i < CFArrayGetCount(urls); i++) {
        CFStringRef const other = CFURLCopyLastPathComponent(CFArrayGetValueAtIndex(urls, i));
        bool const same = other != NULL && CFEqual(other, name);

        if (other != NULL)
            CFRelease(other);
        if (same)
            return true;
    }
    return false;
}

static void put_count(const char *key, CFArrayRef array)
{
    if (array == NULL)
        put_word(key, "null");
    else
        put_long(key, (long)CFArrayGetCount(array));
}

// lists counts the manager's lists and says whether the plain font is in each.
static void lists(const char *when)
{
    asking = "CTFontManagerCopyAvailableFontURLs";
    CFArrayRef const urls = CTFontManagerCopyAvailableFontURLs();
    asking = "CTFontManagerCopyAvailablePostScriptNames";
    CFArrayRef const names = CTFontManagerCopyAvailablePostScriptNames();
    asking = "CTFontManagerCopyAvailableFontFamilyNames";
    CFArrayRef const families = CTFontManagerCopyAvailableFontFamilyNames();

    line_begin("lists");
    put_word("when", when);
    put_count("urls", urls);
    put_word("ours-url", holds_file(urls, files.plain) ? "yes" : "no");
    put_count("postscript-names", names);
    put_word("ours-name", holds_string(names, PLAIN_NAME) ? "yes" : "no");
    put_count("families", families);
    put_word("ours-family", holds_string(families, PLAIN_FAMILY) ? "yes" : "no");
    line_end();
}

// held asks whether a font made while its file was registered still works afterwards.
static void held(CTFontRef font)
{
    UniChar const character = 'a';
    CGGlyph glyph = 0;

    asking = "CTFontGetGlyphsForCharacters";
    bool const found = CTFontGetGlyphsForCharacters(font, &character, &glyph, 1);

    line_begin("held-font");
    put_string("ps", CTFontCopyPostScriptName(font));
    put_word("glyph-found", found ? "true" : "false");
    put_long("glyph", (long)glyph);
    put_double("advance",
               CTFontGetAdvancesForGlyphs(font, kCTFontOrientationDefault, &glyph, NULL, 1));
    line_end();
}

static void files_by_url(int unused)
{
    CTFontRef font;

    (void)unused;
    observe();
    listen_for("before");
    scopes("before");
    lists("before");
    register_url("first", files.plain);
    listen_for("register");
    register_url("same-url-again", files.plain);
    register_url("other-file-same-postscript-name", files.same_name);
    register_url("missing", files.missing);
    register_url("garbage", files.garbage);
    register_url("directory", files.directory);
    register_url("collection", files.collection);
    scopes("registered");
    lists("registered");
    lookup("registered", PLAIN_NAME);
    lookup("registered-collection-one", CFSTR("ProbeCollection-One"));
    lookup("registered-collection-two", CFSTR("ProbeCollection-Two"));
    font = CTFontCreateWithName(PLAIN_NAME, 12, NULL);

    listen_for("settle");
    unregister_url("registered", files.plain);
    listen_for("unregister");
    unregister_url("registered-twice", files.plain);
    unregister_url("never-registered", files.never);
    unregister_url("other-file-same-postscript-name", files.same_name);
    unregister_url("missing", files.missing);
    unregister_url("garbage", files.garbage);
    unregister_url("directory", files.directory);
    unregister_url("collection", files.collection);
    scopes("unregistered");
    lists("unregistered");
    held(font);
    lookup("unregistered", PLAIN_NAME);
    stop_observing();
}

static void graphics_font(int unused)
{
    size_t length = 0;
    unsigned char *const bytes =
        font_bytes("Probe Graphics", "Regular", "ProbeGraphics-Regular", 400, &length);
    CGDataProviderRef const provider = CGDataProviderCreateWithCFData(data_of(bytes, length));
    CGFontRef const font = CGFontCreateWithDataProvider(provider);
    CFErrorRef error = NULL;
    bool ok;

    (void)unused;
    observe();
    if (font == NULL) {
        probe_note("register-graphics-font", "case=first font=null");
        return;
    }
    asking = "CTFontManagerRegisterGraphicsFont";
    ok = CTFontManagerRegisterGraphicsFont(font, &error);
    outcome("register-graphics-font", "first", ok, error);
    listen_for("register-graphics-font");
    error = NULL;
    asking = "CTFontManagerRegisterGraphicsFont";
    ok = CTFontManagerRegisterGraphicsFont(font, &error);
    outcome("register-graphics-font", "again", ok, error);
    lookup("graphics-font-registered", CFSTR("ProbeGraphics-Regular"));
    error = NULL;
    asking = "CTFontManagerUnregisterGraphicsFont";
    ok = CTFontManagerUnregisterGraphicsFont(font, &error);
    outcome("unregister-graphics-font", "registered", ok, error);
    listen_for("unregister-graphics-font");
    error = NULL;
    asking = "CTFontManagerUnregisterGraphicsFont";
    ok = CTFontManagerUnregisterGraphicsFont(font, &error);
    outcome("unregister-graphics-font", "twice", ok, error);
    lookup("graphics-font-unregistered", CFSTR("ProbeGraphics-Regular"));
    stop_observing();
}

// What the handler of a call that takes a list was told: how often it ran, how often
// with done set, how many errors in all, and the first of them.
static struct {
    long calls;
    long done;
    long errors;
    CFErrorRef first;
} progress;

static bool (^const watch)(CFArrayRef, bool) = ^bool(CFArrayRef errors, bool done) {
  progress.calls++;
  progress.done += done;
  if (errors != NULL && CFArrayGetCount(errors) > 0) {
      progress.errors += CFArrayGetCount(errors);
      if (progress.first == NULL)
          progress.first = (CFErrorRef)CFRetain(CFArrayGetValueAtIndex(errors, 0));
  }
  return true;
};

// reported gives the handler half a second to be called, then writes what it was told
// and which notifications came.
static void reported(const char *check, const char *name)
{
    char phase[96];

    snprintf(phase, sizeof(phase), "%s:%s", check, name);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
    line_begin(check);
    put_word("case", name);
    put_long("handler-calls", progress.calls);
    put_long("done-calls", progress.done);
    put_long("errors", progress.errors);
    if (progress.first != NULL)
        put_failure(progress.first);
    line_end();
    put_tally(phase, &local);
    put_tally(phase, &distributed);
    memset(&progress, 0, sizeof(progress));
}

static void files_by_list(int unused)
{
    CFArrayRef const good = array_of((const void *[]){files.listed}, 1);
    CFArrayRef const mixed = array_of((const void *[]){files.listed, files.missing}, 2);

    (void)unused;
    observe();
    asking = "CTFontManagerRegisterFontURLs";
    CTFontManagerRegisterFontURLs(good, kCTFontManagerScopeProcess, true, watch);
    reported("register-urls", "one-good");
    lookup("urls-registered", CFSTR("ProbeListed-Regular"));
    asking = "CTFontManagerRegisterFontURLs";
    CTFontManagerRegisterFontURLs(mixed, kCTFontManagerScopeProcess, true, watch);
    reported("register-urls", "registered-and-missing");
    asking = "CTFontManagerUnregisterFontURLs";
    CTFontManagerUnregisterFontURLs(mixed, kCTFontManagerScopeProcess, watch);
    reported("unregister-urls", "registered-and-missing");
    asking = "CTFontManagerUnregisterFontURLs";
    CTFontManagerUnregisterFontURLs(good, kCTFontManagerScopeProcess, watch);
    reported("unregister-urls", "not-registered");
    lookup("urls-unregistered", CFSTR("ProbeListed-Regular"));
    stop_observing();
}

// Unregistering the same descriptors a second time stops the process on macOS 26.3, so that
// question is asked only when `twice` is set, in a group of its own.
static void files_by_descriptor(int twice)
{
    CFArrayRef const descriptors = CTFontManagerCreateFontDescriptorsFromURL(files.described);

    observe();
    if (descriptors == NULL) {
        probe_note("register-descriptors", "case=from-url descriptors=null");
        return;
    }
    asking = "CTFontManagerRegisterFontDescriptors";
    CTFontManagerRegisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, true, watch);
    reported("register-descriptors", "from-url");
    lookup("descriptors-registered", CFSTR("ProbeDescribed-Regular"));
    probe_note("scope", "when=descriptors-registered case=described value=%ld",
               (long)CTFontManagerGetScopeForURL(files.described));
    asking = "CTFontManagerUnregisterFontDescriptors";
    CTFontManagerUnregisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, watch);
    reported("unregister-descriptors", "registered");
    if (twice) {
        asking = "CTFontManagerUnregisterFontDescriptors";
        CTFontManagerUnregisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, watch);
        reported("unregister-descriptors", "twice");
    }
    lookup("descriptors-unregistered", CFSTR("ProbeDescribed-Regular"));
    stop_observing();
}

// auto_activation reads the setting. The probe is a bare program, so it may have no
// bundle identifier of its own; the line says which identifier was asked.
static void auto_activation(int which)
{
    CFStringRef const identifiers[] = {
        NULL,
        kCTFontManagerBundleIdentifier,
        CFBundleGetIdentifier(CFBundleGetMainBundle()),
        CFSTR("org.example.no-such-application"),
    };
    static const char *const labels[] = {"null", "font-manager", "main-bundle", "unknown"};

    line_begin("auto-activation");
    put_word("case", labels[which]);
    put_string("identifier", identifiers[which]);
    asking = "CTFontManagerGetAutoActivationSetting";
    put_long("value", (long)CTFontManagerGetAutoActivationSetting(identifiers[which]));
    line_end();
}

static const struct group {
    const char *name;
    void (*ask)(int which);
    int which;
} groups[] = {
    {"constants", constants, 0},
    {"supported", supported, 0},
    {"describe-ttf", descriptions, 0},
    {"describe-ttc", descriptions, 1},
    {"describe-garbage", descriptions, 2},
    {"describe-missing", descriptions, 3},
    {"describe-directory", descriptions, 4},
    {"data-only", data_only, 0},
    {"files-by-url", files_by_url, 0},
    {"graphics-font", graphics_font, 0},
    {"files-by-list", files_by_list, 0},
    {"files-by-descriptor", files_by_descriptor, 0},
    {"files-by-descriptor-twice", files_by_descriptor, 1},
    {"auto-activation-null", auto_activation, 0},
    {"auto-activation-font-manager", auto_activation, 1},
    {"auto-activation-main-bundle", auto_activation, 2},
    {"auto-activation-unknown", auto_activation, 3},
};

static const char *volatile current_group;

static void say(const char *text)
{
    (void)write(STDOUT_FILENO, text, strlen(text));
}

// stopped writes the last line of a group that a signal ends. The line it cut short, if
// there is one, is already out, because a group does not buffer its output.
static void stopped(int number)
{
    char digits[] = {(char)('0' + number / 10), (char)('0' + number % 10), '\0'};

    say("\nstopped group=");
    say(current_group);
    say(" signal=");
    say(digits);
    say(" call=");
    say(asking);
    say("\n");
    _exit(100 + number);
}

static int ask_group(const char *directory, const char *name)
{
    static int const signals[] = {SIGSEGV, SIGBUS, SIGABRT, SIGILL,
                                  SIGTRAP, SIGFPE, SIGSYS,  SIGALRM};

    setvbuf(stdout, NULL, _IONBF, 0);
    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        if (strcmp(groups[i].name, name) != 0)
            continue;
        current_group = groups[i].name;
        for (size_t n = 0; n < sizeof(signals) / sizeof(signals[0]); n++)
            signal(signals[n], stopped);
        alarm(30);
        find_files(directory);
        groups[i].ask(groups[i].which);
        return 0;
    }
    return 2;
}

int main(int argc, char **argv)
{
    static struct scratch scratch;
    char self[PATH_MAX];
    int failed = 0;

    if (argc == 4 && strcmp(argv[1], "group") == 0)
        return ask_group(argv[2], argv[3]);

    must(realpath(argv[0], self) != NULL, "realpath");
    probe_enter(argc, argv);
    alarm(0); // each group has an alarm of its own
    scratch_open(&scratch);
    make_files(&scratch);

    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        char *const arguments[] = {self, "group", scratch.directory, (char *)groups[i].name, NULL};
        pid_t child = 0;
        int status = 0;

        fflush(stdout);
        errno = posix_spawn(&child, self, NULL, NULL, arguments, environ);
        if (errno != 0 || waitpid(child, &status, 0) != child) {
            probe_note("group", "name=%s not-run errno=%d", groups[i].name, errno);
            failed = 1;
            continue;
        }
        probe_note("group", "name=%s signal=%d", groups[i].name, signal_of(status));
        // A group that ended by itself but not with 0 could not ask its questions.
        if (signal_of(status) == 0 && status != 0)
            failed = 1;
    }

    scratch_close(&scratch);
    return failed;
}
