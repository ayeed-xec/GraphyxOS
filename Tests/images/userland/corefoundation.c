/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation as a program uses it: values and collections, text in several languages with
 * ICU's rules and data, property lists, files and their properties, and the run loop with timers,
 * blocks, sockets and Mach ports, and streams without CFNetwork. The answers are those of
 * macOS 26.5.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "check.h"
#include "crash.h"

/* Compares and releases what was created; a null value is a failure. */
static int is(CFTypeRef value, CFTypeRef expected)
{
    int same = value != NULL && CFEqual(value, expected);

    if (!same) {
        CFStringRef text = value != NULL ? CFCopyDescription(value) : NULL;
        char bytes[256] = "(null)";

        if (text != NULL) {
            CFStringGetCString(text, bytes, sizeof(bytes), kCFStringEncodingUTF8);
            CFRelease(text);
        }
        printf("corefoundation: got %s\n", bytes);
    }
    if (value != NULL)
        CFRelease(value);
    return same;
}

static CFStringRef utf8(const char *bytes)
{
    return CFStringCreateWithCString(NULL, bytes, kCFStringEncodingUTF8);
}

static void values(void)
{
    CFStringRef text = utf8("Grüße, नमस्ते, 你好 🎉");
    CFMutableStringRef copy = CFStringCreateMutableCopy(NULL, 0, text);
    int64_t large = INT64_C(-9007199254740993);
    double half = 0.5;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt64Type, &large);
    CFNumberRef fraction = CFNumberCreate(NULL, kCFNumberDoubleType, &half);
    int64_t back = 0;
    char bytes[64];

    CHECK(CFStringGetLength(text) == 20);
    CHECK(CFStringGetCString(text, bytes, sizeof(bytes), kCFStringEncodingUTF8));
    CHECK(strcmp(bytes, "Grüße, नमस्ते, 你好 🎉") == 0);
    CHECK(CFGetTypeID(text) == CFStringGetTypeID());
    CHECK(CFGetRetainCount(copy) == 1);
    CFRetain(copy);
    CHECK(CFGetRetainCount(copy) == 2);
    CFRelease(copy);
    CFStringAppendFormat(copy, NULL, CFSTR("|%d|%@|%.2f|%s"), 42, CFSTR("value"), 2.5, "c");
    CHECK(CFStringHasSuffix(copy, CFSTR("|42|value|2.50|c")));
    CHECK(CFNumberGetValue(number, kCFNumberSInt64Type, &back) && back == large);
    CHECK(CFNumberCompare(number, fraction, NULL) == kCFCompareLessThan);
    CHECK(CFBooleanGetValue(kCFBooleanTrue) && !CFBooleanGetValue(kCFBooleanFalse));
    CFRelease(fraction);
    CFRelease(number);
    CFRelease(copy);
    CFRelease(text);
}

static CFComparisonResult ascending(const void *left, const void *right, void *context)
{
    (void)context;
    return CFStringCompare(left, right, 0);
}

static void collections(void)
{
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFMutableDictionaryRef table = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableSetRef set = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    int found = 1;

    for (int i = 0; i < 1000; i++) {
        CFStringRef key = CFStringCreateWithFormat(NULL, NULL, CFSTR("%03d"), (i * 7) % 1000);
        CFNumberRef value = CFNumberCreate(NULL, kCFNumberIntType, &i);

        CFArrayAppendValue(array, key);
        CFDictionarySetValue(table, key, value);
        CFSetAddValue(set, key);
        CFSetAddValue(set, key);
        CFRelease(value);
        CFRelease(key);
    }
    CHECK(CFArrayGetCount(array) == 1000);
    CHECK(CFDictionaryGetCount(table) == 1000);
    CHECK(CFSetGetCount(set) == 1000);
    CFArraySortValues(array, CFRangeMake(0, 1000), ascending, NULL);
    CHECK(CFEqual(CFArrayGetValueAtIndex(array, 0), CFSTR("000")));
    CHECK(CFEqual(CFArrayGetValueAtIndex(array, 999), CFSTR("999")));
    for (int i = 0; i < 1000; i++) {
        int value = -1;
        CFNumberRef number = CFDictionaryGetValue(table, CFArrayGetValueAtIndex(array, i));

        if (number == NULL || !CFNumberGetValue(number, kCFNumberIntType, &value) ||
            (value * 7) % 1000 != i)
            found = 0;
    }
    CHECK(found);
    CFRelease(set);
    CFRelease(table);
    CFRelease(array);
}

static CFStringRef upper(CFStringRef text, CFStringRef language)
{
    CFLocaleRef locale = CFLocaleCreate(NULL, language);
    CFMutableStringRef result = CFStringCreateMutableCopy(NULL, 0, text);

    CFStringUppercase(result, locale);
    CFRelease(locale);
    return result;
}

static CFComparisonResult ordered(CFStringRef left, CFStringRef right, CFStringRef language)
{
    CFLocaleRef locale = CFLocaleCreate(NULL, language);
    CFComparisonResult result = CFStringCompareWithOptionsAndLocale(
        left, right, CFRangeMake(0, CFStringGetLength(left)), kCFCompareLocalized, locale);

    CFRelease(locale);
    return result;
}

static void text(void)
{
    CFMutableStringRef accent = CFStringCreateMutableCopy(NULL, 0, CFSTR("\u00e9"));
    CFMutableStringRef greek =
        CFStringCreateMutableCopy(NULL, 0, CFSTR("\u0395\u03bb\u03bb\u03ac\u03b4\u03b1"));

    CHECK(is(upper(CFSTR("stra\u00dfe"), CFSTR("de")), CFSTR("STRASSE")));
    CHECK(is(upper(CFSTR("istanbul"), CFSTR("tr")), CFSTR("\u0130STANBUL")));
    CHECK(is(upper(CFSTR("istanbul"), CFSTR("en")), CFSTR("ISTANBUL")));
    CFStringNormalize(accent, kCFStringNormalizationFormD);
    CHECK(CFStringGetLength(accent) == 2);
    CFStringNormalize(accent, kCFStringNormalizationFormC);
    CHECK(CFStringGetLength(accent) == 1);
    /* Swedish puts the letter after z, German beside a. */
    CHECK(ordered(CFSTR("\u00e4"), CFSTR("z"), CFSTR("de")) == kCFCompareLessThan);
    CHECK(ordered(CFSTR("\u00e4"), CFSTR("z"), CFSTR("sv")) == kCFCompareGreaterThan);
    CHECK(CFStringTransform(greek, NULL, kCFStringTransformToLatin, false));
    CHECK(CFEqual(greek, CFSTR("Ell\u00e1da")));
    CFRelease(greek);
    CFRelease(accent);
}

static CFStringRef decimal(double value, CFStringRef language)
{
    CFLocaleRef locale = CFLocaleCreate(NULL, language);
    CFNumberFormatterRef formatter =
        CFNumberFormatterCreate(NULL, locale, kCFNumberFormatterDecimalStyle);
    CFStringRef result = NULL;

    if (formatter != NULL) {
        result =
            CFNumberFormatterCreateStringWithValue(NULL, formatter, kCFNumberDoubleType, &value);
        CFRelease(formatter);
    }
    CFRelease(locale);
    return result;
}

static CFStringRef day(CFAbsoluteTime time, CFStringRef language)
{
    CFLocaleRef locale = CFLocaleCreate(NULL, language);
    CFTimeZoneRef zone = CFTimeZoneCreateWithTimeIntervalFromGMT(NULL, 0);
    CFDateFormatterRef formatter =
        CFDateFormatterCreate(NULL, locale, kCFDateFormatterFullStyle, kCFDateFormatterNoStyle);
    CFStringRef result = NULL;

    if (formatter != NULL) {
        CFDateFormatterSetProperty(formatter, kCFDateFormatterTimeZone, zone);
        CFDateFormatterSetFormat(formatter, CFSTR("EEEE d MMMM yyyy HH:mm"));
        result = CFDateFormatterCreateStringWithAbsoluteTime(NULL, formatter, time);
        CFRelease(formatter);
    }
    CFRelease(zone);
    CFRelease(locale);
    return result;
}

static void locales(void)
{
    CFCalendarRef calendar = CFCalendarCreateWithIdentifier(NULL, kCFGregorianCalendar);
    CFTimeZoneRef zone = CFTimeZoneCreateWithTimeIntervalFromGMT(NULL, 0);
    CFLocaleRef english = CFLocaleCreate(NULL, CFSTR("en_US"));
    /* 31 January 2024: a month later is the last day of a leap year's February. */
    CFAbsoluteTime time = 728352000;
    int year = 0;
    int month = 0;
    int date = 0;

    CHECK(is(decimal(1234567.891, CFSTR("en_US")), CFSTR("1,234,567.891")));
    CHECK(is(decimal(1234567.891, CFSTR("de_DE")), CFSTR("1.234.567,891")));
    CHECK(is(decimal(1234567.891, CFSTR("hi_IN")), CFSTR("12,34,567.891")));
    CHECK(is(day(0, CFSTR("en_US")), CFSTR("Monday 1 January 2001 00:00")));
    CHECK(is(day(0, CFSTR("fr_FR")), CFSTR("lundi 1 janvier 2001 00:00")));
    CHECK(is(day(0, CFSTR("ja_JP")), CFSTR("\u6708\u66dc\u65e5 1 1\u6708 2001 00:00")));
    CHECK(calendar != NULL);
    if (calendar != NULL) {
        CFCalendarSetTimeZone(calendar, zone);
        CHECK(CFCalendarAddComponents(calendar, &time, 0, "M", 1));
        CHECK(CFCalendarDecomposeAbsoluteTime(calendar, time, "yMd", &year, &month, &date));
        CHECK(year == 2024 && month == 2 && date == 29);
        CFRelease(calendar);
    }
    CHECK(is(CFLocaleCopyDisplayNameForPropertyValue(english, kCFLocaleLanguageCode, CFSTR("fr")),
             CFSTR("French")));
    CFRelease(english);
    CFRelease(zone);
}

static void lists(CFPropertyListFormat format)
{
    const UInt8 raw[] = {0, 1, 2, 254, 255};
    CFMutableDictionaryRef table = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDataRef data = CFDataCreate(NULL, raw, sizeof(raw));
    CFDateRef date = CFDateCreate(NULL, 86400);
    CFTypeRef items[] = {CFSTR("\u00e9 & <x>"), kCFBooleanTrue, data, date};
    CFArrayRef array = CFArrayCreate(NULL, items, 4, &kCFTypeArrayCallBacks);
    CFPropertyListFormat seen = 0;
    CFErrorRef error = NULL;
    CFDataRef bytes;
    CFPropertyListRef back = NULL;

    CFDictionarySetValue(table, CFSTR("items"), array);
    CFDictionarySetValue(table, CFSTR("name"), CFSTR("GRAPHYX"));
    bytes = CFPropertyListCreateData(NULL, table, format, 0, &error);
    CHECK(bytes != NULL && error == NULL);
    if (bytes != NULL) {
        back = CFPropertyListCreateWithData(NULL, bytes, kCFPropertyListImmutable, &seen, &error);
        CFRelease(bytes);
    }
    CHECK(is(back, table));
    CHECK(seen == format);
    CFRelease(array);
    CFRelease(date);
    CFRelease(data);
    CFRelease(table);
}

static void files(void)
{
    CFURLRef folder =
        CFURLCreateWithFileSystemPath(NULL, CFSTR("/tmp"), kCFURLPOSIXPathStyle, true);
    CFURLRef file = CFURLCreateWithString(NULL, CFSTR("a%20file.txt"), folder);
    CFWriteStreamRef out = CFWriteStreamCreateWithFile(NULL, file);
    CFReadStreamRef in = CFReadStreamCreateWithFile(NULL, file);
    UInt8 bytes[16] = {0};
    CFURLRef absolute = CFURLCopyAbsoluteURL(file);

    CHECK(is(CFURLCopyFileSystemPath(absolute, kCFURLPOSIXPathStyle), CFSTR("/tmp/a file.txt")));
    CHECK(is(CFURLCopyPathExtension(file), CFSTR("txt")));
    CHECK(CFWriteStreamOpen(out) && CFWriteStreamWrite(out, (const UInt8 *)"contents", 8) == 8);
    CFWriteStreamClose(out);
    CHECK(CFReadStreamOpen(in) && CFReadStreamRead(in, bytes, sizeof(bytes)) == 8);
    CHECK(memcmp(bytes, "contents", 8) == 0);
    CHECK(CFReadStreamRead(in, bytes, sizeof(bytes)) == 0);
    CFReadStreamClose(in);
    CHECK(unlink("/tmp/a file.txt") == 0);
    CFRelease(absolute);
    CFRelease(in);
    CFRelease(out);
    CFRelease(file);
    CFRelease(folder);
}

/* A property of `url`; NULL when it is not available, which is not an error. */
static CFTypeRef property(CFURLRef url, CFStringRef key)
{
    CFTypeRef value = NULL;

    CHECK(CFURLCopyResourcePropertyForKey(url, key, &value, NULL));
    return value;
}

static int set(CFURLRef url, CFStringRef key, CFTypeRef value)
{
    CFErrorRef error = NULL;

    if (CFURLSetResourcePropertyForKey(url, key, value, &error))
        return 1;
    (void)is(error, CFSTR("no error"));
    return 0;
}

static void properties(void)
{
    static const UInt8 path[] = "/tmp/Report.TXT";
    CFURLRef file = CFURLCreateFromFileSystemRepresentation(NULL, path, sizeof(path) - 1, false);
    CFURLRef folder =
        CFURLCreateWithFileSystemPath(NULL, CFSTR("/tmp"), kCFURLPOSIXPathStyle, true);
    /* /tmp is a link to it. */
    CFURLRef mount =
        CFURLCreateWithFileSystemPath(NULL, CFSTR("/private/tmp"), kCFURLPOSIXPathStyle, true);
    CFURLRef missing =
        CFURLCreateWithFileSystemPath(NULL, CFSTR("/tmp/none"), kCFURLPOSIXPathStyle, false);
    CFURLRef web = CFURLCreateWithString(NULL, CFSTR("https://example.org/a"), NULL);
    CFDateRef date = CFDateCreate(NULL, 86400.5);
    int32_t five = 5;
    int32_t blue = 4;
    CFNumberRef size = CFNumberCreate(NULL, kCFNumberSInt32Type, &five);
    CFNumberRef label = CFNumberCreate(NULL, kCFNumberSInt32Type, &blue);
    CFStringRef names[] = {CFSTR("Work"), CFSTR("Später")};
    CFArrayRef tags = CFArrayCreate(NULL, (const void **)names, 2, &kCFTypeArrayCallBacks);
    const void *keys[] = {kCFURLNameKey, kCFURLIsUserImmutableKey};
    const void *values[] = {CFSTR("New.txt"), kCFBooleanFalse};
    CFDictionaryRef both = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    CFErrorRef error = NULL;
    CFTypeRef value = NULL;
    int descriptor = open((const char *)path, O_CREAT | O_TRUNC | O_WRONLY, 0600);

    CHECK(descriptor >= 0 && write(descriptor, "12345", 5) == 5 && close(descriptor) == 0);
    CHECK(is(property(file, kCFURLNameKey), CFSTR("Report.TXT")));
    CHECK(is(property(file, kCFURLFileSizeKey), size));
    CHECK(is(property(file, kCFURLIsRegularFileKey), kCFBooleanTrue));
    CHECK(is(property(file, kCFURLIsDirectoryKey), kCFBooleanFalse));
    CHECK(is(property(file, kCFURLFileResourceTypeKey), kCFURLFileResourceTypeRegular));
    CHECK(is(property(file, kCFURLIsExecutableKey), kCFBooleanFalse));
    CHECK(is(property(file, kCFURLIsReadableKey), kCFBooleanTrue));
    CHECK(is(property(file, kCFURLParentDirectoryURLKey), folder));
    CHECK(property(file, kCFURLTypeIdentifierKey) == NULL);
    /* The size is kept until the cache is cleared. */
    CHECK(truncate((const char *)path, 0) == 0);
    CHECK(is(property(file, kCFURLFileSizeKey), size));
    CFURLClearResourcePropertyCacheForKey(file, kCFURLFileSizeKey);
    CHECK(!is(property(file, kCFURLFileSizeKey), size));

    CHECK(set(file, kCFURLContentModificationDateKey, date));
    CHECK(is(property(file, kCFURLContentModificationDateKey), date));
    CHECK(set(file, kCFURLIsHiddenKey, kCFBooleanTrue));
    CHECK(is(property(file, kCFURLIsHiddenKey), kCFBooleanTrue));
    CHECK(set(file, kCFURLHasHiddenExtensionKey, kCFBooleanTrue));
    CHECK(is(property(file, kCFURLLocalizedNameKey), CFSTR("Report")));
    CHECK(set(file, kCFURLLabelNumberKey, label));
    CHECK(is(property(file, kCFURLLocalizedLabelKey), CFSTR("Blue")));
    CHECK(set(file, kCFURLTagNamesKey, tags));
    CHECK(is(property(file, kCFURLTagNamesKey), tags));
    CHECK(set(file, kCFURLIsExcludedFromBackupKey, kCFBooleanTrue));
    CHECK(is(property(file, kCFURLIsExcludedFromBackupKey), kCFBooleanTrue));
    CFURLSetTemporaryResourcePropertyForKey(file, CFSTR("org.example.note"), CFSTR("mine"));
    CHECK(is(property(file, CFSTR("org.example.note")), CFSTR("mine")));
    CFURLClearResourcePropertyCache(file);
    CHECK(property(file, CFSTR("org.example.note")) == NULL);

    CHECK(is(property(mount, kCFURLIsVolumeKey), kCFBooleanTrue));
    CHECK(is(property(folder, kCFURLIsVolumeKey), kCFBooleanFalse));
    CHECK(is(property(folder, kCFURLIsSymbolicLinkKey), kCFBooleanTrue));
    CHECK(is(property(file, kCFURLIsVolumeKey), kCFBooleanFalse));
    CHECK(is(property(file, kCFURLVolumeURLKey), mount));
    CHECK(is(property(file, kCFURLVolumeIsReadOnlyKey), kCFBooleanFalse));
    CHECK(is(property(file, kCFURLVolumeSupportsSymbolicLinksKey), kCFBooleanTrue));
    CHECK(is(property(file, kCFURLVolumeLocalizedFormatDescriptionKey), CFSTR("tmpfs")));

    CHECK(CFURLResourceIsReachable(file, NULL));
    CHECK(!CFURLResourceIsReachable(missing, NULL));
    CHECK(!CFURLCopyResourcePropertyForKey(missing, kCFURLNameKey, &value, &error));
    CHECK(CFErrorGetCode(error) == 260 && CFEqual(CFErrorGetDomain(error), kCFErrorDomainCocoa));
    CFRelease(error);
    CHECK(!CFURLCopyResourcePropertyForKey(web, kCFURLNameKey, &value, &error));
    CHECK(CFErrorGetCode(error) == 262);
    CFRelease(error);

    /* The name changes last, so the other property still finds the file. */
    CHECK(CFURLSetResourcePropertiesForKeys(file, both, NULL));
    CHECK(access("/tmp/New.txt", F_OK) == 0 && access((const char *)path, F_OK) != 0);
    CHECK(unlink("/tmp/New.txt") == 0);
    CFRelease(both);
    CFRelease(tags);
    CFRelease(label);
    CFRelease(size);
    CFRelease(date);
    CFRelease(web);
    CFRelease(missing);
    CFRelease(mount);
    CFRelease(folder);
    CFRelease(file);
}

static int fired;
static int messages;
static int received;

static void tick(CFRunLoopTimerRef timer, void *info)
{
    (void)info;
    if (++fired == 3)
        CFRunLoopTimerInvalidate(timer);
}

static void message(CFMachPortRef port, void *bytes, CFIndex size, void *info)
{
    const mach_msg_header_t *header = bytes;

    (void)port;
    (void)size;
    (void)info;
    messages += header->msgh_id == 26;
}

static void readable(CFSocketRef socket, CFSocketCallBackType type, CFDataRef address,
                     const void *data, void *info)
{
    (void)socket;
    (void)address;
    (void)info;
    if (type == kCFSocketDataCallBack)
        received += (int)CFDataGetLength(data);
}

static void *wake(void *loop)
{
    usleep(20000);
    CFRunLoopPerformBlock(loop, kCFRunLoopDefaultMode, ^{
      CFRunLoopStop(loop);
    });
    CFRunLoopWakeUp(loop);
    return NULL;
}

/* Another thread's loop ends with its last timer. */
static void *lastTimer(void *argument)
{
    CFRunLoopTimerRef timer =
        CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(), 0.01, 0, 0, tick, NULL);

    (void)argument;
    fired = 0;
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), timer, kCFRunLoopDefaultMode);
    CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 30, false) == kCFRunLoopRunFinished);
    CHECK(fired == 3);
    CFRelease(timer);
    return NULL;
}

static void loops(void)
{
    CFRunLoopRef loop = CFRunLoopGetCurrent();
    CFRunLoopTimerRef timer =
        CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(), 0.01, 0, 0, tick, NULL);
    CFMachPortRef port = CFMachPortCreate(NULL, message, NULL, NULL);
    CFRunLoopSourceRef source = port != NULL ? CFMachPortCreateRunLoopSource(NULL, port, 0) : NULL;
    mach_msg_header_t header = {
        .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND_ONCE, 0),
        .msgh_size = sizeof(header),
        .msgh_id = 26,
    };
    int pair[2] = {-1, -1};
    CFSocketRef socket;
    CFRunLoopSourceRef incoming;
    CFAbsoluteTime before;
    pthread_t thread;

    CHECK(loop == CFRunLoopGetMain());
    CFRunLoopAddTimer(loop, timer, kCFRunLoopDefaultMode);
    /* The main thread's loop also serves the main queue, so it is never empty. */
    CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1, false) == kCFRunLoopRunTimedOut);
    CHECK(fired == 3);
    CHECK(!CFRunLoopTimerIsValid(timer));
    CHECK(pthread_create(&thread, NULL, lastTimer, NULL) == 0 && pthread_join(thread, NULL) == 0);

    CHECK(source != NULL);
    if (source != NULL) {
        header.msgh_remote_port = CFMachPortGetPort(port);
        CFRunLoopAddSource(loop, source, kCFRunLoopDefaultMode);
        CHECK(mach_msg_send(&header) == MACH_MSG_SUCCESS);
        CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 5, true) == kCFRunLoopRunHandledSource);
        CHECK(messages == 1);
    }

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    socket = CFSocketCreateWithNative(NULL, pair[0], kCFSocketDataCallBack, readable, NULL);
    CHECK(socket != NULL);
    if (socket != NULL) {
        incoming = CFSocketCreateRunLoopSource(NULL, socket, 0);
        CFRunLoopAddSource(loop, incoming, kCFRunLoopDefaultMode);
        CHECK(write(pair[1], "socket", 6) == 6);
        CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 5, true) == kCFRunLoopRunHandledSource);
        CHECK(received == 6);
        CFSocketInvalidate(socket);
        CFRelease(incoming);
        CFRelease(socket);
    }
    close(pair[1]);

    /* The source of the port keeps the loop alive until the other thread stops it. */
    before = CFAbsoluteTimeGetCurrent();
    CHECK(pthread_create(&thread, NULL, wake, loop) == 0);
    CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 30, false) == kCFRunLoopRunStopped);
    CHECK(CFAbsoluteTimeGetCurrent() - before < 25);
    pthread_join(thread, NULL);

    if (source != NULL) {
        CFMachPortInvalidate(port);
        CFRelease(source);
        CFRelease(port);
    }
    CFRelease(timer);
}

/* The streams of a socket come from CFNetwork. Without that library there are none. */
static void streams(void)
{
    struct sockaddr_un const path = {
        .sun_len = sizeof(path), .sun_family = AF_UNIX, .sun_path = "/"};
    CFDataRef const address = CFDataCreate(NULL, (const UInt8 *)&path, sizeof(path));
    CFSocketSignature const peer = {PF_UNIX, SOCK_STREAM, 0, address};
    int pair[2] = {-1, -1};

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    for (int way = 0; way < 3; way++) {
        for (int wanted = 0; wanted < 4; wanted++) {
            /* What the caller's variables held before has to go. */
            CFReadStreamRef input = (CFReadStreamRef)address;
            CFWriteStreamRef output = (CFWriteStreamRef)address;
            CFReadStreamRef *const in = wanted & 1 ? &input : NULL;
            CFWriteStreamRef *const out = wanted & 2 ? &output : NULL;

            if (way == 0)
                CFStreamCreatePairWithSocket(NULL, pair[0], in, out);
            else if (way == 1)
                CFStreamCreatePairWithSocketToHost(NULL, CFSTR("localhost"), 9, in, out);
            else
                CFStreamCreatePairWithPeerSocketSignature(NULL, &peer, in, out);
            CHECK(in == NULL || input == NULL);
            CHECK(out == NULL || output == NULL);
        }
    }
    /* The socket is still the caller's. */
    CHECK(write(pair[0], "x", 1) == 1);
    close(pair[0]);
    close(pair[1]);
    CFRelease(address);
}

int main(void)
{
    CFUUIDRef uuid = CFUUIDCreateFromString(NULL, CFSTR("68753A44-4D6F-1226-9C60-0050E4C00067"));

    /* Before anything looks for the library: CoreFoundation does that once. */
    CHECK(setenv("CFNETWORK_LIBRARY_PATH", "/no/CFNetwork", 1) == 0);
    values();
    collections();
    CHECK(is(CFUUIDCreateString(NULL, uuid), CFSTR("68753A44-4D6F-1226-9C60-0050E4C00067")));
    CFRelease(uuid);
    CHECK(CFBundleGetMainBundle() != NULL);
    text();
    locales();
    lists(kCFPropertyListXMLFormat_v1_0);
    lists(kCFPropertyListBinaryFormat_v1_0);
    files();
    properties();
    loops();
    streams();
    return finish("corefoundation");
}
