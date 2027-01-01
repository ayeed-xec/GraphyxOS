// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The font manager. What registering and unregistering a font file answers, and with which
// error, for a good file, the same file again, another file of the same PostScript name, a
// missing file, a file that is no font, a directory and a two-face collection; what the
// manager's lists, scopes and lookups by name say before and after; which notification
// centre tells a program that the registered fonts changed; and the values of the error
// constants.
//
// Every registration is for this process only (kCTFontManagerScopeProcess) and is undone
// before the probe ends. The auto-activation setting is read and never set. The font
// files are the test font, in a fresh directory under $TMPDIR that the probe removes.

#include "../../probe.h"
#include "../describe.h"
#include "../testfont.h"
#include "ttc.h"

// Programs still call CTFontManagerRegisterGraphicsFont and its like after Apple marked
// them deprecated, so the probe asks about them too.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#define PLAIN_NAME CFSTR("ProbeManager-Regular")
#define PLAIN_FAMILY CFSTR("Probe Manager")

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

static void make_files(struct scratch *scratch)
{
    static const char garbage[64] = "these bytes are not a font file of any kind";
    size_t length = 0, one_length = 0, two_length = 0, collection_length = 0;
    unsigned char *bytes =
        font_bytes("Probe Manager", "Regular", "ProbeManager-Regular", 400, &length);
    unsigned char *const one =
        font_bytes("Probe Collection", "One", "ProbeCollection-One", 400, &one_length);
    unsigned char *const two =
        font_bytes("Probe Collection", "Two", "ProbeCollection-Two", 700, &two_length);
    unsigned char *const collection =
        ttc_wrap(one, one_length, two, two_length, &collection_length);

    must(collection != NULL, "ttc_wrap");
    files.plain = scratch_file(scratch, "probe-manager-plain.ttf", bytes, length);
    plain_data = data_of(bytes, length);
    bytes = font_bytes("Probe Manager", "Regular", "ProbeManager-Regular", 500, &length);
    files.same_name = scratch_file(scratch, "probe-manager-same-name.ttf", bytes, length);
    bytes = font_bytes("Probe Manager", "Never", "ProbeManager-Never", 400, &length);
    files.never = scratch_file(scratch, "probe-manager-never.ttf", bytes, length);
    files.collection =
        scratch_file(scratch, "probe-manager-collection.ttc", collection, collection_length);
    collection_data = data_of(collection, collection_length);
    files.garbage = scratch_file(scratch, "probe-manager-garbage.ttf", garbage, sizeof(garbage));
    garbage_data = data_of(garbage, sizeof(garbage));
    files.missing = url_of(scratch_path(scratch, "probe-manager-missing.ttf"), false);
    files.directory = scratch_directory(scratch, "probe-manager-directory");
    bytes = font_bytes("Probe Listed", "Regular", "ProbeListed-Regular", 400, &length);
    files.listed = scratch_file(scratch, "probe-manager-listed.ttf", bytes, length);
    bytes = font_bytes("Probe Described", "Regular", "ProbeDescribed-Regular", 400, &length);
    files.described = scratch_file(scratch, "probe-manager-described.ttf", bytes, length);
}

static void constants(void)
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
    bool const ok = CTFontManagerRegisterFontsForURL(url, kCTFontManagerScopeProcess, &error);

    outcome("register", name, ok, error);
}

static void unregister_url(const char *name, CFURLRef url)
{
    CFErrorRef error = NULL;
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
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
    put_tally(phase, &local);
    put_tally(phase, &distributed);
}

static void supported(void)
{
    const struct {
        const char *label;
        CFURLRef url;
    } asked[] = {
        {"ttf", files.plain},       {"ttc", files.collection},      {"garbage", files.garbage},
        {"missing", files.missing}, {"directory", files.directory},
    };

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++)
        probe_note("supported", "case=%s value=%s", asked[i].label,
                   CTFontManagerIsSupportedFont(asked[i].url) ? "true" : "false");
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

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++)
        probe_note("scope", "when=%s case=%s value=%ld", when, asked[i].label,
                   (long)CTFontManagerGetScopeForURL(asked[i].url));
}

static void described(const char *check, const char *name, CFArrayRef descriptors)
{
    line_begin(check);
    put_word("case", name);
    put_names(descriptors, 8);
    line_end();
}

// descriptions asks for the descriptors of a file and of its bytes, without registering
// anything.
static void descriptions(void)
{
    const struct {
        const char *label;
        CFURLRef url;
        CFDataRef data;
    } asked[] = {
        {"ttf", files.plain, plain_data},
        {"ttc", files.collection, collection_data},
        {"garbage", files.garbage, garbage_data},
    };

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        described("descriptors-from-url", asked[i].label,
                  CTFontManagerCreateFontDescriptorsFromURL(asked[i].url));
        described("descriptors-from-data", asked[i].label,
                  CTFontManagerCreateFontDescriptorsFromData(asked[i].data));
        line_begin("descriptor-from-data");
        put_word("case", asked[i].label);
        put_descriptor(CTFontManagerCreateFontDescriptorFromData(asked[i].data));
        line_end();
    }
    described("descriptors-from-url", "missing",
              CTFontManagerCreateFontDescriptorsFromURL(files.missing));
    described("descriptors-from-url", "directory",
              CTFontManagerCreateFontDescriptorsFromURL(files.directory));
}

static void lookup(const char *name, CFStringRef postscript_name)
{
    line_begin("lookup");
    put_word("case", name);
    put_string("asked", postscript_name);
    put_font(CTFontCreateWithName(postscript_name, 12, NULL));
    line_end();
}

// data_only asks whether a font that exists only as a descriptor made from data, and was
// never registered, is found by name.
static void data_only(void)
{
    size_t length = 0;
    unsigned char *const bytes =
        font_bytes("Probe Data", "Regular", "ProbeData-Regular", 400, &length);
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
    CFArrayRef const urls = CTFontManagerCopyAvailableFontURLs();
    CFArrayRef const names = CTFontManagerCopyAvailablePostScriptNames();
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
    bool const found = CTFontGetGlyphsForCharacters(font, &character, &glyph, 1);

    line_begin("held-font");
    put_string("ps", CTFontCopyPostScriptName(font));
    put_word("glyph-found", found ? "true" : "false");
    put_long("glyph", (long)glyph);
    put_double("advance",
               CTFontGetAdvancesForGlyphs(font, kCTFontOrientationDefault, &glyph, NULL, 1));
    line_end();
}

static void files_by_url(void)
{
    CTFontRef font;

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
}

static void graphics_font(void)
{
    size_t length = 0;
    unsigned char *const bytes =
        font_bytes("Probe Graphics", "Regular", "ProbeGraphics-Regular", 400, &length);
    CGDataProviderRef const provider = CGDataProviderCreateWithCFData(data_of(bytes, length));
    CGFontRef const font = CGFontCreateWithDataProvider(provider);
    CFErrorRef error = NULL;
    bool ok;

    if (font == NULL) {
        probe_note("register-graphics-font", "case=first font=null");
        return;
    }
    ok = CTFontManagerRegisterGraphicsFont(font, &error);
    outcome("register-graphics-font", "first", ok, error);
    listen_for("register-graphics-font");
    error = NULL;
    ok = CTFontManagerRegisterGraphicsFont(font, &error);
    outcome("register-graphics-font", "again", ok, error);
    lookup("graphics-font-registered", CFSTR("ProbeGraphics-Regular"));
    error = NULL;
    ok = CTFontManagerUnregisterGraphicsFont(font, &error);
    outcome("unregister-graphics-font", "registered", ok, error);
    listen_for("unregister-graphics-font");
    error = NULL;
    ok = CTFontManagerUnregisterGraphicsFont(font, &error);
    outcome("unregister-graphics-font", "twice", ok, error);
    lookup("graphics-font-unregistered", CFSTR("ProbeGraphics-Regular"));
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

static void files_by_list(void)
{
    CFArrayRef const good = array_of((const void *[]){files.listed}, 1);
    CFArrayRef const mixed = array_of((const void *[]){files.listed, files.missing}, 2);

    CTFontManagerRegisterFontURLs(good, kCTFontManagerScopeProcess, true, watch);
    reported("register-urls", "one-good");
    lookup("urls-registered", CFSTR("ProbeListed-Regular"));
    CTFontManagerRegisterFontURLs(mixed, kCTFontManagerScopeProcess, true, watch);
    reported("register-urls", "registered-and-missing");
    CTFontManagerUnregisterFontURLs(mixed, kCTFontManagerScopeProcess, watch);
    reported("unregister-urls", "registered-and-missing");
    CTFontManagerUnregisterFontURLs(good, kCTFontManagerScopeProcess, watch);
    reported("unregister-urls", "not-registered");
    lookup("urls-unregistered", CFSTR("ProbeListed-Regular"));
}

static void files_by_descriptor(void)
{
    CFArrayRef const descriptors = CTFontManagerCreateFontDescriptorsFromURL(files.described);

    if (descriptors == NULL) {
        probe_note("register-descriptors", "case=from-url descriptors=null");
        return;
    }
    CTFontManagerRegisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, true, watch);
    reported("register-descriptors", "from-url");
    lookup("descriptors-registered", CFSTR("ProbeDescribed-Regular"));
    probe_note("scope", "when=descriptors-registered case=described value=%ld",
               (long)CTFontManagerGetScopeForURL(files.described));
    CTFontManagerUnregisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, watch);
    reported("unregister-descriptors", "registered");
    CTFontManagerUnregisterFontDescriptors(descriptors, kCTFontManagerScopeProcess, watch);
    reported("unregister-descriptors", "twice");
    lookup("descriptors-unregistered", CFSTR("ProbeDescribed-Regular"));
}

// auto_activation reads the setting. The probe is a bare program, so it may have no
// bundle identifier of its own; the line says which identifier was asked.
static void auto_activation(void)
{
    CFStringRef const identifiers[] = {
        NULL,
        kCTFontManagerBundleIdentifier,
        CFBundleGetIdentifier(CFBundleGetMainBundle()),
        CFSTR("org.example.no-such-application"),
    };
    static const char *const labels[] = {"null", "font-manager", "main-bundle", "unknown"};

    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        line_begin("auto-activation");
        put_word("case", labels[i]);
        put_string("identifier", identifiers[i]);
        put_long("value", (long)CTFontManagerGetAutoActivationSetting(identifiers[i]));
        line_end();
    }
}

int main(int argc, char **argv)
{
    static struct scratch scratch;

    probe_enter(argc, argv);
    constants();
    scratch_open(&scratch);
    make_files(&scratch);

    supported();
    scopes("before");
    descriptions();
    data_only();
    observe();
    listen_for("before");
    lists("before");
    files_by_url();
    graphics_font();
    files_by_list();
    files_by_descriptor();
    auto_activation();

    stop_observing();
    scratch_close(&scratch);
    return 0;
}
