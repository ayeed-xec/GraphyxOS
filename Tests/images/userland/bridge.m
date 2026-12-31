/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation's objects as Objective-C objects, and Objective-C objects in its
 * functions and collections.
 */

#include "check.h"
#include "crash.h"

#include <Block.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <objc/NSObject.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <string.h>

extern int arc_bridge_checks(void);
extern id objc_loadWeakRetained(id *location);
extern void objc_destroyWeak(id *location);

@interface NSObject (Described)
- (CFStringRef)description;
- (BOOL)_tryRetain;
@end

@interface NSException : NSObject
+ (void)raise:(CFStringRef)name format:(CFStringRef)format, ...;
- (CFStringRef)name;
- (CFStringRef)reason;
@end

static int alive;

/* Larger than registers return. */
typedef struct {
    long part[5];
} Large;

@interface Answer : NSObject
@end

@implementation Answer

- (double)sum:(int)a:(double)b:(long)c:(long)d:(long)e:(long)f:(long)g:(float)h
{
    return a + b + (double)(c + d + e + f + g) + (double)h;
}

- (Large)large:(long)first
{
    return (Large){{first, first + 1, first + 2, first + 3, first + 4}};
}

@end

/* It has none of the methods that it is asked for. */
@interface Proxy : NSObject {
  @public
    id target;
}
@end

@implementation Proxy

- (id)forwardingTargetForSelector:(SEL)selector
{
    (void)selector;
    return target;
}

@end

/* Equal by value, which a CF collection finds out by asking. */
@interface Value : NSObject {
  @public
    int number;
}
@end

@implementation Value

+ (Value *)of:(int)number
{
    Value *value = [Value new];

    value->number = number;
    alive++;
    return value;
}

- (void)dealloc
{
    alive--;
    [super dealloc];
}

- (BOOL)isEqual:(id)other
{
    return [other isKindOfClass:[Value class]] && ((Value *)other)->number == number;
}

- (NSUInteger)hash
{
    return (NSUInteger)number;
}

@end

/* A string of its own making, as a subclass of Foundation's NSString is. */
@interface Repeated : NSObject {
  @public
    unsigned short character;
    NSUInteger count;
}
@end

@implementation Repeated

- (NSUInteger)length
{
    return count;
}

- (unsigned short)characterAtIndex:(NSUInteger)index
{
    return index < count ? character : 0;
}

- (void)getCharacters:(unsigned short *)buffer range:(CFRange)range
{
    for (CFIndex i = 0; i < range.length; i++)
        buffer[i] = [self characterAtIndex:(NSUInteger)(range.location + i)];
}

- (CFTypeID)_cfTypeID
{
    return CFStringGetTypeID();
}

- (const char *)_fastCStringContents:(BOOL)terminated
{
    (void)terminated;
    return NULL;
}

- (const unsigned short *)_fastCharacterContents
{
    return NULL;
}

@end

static const char *class_of(CFTypeRef object)
{
    return object_getClassName((id)object);
}

static void classes(void)
{
    CFStringRef string =
        CFStringCreateWithCString(NULL, "a string of some length", kCFStringEncodingASCII);
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    int one = 1;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &one);

    CHECK(strcmp(class_of(CFSTR("constant")), "__NSCFConstantString") == 0);
    CHECK(strcmp(class_of(string), "__NSCFString") == 0);
    CHECK(strcmp(class_of(number), "__NSCFNumber") == 0);
    CHECK(strcmp(class_of(kCFBooleanTrue), "__NSCFBoolean") == 0);
    CHECK(strcmp(class_of(kCFNull), "NSNull") == 0);
    CHECK(strcmp(class_of(kCFAllocatorSystemDefault), "__NSCFType") == 0);
    CHECK(strcmp(class_of(CFRunLoopGetCurrent()), "__NSCFType") == 0);
    CHECK([(id)array isKindOfClass:[NSObject class]]);

    /* A message does what the function does. */
    CHECK([(id)string isEqual:(id)CFSTR("a string of some length")]);
    CHECK([(id)CFSTR("a string of some length") hash] == CFHash(string));
    CHECK(![(id)string isEqual:nil] && ![(id)string isEqual:(id)number]);
    CHECK(CFGetRetainCount(string) == 1);
    [(id)string retain];
    CHECK(CFGetRetainCount(string) == 2 && [(id)string retainCount] == 2);
    [(id)string release];
    CHECK(CFGetRetainCount(string) == 1);
    CHECK(CFEqual([(id)number description], CFSTR("")) == false);

    CFRelease(number);
    CFRelease(array);
    CFRelease(string);
}

static void collections(void)
{
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFMutableDictionaryRef dictionary = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableSetRef set = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    Value *three = [Value of:3], *also = [Value of:3], *four = [Value of:4];

    CFArrayAppendValue(array, three);
    CHECK([three retainCount] == 2);
    CHECK(CFArrayContainsValue(array, CFRangeMake(0, 1), also));
    CHECK(!CFArrayContainsValue(array, CFRangeMake(0, 1), four));
    CFDictionarySetValue(dictionary, three, CFSTR("three"));
    CFDictionarySetValue(dictionary, four, four);
    CHECK(CFDictionaryGetValue(dictionary, also) == CFSTR("three"));
    CFSetAddValue(set, three);
    CFSetAddValue(set, also);
    CHECK(CFSetGetCount(set) == 1);
    CHECK(CFEqual(three, also) && !CFEqual(three, CFSTR("3")) && !CFEqual(CFSTR("3"), three));
    CHECK(CFGetTypeID(three) != CFStringGetTypeID());

    [three release];
    [also release];
    [four release];
    CHECK(alive == 2);
    CFRelease(set);
    CFRelease(dictionary);
    CFRelease(array);
    CHECK(alive == 0);
}

static void blocks_and_queues(void)
{
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    dispatch_queue_t queue = dispatch_queue_create("bridge", NULL);
    __block int calls = 0;
    int add = 5;
    void (^block)(void) = ^{
      calls += add;
    };
    id copy = [(id)block copy];
    Class parent = Nil;

    for (Class c = object_getClass(copy); c != Nil && parent == Nil; c = class_getSuperclass(c))
        if (strcmp(class_getName(c), "NSBlock") == 0)
            parent = c;
    CHECK(parent != Nil && class_getSuperclass(parent) == [NSObject class]);
    CHECK([(id) ^ {} isKindOfClass:parent] && [(id)block isKindOfClass:parent]);
    CHECK(copy != (id)block);

    CFArrayAppendValue(array, copy);
    CFArrayAppendValue(array, queue);
    [copy release];
    dispatch_release(queue);
    dispatch_sync((dispatch_queue_t)CFArrayGetValueAtIndex(array, 1),
                  (void (^)(void))CFArrayGetValueAtIndex(array, 0));
    CHECK(calls == 5);
    CFRelease(array);
}

static void subclass(void)
{
    Repeated *string = [Repeated new];
    CFStringRef cf = (CFStringRef)(id)string;
    unsigned short buffer[4] = {0};

    string->character = 'z';
    string->count = 3;
    CHECK(CFGetTypeID(string) == CFStringGetTypeID());
    CHECK(CFStringGetLength(cf) == 3);
    CHECK(CFStringGetCharacterAtIndex(cf, 1) == 'z');
    CFStringGetCharacters(cf, CFRangeMake(0, 3), buffer);
    CHECK(buffer[0] == 'z' && buffer[2] == 'z' && buffer[3] == 0);
    CHECK(CFStringCompare(cf, CFSTR("zzz"), 0) == kCFCompareEqualTo);
    CHECK(CFStringCompare(CFSTR("zzy"), cf, 0) == kCFCompareLessThan);
    [string release];
}

static void beside(void)
{
    static char key;
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    Value *value = [Value of:1];
    id weak = nil;

    /* The count of a program's own object, which has no CF header to read it from. */
    CHECK(CFGetRetainCount((CFTypeRef)value) == 1);
    CFRetain((CFTypeRef)value);
    CHECK(CFGetRetainCount((CFTypeRef)value) == 2 && [value retainCount] == 2);
    CFRelease((CFTypeRef)value);
    CHECK(CFGetRetainCount((CFTypeRef)value) == 1);

    /* An error is an NSError, which is Foundation's (ADR-327). */
    CFErrorRef const error = CFErrorCreate(NULL, CFSTR("Domain"), 3, NULL);
    CHECK(strcmp(object_getClassName((id)error), "__NSCFError") == 0);
    CHECK(strcmp(class_getName(class_getSuperclass(object_getClass((id)error))), "NSError") == 0);
    CHECK([(id)error isEqual:(id)error] && [(id)error hash] == CFHash(error));
    CHECK([(id)error retainCount] == 1);
    CFRelease(error);

    /* A CF object has associated objects, and weak references that end with it. */
    objc_setAssociatedObject((id)array, &key, value, OBJC_ASSOCIATION_RETAIN);
    [value release];
    @autoreleasepool {
        CHECK(alive == 1 && objc_getAssociatedObject((id)array, &key) == value);
    }
    objc_storeWeak(&weak, (id)array);
    CHECK(objc_loadWeakRetained(&weak) == (id)array);
    CFRelease(array);
    CHECK(CFGetRetainCount(array) == 1);
    CFRelease(array);
    CHECK(alive == 0);
    CHECK(objc_loadWeakRetained(&weak) == nil);
    objc_destroyWeak(&weak);
}

static void pools(void)
{
    __block int during = -1;
    CFMutableArrayRef array;

    @autoreleasepool {
        CFAutorelease([Value of:7]);
        array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        CFRetain(array);
        CFAutorelease(array);
        CHECK(alive == 1 && CFGetRetainCount(array) == 2);
    }
    CHECK(alive == 0 && CFGetRetainCount(array) == 1);
    CFRelease(array);

    /* A run loop drains what a callout autoreleased before it calls the next. */
    CFRunLoopPerformBlock(CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, ^{
      [[Value of:8] autorelease];
    });
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, false);
    CFRunLoopPerformBlock(CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, ^{
      during = alive;
    });
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, false);
    CHECK(during == 0);
}

static void exceptions(void)
{
    int caught = 0;

    @try {
        [(id)CFSTR("x") performSelector:sel_registerName("noSuchMethod")];
    }
    @catch (NSException *e) {
        caught++;
        CHECK(CFEqual([e name], CFSTR("NSInvalidArgumentException")));
        CHECK(CFStringHasPrefix(
            [e reason], CFSTR("-[__NSCFConstantString noSuchMethod]: unrecognized selector")));
    }
    @try {
        [NSException raise:CFSTR("Mine") format:CFSTR("%d of %@"), 2, CFSTR("many")];
    }
    @catch (NSException *e) {
        caught++;
        CHECK(CFEqual([e name], CFSTR("Mine")) && CFEqual([e reason], CFSTR("2 of many")));
    }
    CHECK(caught == 2);
}

static void forwarding(void)
{
    Proxy *proxy = [Proxy new];
    Large large;
    int caught = 0;

    proxy->target = [Answer new];
    CHECK([(Answer *)(id)proxy sum:1:2.5:3:4:5:6:7:0.25F] == 28.75);
    large = [(Answer *)(id)proxy large:10];
    CHECK(large.part[0] == 10 && large.part[4] == 14);
    [proxy->target release];
    proxy->target = nil;
    @try {
        (void)[(Answer *)(id)proxy large:10];
    }
    @catch (NSException *e) {
        caught++;
        CHECK(CFStringHasPrefix([e reason], CFSTR("-[Proxy large:]: unrecognized selector")));
    }
    CHECK(caught == 1);
    [proxy release];
}

#define THREADS 4
#define ROUNDS 20000

static CFTypeRef shared[2];

static void *count(void *unused)
{
    (void)unused;
    for (int i = 0; i < ROUNDS; i++) {
        CFTypeRef object = shared[i & 1];

        CFRetain(object);
        [(id)object retain];
        CFRelease(object);
        [(id)object release];
    }
    return NULL;
}

static void counts_from_threads(void)
{
    pthread_t threads[THREADS];

    shared[0] = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    shared[1] = [Value of:1];
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_create(&threads[i], NULL, count, NULL) == 0);
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_join(threads[i], NULL) == 0);
    CHECK(CFGetRetainCount(shared[0]) == 1 && [(id)shared[1] retainCount] == 1);
    CFRelease(shared[0]);
    CFRelease(shared[1]);
    CHECK(alive == 0);
}

int main(void)
{
    @autoreleasepool {
        classes();
        collections();
        blocks_and_queues();
        subclass();
        beside();
        pools();
        exceptions();
        forwarding();
        counts_from_threads();
    }
    failures += arc_bridge_checks();
    return finish("bridge");
}
