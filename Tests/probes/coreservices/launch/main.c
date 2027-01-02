// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Answers and errors of the Launch Services queries, the quarantine keys, and Apple event data in
// memory. It opens, registers and changes nothing and sends no event. Of applications that are
// not macOS's own it prints only that there is one: which ones a person has is not our business.

#include "../coreservices.h"

#include <dlfcn.h>

static const char *place(CFURLRef url, char out[TEXT_SIZE])
{
    UInt8 path[2048] = "";
    if (url == NULL)
        return "none";
    if (!CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)))
        return "not-a-file";
    if (strncmp((const char *)path, "/System/", 8) != 0)
        return "other";
    snprintf(out, TEXT_SIZE, "%s", (const char *)path);
    return out;
}

// The domain and code of an error, which this releases.
static const char *error_text(CFErrorRef error, char out[TEXT_SIZE])
{
    char domain[TEXT_SIZE];
    if (error == NULL)
        return "none";
    snprintf(out, TEXT_SIZE, "%.200s:%ld", text_of(CFErrorGetDomain(error), domain),
             (long)CFErrorGetCode(error));
    CFRelease(error);
    return out;
}

static void applications(const char *check, const char *asked, CFArrayRef list, CFErrorRef error)
{
    char path[TEXT_SIZE];
    char reason[TEXT_SIZE];
    CFIndex others = 0;
    const CFIndex count = list != NULL ? CFArrayGetCount(list) : 0;

    for (CFIndex i = 0; i < count; i++) {
        const char *const where = place(CFArrayGetValueAtIndex(list, i), path);
        if (where == path)
            probe_note(check, "asked=%s system-application=%s", asked, where);
        else
            others++;
    }
    probe_note(check, "asked=%s array=%s others=%s error=%s", asked, list != NULL ? "yes" : "null",
               others > 0 ? "some" : "none", error_text(error, reason));
    if (list != NULL)
        CFRelease(list);
}

static void by_identifier(void)
{
    static const char *const names[] = {"com.apple.TextEdit", "com.apple.textedit",
                                        "com.apple.finder", "org.graphyx.not-there", ""};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CFStringRef const name = CFStringCreateWithCString(NULL, names[i], kCFStringEncodingUTF8);
        CFErrorRef error = NULL;
        const double begin = now_ms();
        CFArrayRef const list = LSCopyApplicationURLsForBundleIdentifier(name, &error);
        probe_note("time", "call=by-identifier n=%zu ms=%.3f", i, now_ms() - begin);
        applications("by-identifier", names[i][0] != '\0' ? names[i] : "empty", list, error);
        CFRelease(name);
    }
}

static void by_url(void)
{
    static const char *const urls[] = {"https://example.org/",
                                       "mailto:nobody@example.org",
                                       "x-apple.systempreferences:",
                                       "graphyx-not-there://x",
                                       "file:///nonexistent-folder/file.txt",
                                       "file:///System/Library/CoreServices/SystemVersion.plist",
                                       "file:///System/",
                                       "no-scheme"};
    for (size_t i = 0; i < sizeof(urls) / sizeof(urls[0]); i++) {
        CFURLRef const url = CFURLCreateWithBytes(
            NULL, (const UInt8 *)urls[i], (CFIndex)strlen(urls[i]), kCFStringEncodingUTF8, NULL);
        char path[TEXT_SIZE];
        char reason[TEXT_SIZE];
        CFErrorRef error = NULL;
        must(url != NULL, "url");
        CFURLRef const application = LSCopyDefaultApplicationURLForURL(url, kLSRolesAll, &error);
        probe_note("default-for-url", "asked=%s application=%s error=%s", urls[i],
                   place(application, path), error_text(error, reason));
        if (application != NULL)
            CFRelease(application);
        applications("all-for-url", urls[i], LSCopyApplicationURLsForURL(url, kLSRolesAll), NULL);
        CFRelease(url);
    }
}

static void by_type(void)
{
    static const struct {
        const char *name;
        LSRolesMask roles;
    } cases[] = {{"public.plain-text", kLSRolesAll},   {"public.plain-text", kLSRolesEditor},
                 {"public.plain-text", kLSRolesShell}, {"public.folder", kLSRolesAll},
                 {"public.data", kLSRolesAll},         {"org.graphyx.not-there", kLSRolesAll}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CFStringRef const type =
            CFStringCreateWithCString(NULL, cases[i].name, kCFStringEncodingUTF8);
        char path[TEXT_SIZE];
        char reason[TEXT_SIZE];
        CFErrorRef error = NULL;
        CFURLRef const application =
            LSCopyDefaultApplicationURLForContentType(type, cases[i].roles, &error);
        probe_note("default-for-type", "asked=%s roles=%#x application=%s error=%s", cases[i].name,
                   (unsigned)cases[i].roles, place(application, path), error_text(error, reason));
        if (application != NULL)
            CFRelease(application);
        CFRelease(type);
    }
}

static void handlers(void)
{
    static const char *const schemes[] = {"https", "HTTPS", "graphyx-not-there", ""};
    for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {
        CFStringRef const scheme =
            CFStringCreateWithCString(NULL, schemes[i], kCFStringEncodingUTF8);
        CFStringRef const handler = LSCopyDefaultHandlerForURLScheme(scheme);
        probe_note("handler", "scheme=%s present=%d", schemes[i][0] != '\0' ? schemes[i] : "empty",
                   handler != NULL);
        if (handler != NULL)
            CFRelease(handler);
        CFRelease(scheme);
    }
}

// Other people's applications are not counted either, only whether there are any.
static void role_handlers(void)
{
    static const char *const types[] = {"public.plain-text", "org.graphyx.not-there"};
    static const char *const schemes[] = {"https", "graphyx-not-there"};
    for (size_t i = 0; i < 2; i++) {
        CFStringRef const type = CFStringCreateWithCString(NULL, types[i], kCFStringEncodingUTF8);
        CFStringRef const scheme =
            CFStringCreateWithCString(NULL, schemes[i], kCFStringEncodingUTF8);
        CFArrayRef const for_type = LSCopyAllRoleHandlersForContentType(type, kLSRolesAll);
        CFArrayRef const for_scheme = LSCopyAllHandlersForURLScheme(scheme);
        CFStringRef const handler = LSCopyDefaultRoleHandlerForContentType(type, kLSRolesAll);
        probe_note("role-handlers", "type=%s array=%d empty=%d default=%d", types[i],
                   for_type != NULL, for_type == NULL || CFArrayGetCount(for_type) == 0,
                   handler != NULL);
        probe_note("scheme-handlers", "scheme=%s array=%d empty=%d", schemes[i], for_scheme != NULL,
                   for_scheme == NULL || CFArrayGetCount(for_scheme) == 0);
        if (for_type != NULL)
            CFRelease(for_type);
        if (for_scheme != NULL)
            CFRelease(for_scheme);
        if (handler != NULL)
            CFRelease(handler);
        CFRelease(type);
        CFRelease(scheme);
    }
}

static void display_names(void)
{
    static const char *const urls[] = {"file:///System/Applications/TextEdit.app/",
                                       "file:///System/Library/",
                                       "file:///nonexistent-folder/a.txt", "https://example.org/a"};
    for (size_t i = 0; i < sizeof(urls) / sizeof(urls[0]); i++) {
        CFURLRef const url = CFURLCreateWithBytes(
            NULL, (const UInt8 *)urls[i], (CFIndex)strlen(urls[i]), kCFStringEncodingUTF8, NULL);
        char text[TEXT_SIZE];
        CFStringRef name = NULL;
        must(url != NULL, "url");
        const OSStatus status = LSCopyDisplayNameForURL(url, &name);
        probe_note("display-name", "url=%s status=%d name=%s", urls[i], (int)status,
                   text_of(name, text));
        if (name != NULL)
            CFRelease(name);
        CFRelease(url);
    }
}

// The text of each key: programs store these in files.
static void constants(void)
{
    static const char *const names[] = {
        "kLSQuarantineAgentNameKey",
        "kLSQuarantineAgentBundleIdentifierKey",
        "kLSQuarantineTimeStampKey",
        "kLSQuarantineTypeKey",
        "kLSQuarantineTypeWebDownload",
        "kLSQuarantineTypeOtherDownload",
        "kLSQuarantineTypeEmailAttachment",
        "kLSQuarantineTypeInstantMessageAttachment",
        "kLSQuarantineTypeCalendarEventAttachment",
        "kLSQuarantineTypeOtherAttachment",
        "kLSQuarantineOriginURLKey",
        "kLSQuarantineDataURLKey",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char text[TEXT_SIZE];
        const CFStringRef *const value = dlsym(RTLD_DEFAULT, names[i]);
        probe_note("constant", "name=%s value=%s", names[i],
                   value != NULL ? text_of(*value, text) : "missing");
    }
}

static void flat(const char *check, const AEDesc *desc)
{
    unsigned char bytes[1024];
    char hex[TEXT_SIZE];
    Size size = 0;
    const Size wanted = AESizeOfFlattenedDesc(desc);
    AEDesc back = {typeNull, NULL};

    if (wanted < 0 || wanted > (Size)sizeof(bytes)) {
        probe_note("flatten", "case=%s size=%ld", check, (long)wanted);
        return;
    }
    const OSStatus status = AEFlattenDesc(desc, (Ptr)bytes, sizeof(bytes), &size);
    probe_note("flatten", "case=%s status=%d size=%ld bytes=%s", check, (int)status, (long)size,
               hex_of(bytes, status == noErr ? (size_t)size : 0, hex));
    if (status != noErr)
        return;
    const OSStatus again = AEUnflattenDesc((Ptr)bytes, &back);
    probe_note("unflatten", "case=%s status=%d same-type=%d", check, (int)again,
               back.descriptorType == desc->descriptorType);
    AEDisposeDesc(&back);
}

static void event_data(void)
{
    const SInt32 number = 258;
    const char letters[] = "abc";
    static const char target[] = "org.graphyx.not-there";
    AEDesc integer = {typeNull, NULL};
    AEDesc other = {typeNull, NULL};
    AEDesc address = {typeNull, NULL};
    AEDescList list = {typeNull, NULL};
    AERecord record = {typeNull, NULL};
    AppleEvent event = {typeNull, NULL};

    must(AECreateDesc(typeSInt32, &number, sizeof(number), &integer) == noErr, "AECreateDesc");
    flat("integer", &integer);
    static const DescType wanted[] = {typeUTF8Text, typeIEEE64BitFloatingPoint, typeSInt16,
                                      typeBoolean, typeAEList};
    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        const OSErr status = AECoerceDesc(&integer, wanted[i], &other);
        probe_note("coerce", "from=integer to=%#x status=%d size=%ld", (unsigned)wanted[i], status,
                   status == noErr ? (long)AEGetDescDataSize(&other) : -1L);
        AEDisposeDesc(&other);
    }
    must(AECreateList(NULL, 0, false, &list) == noErr, "AECreateList");
    flat("empty-list", &list);
    must(AEPutPtr(&list, 0, typeUTF8Text, letters, 3) == noErr, "AEPutPtr");
    must(AEPutDesc(&list, 0, &integer) == noErr, "AEPutDesc");
    flat("list", &list);
    must(AECreateList(NULL, 0, true, &record) == noErr, "AECreateList");
    must(AEPutParamPtr(&record, 'keyA', typeUTF8Text, letters, 3) == noErr, "AEPutParamPtr");
    flat("record", &record);

    must(AECreateDesc(typeApplicationBundleID, target, sizeof(target) - 1, &address) == noErr,
         "AECreateDesc");
    OSStatus status = AECreateAppleEvent(kCoreEventClass, kAEOpenApplication, &address,
                                         kAutoGenerateReturnID, kAnyTransactionID, &event);
    probe_note("event-create", "status=%d", (int)status);
    if (status == noErr) {
        static const AEKeyword keys[] = {keyEventClassAttr, keyEventIDAttr, keyAddressAttr,
                                         keyTransactionIDAttr, 'zzzz'};
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
            unsigned char data[64] = {0};
            char hex[TEXT_SIZE];
            DescType type = typeNull;
            Size size = -1;
            const OSErr got =
                AEGetAttributePtr(&event, keys[i], typeWildCard, &type, data, sizeof(data), &size);
            probe_note(
                "attribute", "key=%#x status=%d type=%#x size=%ld data=%s", (unsigned)keys[i], got,
                (unsigned)type, (long)size,
                hex_of(data, got == noErr && size <= (Size)sizeof(data) ? (size_t)size : 0, hex));
        }
        unsigned char two[2] = {0};
        DescType type = typeNull;
        Size size = -1;
        const OSErr got =
            AEGetAttributePtr(&event, keyEventClassAttr, typeType, &type, two, sizeof(two), &size);
        probe_note("attribute", "case=room-2 status=%d size=%ld", got, (long)size);
    }
    // The target does not run, and asking the person is switched off.
    status = AEDeterminePermissionToAutomateTarget(&address, typeWildCard, typeWildCard, false);
    probe_note("permission", "case=target-not-running status=%d", (int)status);

    AEDisposeDesc(&event);
    AEDisposeDesc(&address);
    AEDisposeDesc(&record);
    AEDisposeDesc(&list);
    AEDisposeDesc(&integer);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(60);
    by_identifier();
    by_url();
    by_type();
    handlers();
    role_handlers();
    display_names();
    constants();
    event_data();
    return 0;
}
