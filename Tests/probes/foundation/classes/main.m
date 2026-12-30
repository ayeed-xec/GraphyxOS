// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#import <objc/runtime.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../probe.h"

// Every Objective-C class name in the Foundation 27.x index: 274 names,
// including NSObject and the classes whose macOS availability is unknown.
static const char *const expected_classes[] = {
    "NSAffineTransform",
    "NSAppleEventDescriptor",
    "NSAppleEventManager",
    "NSAppleScript",
    "NSArchiver",
    "NSArray",
    "NSAssertionHandler",
    "NSAttributedString",
    "NSAttributedStringMarkdownParsingOptions",
    "NSAttributedStringMarkdownSourcePosition",
    "NSAutoreleasePool",
    "NSBackgroundActivityScheduler",
    "NSBlockOperation",
    "NSBundle",
    "NSBundleResourceRequest",
    "NSByteCountFormatter",
    "NSCache",
    "NSCachedURLResponse",
    "NSCalendar",
    "NSCalendarDate",
    "NSCharacterSet",
    "NSClassDescription",
    "NSCloneCommand",
    "NSCloseCommand",
    "NSCoder",
    "NSComparisonPredicate",
    "NSCompoundPredicate",
    "NSCondition",
    "NSConditionLock",
    "NSConnection",
    "NSConstantString",
    "NSCountCommand",
    "NSCountedSet",
    "NSCreateCommand",
    "NSData",
    "NSDataDetector",
    "NSDate",
    "NSDateComponents",
    "NSDateComponentsFormatter",
    "NSDateFormatter",
    "NSDateInterval",
    "NSDateIntervalFormatter",
    "NSDecimalNumber",
    "NSDecimalNumberHandler",
    "NSDeleteCommand",
    "NSDictionary",
    "NSDimension",
    "NSDirectoryEnumerator",
    "NSDistantObject",
    "NSDistantObjectRequest",
    "NSDistributedLock",
    "NSDistributedNotificationCenter",
    "NSEnergyFormatter",
    "NSEnumerator",
    "NSError",
    "NSException",
    "NSExistsCommand",
    "NSExpression",
    "NSExtensionContext",
    "NSExtensionItem",
    "NSFileAccessIntent",
    "NSFileCoordinator",
    "NSFileHandle",
    "NSFileManager",
    "NSFileProviderService",
    "NSFileSecurity",
    "NSFileVersion",
    "NSFileWrapper",
    "NSFormatter",
    "NSGarbageCollector",
    "NSGetCommand",
    "NSHTTPCookie",
    "NSHTTPCookieStorage",
    "NSHTTPURLResponse",
    "NSHashTable",
    "NSHost",
    "NSISO8601DateFormatter",
    "NSIndexPath",
    "NSIndexSet",
    "NSIndexSpecifier",
    "NSInflectionRule",
    "NSInflectionRuleExplicit",
    "NSInputStream",
    "NSInvocation",
    "NSInvocationOperation",
    "NSItemProvider",
    "NSJSONSerialization",
    "NSKeyValueSharedObservers",
    "NSKeyValueSharedObserversSnapshot",
    "NSKeyedArchiver",
    "NSKeyedUnarchiver",
    "NSLengthFormatter",
    "NSLinguisticTagger",
    "NSListFormatter",
    "NSLocale",
    "NSLocalizedNumberFormatRule",
    "NSLock",
    "NSLogicalTest",
    "NSMachBootstrapServer",
    "NSMachPort",
    "NSMapTable",
    "NSMassFormatter",
    "NSMeasurement",
    "NSMeasurementFormatter",
    "NSMessagePort",
    "NSMessagePortNameServer",
    "NSMetadataItem",
    "NSMetadataQuery",
    "NSMetadataQueryAttributeValueTuple",
    "NSMetadataQueryResultGroup",
    "NSMethodSignature",
    "NSMiddleSpecifier",
    "NSMorphology",
    "NSMorphologyCustomPronoun",
    "NSMorphologyPronoun",
    "NSMoveCommand",
    "NSMutableArray",
    "NSMutableAttributedString",
    "NSMutableCharacterSet",
    "NSMutableData",
    "NSMutableDictionary",
    "NSMutableIndexSet",
    "NSMutableOrderedSet",
    "NSMutableSet",
    "NSMutableString",
    "NSMutableURLRequest",
    "NSNameSpecifier",
    "NSNetService",
    "NSNetServiceBrowser",
    "NSNotification",
    "NSNotificationCenter",
    "NSNotificationQueue",
    "NSNull",
    "NSNumber",
    "NSNumberFormatter",
    "NSObject",
    "NSOperation",
    "NSOperationQueue",
    "NSOrderedCollectionChange",
    "NSOrderedCollectionDifference",
    "NSOrderedSet",
    "NSOrthography",
    "NSOutputStream",
    "NSPersonNameComponents",
    "NSPersonNameComponentsFormatter",
    "NSPipe",
    "NSPointerArray",
    "NSPointerFunctions",
    "NSPort",
    "NSPortCoder",
    "NSPortMessage",
    "NSPortNameServer",
    "NSPositionalSpecifier",
    "NSPredicate",
    "NSPresentationIntent",
    "NSProcessInfo",
    "NSProgress",
    "NSPropertyListSerialization",
    "NSPropertySpecifier",
    "NSProtocolChecker",
    "NSProxy",
    "NSPurgeableData",
    "NSQuitCommand",
    "NSRandomSpecifier",
    "NSRangeSpecifier",
    "NSRecursiveLock",
    "NSRegularExpression",
    "NSRelativeDateTimeFormatter",
    "NSRelativeSpecifier",
    "NSRunLoop",
    "NSScanner",
    "NSScriptClassDescription",
    "NSScriptCoercionHandler",
    "NSScriptCommand",
    "NSScriptCommandDescription",
    "NSScriptExecutionContext",
    "NSScriptObjectSpecifier",
    "NSScriptSuiteRegistry",
    "NSScriptWhoseTest",
    "NSSecureUnarchiveFromDataTransformer",
    "NSSet",
    "NSSetCommand",
    "NSSimpleCString",
    "NSSocketPort",
    "NSSocketPortNameServer",
    "NSSortDescriptor",
    "NSSpecifierTest",
    "NSSpellServer",
    "NSStream",
    "NSString",
    "NSTask",
    "NSTermOfAddress",
    "NSTextCheckingResult",
    "NSThread",
    "NSTimeZone",
    "NSTimer",
    "NSURL",
    "NSURLAuthenticationChallenge",
    "NSURLCache",
    "NSURLComponents",
    "NSURLConnection",
    "NSURLCredential",
    "NSURLCredentialStorage",
    "NSURLDownload",
    "NSURLHandle",
    "NSURLProtectionSpace",
    "NSURLProtocol",
    "NSURLQueryItem",
    "NSURLRequest",
    "NSURLResponse",
    "NSURLSession",
    "NSURLSessionConfiguration",
    "NSURLSessionDataTask",
    "NSURLSessionDownloadTask",
    "NSURLSessionStreamTask",
    "NSURLSessionTask",
    "NSURLSessionTaskMetrics",
    "NSURLSessionTaskTransactionMetrics",
    "NSURLSessionUploadTask",
    "NSURLSessionWebSocketMessage",
    "NSURLSessionWebSocketTask",
    "NSUUID",
    "NSUbiquitousKeyValueStore",
    "NSUnarchiver",
    "NSUndoManager",
    "NSUniqueIDSpecifier",
    "NSUnit",
    "NSUnitAcceleration",
    "NSUnitAngle",
    "NSUnitArea",
    "NSUnitConcentrationMass",
    "NSUnitConverter",
    "NSUnitConverterLinear",
    "NSUnitDispersion",
    "NSUnitDuration",
    "NSUnitElectricCharge",
    "NSUnitElectricCurrent",
    "NSUnitElectricPotentialDifference",
    "NSUnitElectricResistance",
    "NSUnitEnergy",
    "NSUnitFrequency",
    "NSUnitFuelEfficiency",
    "NSUnitIlluminance",
    "NSUnitInformationStorage",
    "NSUnitLength",
    "NSUnitMass",
    "NSUnitPower",
    "NSUnitPressure",
    "NSUnitSpeed",
    "NSUnitTemperature",
    "NSUnitVolume",
    "NSUserActivity",
    "NSUserAppleScriptTask",
    "NSUserAutomatorTask",
    "NSUserDefaults",
    "NSUserNotification",
    "NSUserNotificationAction",
    "NSUserNotificationCenter",
    "NSUserScriptTask",
    "NSUserUnixTask",
    "NSValue",
    "NSValueTransformer",
    "NSWhoseSpecifier",
    "NSXMLDTD",
    "NSXMLDTDNode",
    "NSXMLDocument",
    "NSXMLElement",
    "NSXMLNode",
    "NSXMLParser",
    "NSXPCCoder",
    "NSXPCConnection",
    "NSXPCInterface",
    "NSXPCListener",
    "NSXPCListenerEndpoint",
};

struct probe_row {
    const char *name;
    const char *image;
};

static int compare_rows(const void *a, const void *b)
{
    const struct probe_row *left = a;
    const struct probe_row *right = b;
    return strcmp(left->name, right->name);
}

static const char *class_image(Class cls)
{
    const char *image = class_getImageName(cls);
    return image ? image : "unknown";
}

static int interesting_image(const char *image)
{
    return strstr(image, "/Foundation.framework/") != NULL ||
           strstr(image, "/CoreFoundation.framework/") != NULL || strstr(image, "/libobjc") != NULL;
}

static void record_image_rows(struct probe_row *rows, size_t count)
{
    qsort(rows, count, sizeof(*rows), compare_rows);
    for (size_t i = 0; i < count; i++)
        probe_note("image-class", "name=%s image=%s", rows[i].name, rows[i].image);
}

static void record_protocol_rows(Protocol *__unsafe_unretained *protocols, size_t count)
{
    struct probe_row *rows = calloc(count, sizeof(*rows));
    if (!rows && count != 0) {
        probe_note("protocol-error", "reason=malloc");
        return;
    }
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        const char *name = protocol_getName(protocols[i]);
        Dl_info info;
        const char *image =
            name && dladdr(name, &info) && info.dli_fname ? info.dli_fname : "unknown";
        if (name && (interesting_image(image) || strncmp(name, "NS", 2) == 0)) {
            rows[kept].name = name;
            rows[kept].image = image;
            kept++;
        }
    }
    probe_note("protocol-count", "total=%u interesting=%zu", (unsigned)count, kept);
    qsort(rows, kept, sizeof(*rows), compare_rows);
    for (size_t i = 0; i < kept; i++)
        probe_note("image-protocol", "name=%s name-image=%s", rows[i].name, rows[i].image);
    free(rows);
}

static void record_cluster(const char *kind, id object)
{
    Class cls = object_getClass(object);
    probe_note("cluster", "kind=%s class=%s image=%s", kind, class_getName(cls), class_image(cls));
}

static void record_tagged(const char *sample, id object)
{
    uintptr_t pointer = (uintptr_t)(__bridge const void *)object;
    int low_bit = (int)(pointer & 1u);
    int high_bit = (int)(pointer >> 63);
    Class cls = object_getClass(object);
    probe_note("tagged", "sample=%s tagged=%d low-bit=%d high-bit=%d class=%s image=%s", sample,
               low_bit || high_bit ? 1 : 0, low_bit, high_bit, class_getName(cls),
               class_image(cls));
}

static void probe_superclasses(void)
{
    static const char *const names[] = {
        "NSString",
        "NSMutableString",
        "__NSCFString",
        "__NSCFConstantString",
        "NSTaggedPointerString",
        "NSNumber",
        "__NSCFNumber",
        "__NSCFBoolean",
        "NSConstantIntegerNumber",
        "NSConstantFloatNumber",
        "NSConstantDoubleNumber",
        "NSConstantArray",
        "NSConstantDictionary",
        "NSValue",
        "NSConcreteValue",
        "NSException",
        "NSNull",
        "NSError",
        "NSAutoreleasePool",
        "NSAssertionHandler",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        Class cls = objc_lookUpClass(names[i]);
        if (!cls) {
            probe_note("superclass-missing", "class=%s found=no", names[i]);
            continue;
        }
        Class super = class_getSuperclass(cls);
        probe_note("superclass", "class=%s superclass=%s image=%s superclass-image=%s", names[i],
                   super ? class_getName(super) : "nil", class_image(cls),
                   super ? class_image(super) : "-");
    }
}

static void probe_constant_objects(void)
{
    record_tagged("constant-integer-42", @42);
    record_tagged("constant-double-2.5", @2.5);
    record_tagged("constant-bool-yes", @YES);
    record_tagged("constant-string", @"constant");
    record_tagged("constant-array-empty", @[]);
    record_tagged("constant-dict-empty", @{});
    record_tagged("constant-array-one", @[ @1 ]);
    record_tagged("constant-dict-one", @{@"k" : @1});
}

static void probe_framework_version(void)
{
    int found = 0;
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!name || !strstr(name, "Foundation.framework/"))
            continue;
        const struct mach_header_64 *header =
            (const struct mach_header_64 *)_dyld_get_image_header(i);
        if (!header)
            continue;
        const struct load_command *command =
            (const struct load_command *)((const char *)header + sizeof(*header));
        for (uint32_t c = 0; c < header->ncmds; c++) {
            if (command->cmd == LC_ID_DYLIB) {
                const struct dylib_command *dylib = (const struct dylib_command *)command;
                const struct dylib *identity = &dylib->dylib;
                uint32_t current = identity->current_version;
                uint32_t compatibility = identity->compatibility_version;
                probe_note("framework-version",
                           "image=%s install-name=%s current=%u.%u.%u compatibility=%u.%u.%u", name,
                           (const char *)command + identity->name.offset, current >> 16,
                           (current >> 8) & 0xff, current & 0xff, compatibility >> 16,
                           (compatibility >> 8) & 0xff, compatibility & 0xff);
                found = 1;
            }
            command = (const struct load_command *)((const char *)command + command->cmdsize);
        }
    }
    if (!found)
        probe_note("framework-version", "image=not-found");

    NSBundle *bundle = [NSBundle bundleWithPath:@"/System/Library/Frameworks/Foundation.framework"];
    NSDictionary *info = [bundle infoDictionary];
    const char *short_version = [[info objectForKey:@"CFBundleShortVersionString"] UTF8String];
    const char *bundle_version = [[info objectForKey:@"CFBundleVersion"] UTF8String];
    probe_note("framework-version", "bundle-short-version=%s bundle-version=%s",
               short_version ? short_version : "-", bundle_version ? bundle_version : "-");
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_framework_version();
        probe_superclasses();
        probe_constant_objects();
        int total = objc_getClassList(NULL, 0);
        Class *classes =
            total > 0 ? (__unsafe_unretained Class *)calloc((size_t)total, sizeof(*classes)) : NULL;
        if (!classes) {
            probe_note("setup-error", "reason=malloc");
            return 1;
        }
        total = objc_getClassList(classes, total);

        struct probe_row *rows = calloc((size_t)total, sizeof(*rows));
        if (!rows) {
            free(classes);
            probe_note("setup-error", "reason=malloc");
            return 1;
        }
        size_t kept = 0;
        for (int i = 0; i < total; i++) {
            const char *image = class_image(classes[i]);
            if (!interesting_image(image))
                continue;
            rows[kept].name = class_getName(classes[i]);
            rows[kept].image = image;
            kept++;
        }
        probe_note("class-count", "total=%d interesting=%zu", total, kept);
        record_image_rows(rows, kept);
        free(rows);
        free(classes);

        unsigned int protocol_count = 0;
        Protocol *__unsafe_unretained *protocols = objc_copyProtocolList(&protocol_count);
        if (protocols) {
            record_protocol_rows(protocols, protocol_count);
            free((void *)protocols);
        }
        else {
            probe_note("protocol-count", "total=0");
        }

        for (size_t i = 0; i < sizeof(expected_classes) / sizeof(expected_classes[0]); i++) {
            const char *name = expected_classes[i];
            Class cls = objc_lookUpClass(name);
            if (cls)
                probe_note("class", "name=%s found=yes image=%s", name, class_image(cls));
            else
                probe_note("class-missing", "name=%s found=no", name);
        }

        static const char *const roots[] = {"NSObject", "NSProxy"};
        for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
            Class root = objc_lookUpClass(roots[i]);
            if (!root) {
                probe_note("class-missing", "name=%s found=no", roots[i]);
                continue;
            }
            Class super = class_getSuperclass(root);
            probe_note("root", "class=%s superclass=%s image=%s", class_getName(root),
                       super ? class_getName(super) : "nil", class_image(root));
        }

        record_cluster("nsstring-empty", @"");
        record_cluster("nsstring-format", [NSString stringWithFormat:@"x"]);
        record_cluster("nsmutablestring", [NSMutableString stringWithString:@"x"]);
        record_cluster("nsarray-empty", @[]);
        record_cluster("nsarray-one", @[ @1 ]);
        record_cluster("nsmutarray", [NSMutableArray array]);
        record_cluster("nsdict-empty", @{});
        record_cluster("nsdict-one", @{@"k" : @1});
        record_cluster("nsmutdict", [NSMutableDictionary dictionary]);
        record_cluster("nsset-one", [NSSet setWithObject:@1]);
        record_cluster("nsmutset", [NSMutableSet set]);
        record_cluster("nsdata", [NSData data]);
        record_cluster("nsnumber-int", [NSNumber numberWithInt:1]);
        record_cluster("nsindexpath", [NSIndexPath indexPathWithIndex:1]);

        record_tagged("number-int", @1);
        record_tagged("number-yes", @YES);
        record_tagged("number-double", @2.5);
        record_tagged("string", @"x");
        record_tagged("string-empty", @"");
        record_tagged("date", [NSDate dateWithTimeIntervalSinceReferenceDate:0]);

        record_tagged("runtime-number-int", [NSNumber numberWithInt:1]);
        record_tagged("runtime-number-longlong-small", [NSNumber numberWithLongLong:1]);
        record_tagged("runtime-number-longlong-large", [NSNumber numberWithLongLong:INT64_MAX]);
        record_tagged("runtime-number-double", [NSNumber numberWithDouble:2.5]);
        record_tagged("runtime-number-bool", [NSNumber numberWithBool:YES]);
        record_tagged("runtime-string-short", [NSString stringWithFormat:@"%s", "abc"]);
        record_tagged("runtime-string-long",
                      [NSString stringWithFormat:@"%s", "a string too long for one pointer"]);
        record_tagged("runtime-string-non-ascii", [NSString stringWithFormat:@"caf%C", 0x00e9]);
        record_tagged("runtime-date",
                      [NSDate
                          dateWithTimeInterval:1
                                     sinceDate:[NSDate dateWithTimeIntervalSinceReferenceDate:0]]);
        record_tagged("runtime-indexpath", [NSIndexPath indexPathWithIndex:1]);
    }
    return 0;
}
