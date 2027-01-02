// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "test.h"

#include <objc/runtime.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// libobjc's, which a compiler calls for __weak.
extern id objc_initWeak(id *where, id object);
extern void objc_destroyWeak(id *where);

static void layout(void)
{
    IOSurfaceRef s = surface_make(100, 10, 0);
    CHECK(s != NULL);
    if (s == NULL)
        return;
    CHECK(CFGetTypeID(s) == IOSurfaceGetTypeID());
    CHECK(IOSurfaceGetID(s) != 0);
    CHECK(IOSurfaceGetWidth(s) == 100 && IOSurfaceGetHeight(s) == 10);
    CHECK(IOSurfaceGetBytesPerRow(s) == 512); // claim 31
    CHECK(IOSurfaceGetBytesPerElement(s) == 4);
    CHECK(IOSurfaceGetElementWidth(s) == 1 && IOSurfaceGetElementHeight(s) == 1);
    CHECK(IOSurfaceGetPixelFormat(s) == 0x42475241);
    CHECK(IOSurfaceGetAllocSize(s) >= 5120 && IOSurfaceGetAllocSize(s) % 16384 == 0);
    CHECK(IOSurfaceGetPlaneCount(s) == 0);
    CHECK(IOSurfaceGetWidthOfPlane(s, 0) == 100 && IOSurfaceGetWidthOfPlane(s, 1) == 0);
    CHECK(IOSurfaceGetBaseAddressOfPlane(s, 1) == NULL);
    CHECK(IOSurfaceAllowsPixelSizeCasting(s));

    uint8_t *pixels = IOSurfaceGetBaseAddress(s);
    CHECK(pixels != NULL && IOSurfaceGetBaseAddress(s) == pixels);
    if (pixels != NULL) {
        size_t set = 0;
        for (size_t i = 0; i < IOSurfaceGetAllocSize(s); i++)
            set += pixels[i] != 0;
        CHECK(set == 0); // nobody else's old memory
        memset(pixels, 0xa5, IOSurfaceGetAllocSize(s));
        CHECK(pixels[IOSurfaceGetAllocSize(s) - 1] == 0xa5);
    }
    CFRelease(s);

    s = surface_make(64, 2, 257);
    CHECK(s != NULL && IOSurfaceGetBytesPerRow(s) == 257); // claim 32
    if (s != NULL)
        CFRelease(s);
    CHECK(surface_make(16385, 1, 0) == NULL && surface_make(1, 16385, 0) == NULL);
    CHECK(surface_make(100, 1, 399) == NULL); // no row fits
    CHECK(surface_make(-1, 1, 0) == NULL);
    CHECK(IOSurfaceCreate((CFDictionaryRef) @{(id)kIOSurfaceWidth : @"wide"}) == NULL);
    CHECK(IOSurfaceCreate((CFDictionaryRef) @{}) == NULL);

    CHECK(IOSurfaceGetPropertyMaximum(kIOSurfaceWidth) == 16384);
    CHECK(IOSurfaceGetPropertyMaximum(kIOSurfaceBytesPerRow) == 32768);
    CHECK(IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, 257) == 384);
    CHECK(IOSurfaceAlignProperty(kIOSurfaceAllocSize, 1) == 1);
}

static void planes(void)
{
    NSDictionary *luma = @{
        (id)kIOSurfacePlaneWidth : @64,
        (id)kIOSurfacePlaneHeight : @32,
        (id)kIOSurfacePlaneBytesPerElement : @1
    };
    NSDictionary *chroma = @{
        (id)kIOSurfacePlaneWidth : @32,
        (id)kIOSurfacePlaneHeight : @16,
        (id)kIOSurfacePlaneBytesPerElement : @2
    };
    NSDictionary *properties = @{
        (id)kIOSurfaceWidth : @64,
        (id)kIOSurfaceHeight : @32,
        (id)kIOSurfacePixelFormat : @(0x34323076), // '420v'
        (id)kIOSurfacePlaneInfo : @[ luma, chroma ],
        (id)kIOSurfacePixelSizeCastingAllowed : @NO
    };
    IOSurfaceRef s = IOSurfaceCreate((CFDictionaryRef)properties);
    CHECK(s != NULL);
    if (s == NULL)
        return;
    CHECK(IOSurfaceGetPlaneCount(s) == 2);
    CHECK(IOSurfaceGetWidthOfPlane(s, 1) == 32 && IOSurfaceGetHeightOfPlane(s, 1) == 16);
    CHECK(IOSurfaceGetBytesPerElementOfPlane(s, 1) == 2);
    CHECK(IOSurfaceGetBytesPerRowOfPlane(s, 0) % 128 == 0);
    CHECK(!IOSurfaceAllowsPixelSizeCasting(s));
    const uint8_t *first = IOSurfaceGetBaseAddressOfPlane(s, 0);
    const uint8_t *second = IOSurfaceGetBaseAddressOfPlane(s, 1);
    CHECK(first != NULL && second >= first + 32 * IOSurfaceGetBytesPerRowOfPlane(s, 0));
    CFRelease(s);
}

static void locks(void)
{
    IOSurfaceRef s = surface_make(16, 16, 0);
    uint32_t seed = 99;
    CHECK(IOSurfaceGetSeed(s) == 0); // claim 27, all of these
    CHECK(IOSurfaceLock(s, kIOSurfaceLockReadOnly, &seed) == KERN_SUCCESS && seed == 0);
    CHECK(IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, &seed) == KERN_SUCCESS && seed == 0);
    CHECK(IOSurfaceLock(s, 0, &seed) == KERN_SUCCESS && seed == 1);
    CHECK(IOSurfaceUnlock(s, 0, NULL) == KERN_SUCCESS && IOSurfaceGetSeed(s) == 1);
    CHECK(IOSurfaceUnlock(s, 0, NULL) != KERN_SUCCESS); // there is no lock
    CHECK(IOSurfaceLock(s, 0x80, NULL) != KERN_SUCCESS);

    CHECK(!IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 0);
    IOSurfaceIncrementUseCount(s);
    IOSurfaceIncrementUseCount(s);
    CHECK(IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 2);
    IOSurfaceDecrementUseCount(s);
    CHECK(IOSurfaceIsInUse(s));
    IOSurfaceDecrementUseCount(s);
    IOSurfaceDecrementUseCount(s); // one too many
    CHECK(!IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 0);

    uint32_t before = 99;
    CHECK(IOSurfaceSetPurgeable(s, kIOSurfacePurgeableVolatile, &before) == KERN_SUCCESS &&
          before == kIOSurfacePurgeableNonVolatile);
    CHECK(IOSurfaceSetPurgeable(s, kIOSurfacePurgeableKeepCurrent, &before) == KERN_SUCCESS &&
          before == kIOSurfacePurgeableVolatile);
    CHECK(IOSurfaceSetPurgeable(s, kIOSurfacePurgeableNonVolatile, &before) == KERN_SUCCESS);
    CFRelease(s);
}

static void values(void)
{
    IOSurfaceRef s = surface_make(16, 16, 0);
    CHECK(IOSurfaceCopyValue(s, CFSTR("one")) == NULL && IOSurfaceCopyAllValues(s) == NULL);
    IOSurfaceSetValue(s, CFSTR("one"), @1);
    IOSurfaceSetValues(s, (CFDictionaryRef) @{@"two" : @[ @"b", @2 ], @"three" : @"c"});
    NSDictionary *all = [(NSDictionary *)IOSurfaceCopyAllValues(s) autorelease];
    CHECK([all isEqual:@{@"one" : @1, @"two" : @[ @"b", @2 ], @"three" : @"c"}]);
    IOSurfaceRemoveValue(s, CFSTR("two"));
    CHECK(IOSurfaceCopyValue(s, CFSTR("two")) == NULL);

    NSMutableData *big = [NSMutableData dataWithLength:40000]; // no longer inside the message
    memset([big mutableBytes], 7, 40000);
    IOSurfaceSetValue(s, CFSTR("big"), big);
    CHECK([[(id)IOSurfaceCopyValue(s, CFSTR("big")) autorelease] isEqual:big]);
    IOSurfaceSetValue(s, CFSTR("bigger"), big); // over the limit: all stays as it was
    CHECK(IOSurfaceCopyValue(s, CFSTR("bigger")) == NULL);
    IOSurfaceSetValue(s, CFSTR("odd"), [[[NSObject alloc] init] autorelease]); // no property list
    CHECK([[(id)IOSurfaceCopyValue(s, CFSTR("one")) autorelease] isEqual:@1]);
    IOSurfaceRemoveAllValues(s);
    CHECK(IOSurfaceCopyAllValues(s) == NULL);
    CFRelease(s);
}

static void class(void)
{
    IOSurface *s = [[IOSurface alloc] initWithProperties:@{
        IOSurfacePropertyKeyWidth : @8,
        IOSurfacePropertyKeyHeight : @4,
        IOSurfacePropertyKeyBytesPerElement : @4
    }];
    CHECK(s != nil && [s isKindOfClass:[IOSurface class]]);
    CHECK(object_getClass(s) == [IOSurface class]);
    CHECK(CFGetTypeID((CFTypeRef)s) == IOSurfaceGetTypeID());
    CHECK(s.width == 8 && s.height == 4 && s.bytesPerRow == 128 && s.planeCount == 0);
    CHECK(s.surfaceID == IOSurfaceGetID((IOSurfaceRef)s) && s.baseAddress != NULL);
    CHECK([s retainCount] == 1);
    [s retain];
    CFRetain(s);
    CHECK([s retainCount] == 3 && CFGetRetainCount(s) == 3);
    CFRelease(s);
    [s release];
    [s setAttachment:@"x" forKey:@"y"];
    CHECK([[s attachmentForKey:@"y"] isEqual:@"x"]);
    NSSet *set = [NSSet setWithObject:s];
    CHECK([set containsObject:s]);
    CHECK([[s description] hasPrefix:@"<IOSurface: "]);
    CHECK([[IOSurface alloc] initWithProperties:@{}] == nil);

    id weak = nil;
    objc_initWeak(&weak, s);
    CHECK(objc_loadWeak(&weak) == s);
    CHECK(CFGetRetainCount(s) >= 1);
    objc_destroyWeak(&weak);
    [s release];
}

// ---- one object for a surface, and none that is left ----

#define THREADS 4
#define TURNS 400

static void *churn(void *argument)
{
    const IOSurfaceID number = *(const IOSurfaceID *)argument;
    int wrong = 0;
    for (int i = 0; i < TURNS; i++) {
        IOSurfaceRef s = IOSurfaceLookup(number); // of the port's holder, or of another thread
        if (s == NULL)
            continue;
        const uint32_t *pixels = IOSurfaceGetBaseAddress(s);
        wrong += pixels == NULL || pixels[0] != 0x12345678 || IOSurfaceGetSeed(s) != 1;
        CFRelease(s);
    }
    return (void *)(intptr_t)wrong;
}

static void lives(void)
{
    IOSurfaceRef s = surface_make(16, 16, 0);
    const IOSurfaceID first = IOSurfaceGetID(s);
    IOSurfaceRef again = IOSurfaceLookup(first);
    CHECK(again == s);
    CFRelease(again);
    CFRelease(s);
    CHECK(IOSurfaceLookup(first) == NULL); // its last holder went
    CHECK(IOSurfaceLookup(0) == NULL && IOSurfaceLookup(UINT32_MAX) == NULL);
    CHECK(IOSurfaceLookupFromMachPort(MACH_PORT_NULL) == NULL);
    CHECK(IOSurfaceLookupFromMachPort(MACH_PORT_DEAD) == NULL);
    CHECK(IOSurfaceLookupFromMachPort(mach_task_self()) == NULL);

    // A global one that a right keeps: each thread has the first and the last object in turn.
    s = IOSurfaceCreate((CFDictionaryRef) @{
        (id)kIOSurfaceWidth : @16,
        (id)kIOSurfaceHeight : @16,
        (id)kIOSurfaceBytesPerElement : @4,
        (id)kIOSurfaceIsGlobal : @YES
    });
    CHECK(s != NULL);
    if (s == NULL)
        return;
    IOSurfaceID number = IOSurfaceGetID(s);
    const mach_port_t port = IOSurfaceCreateMachPort(s);
    CHECK(MACH_PORT_VALID(port));
    IOSurfaceLock(s, 0, NULL);
    *(uint32_t *)IOSurfaceGetBaseAddress(s) = 0x12345678;
    IOSurfaceUnlock(s, 0, NULL);
    CFRelease(s);
    pthread_t threads[THREADS];
    void *wrong;
    for (int i = 0; i < THREADS; i++)
        pthread_create(&threads[i], NULL, churn, &number);
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], &wrong);
        CHECK(wrong == NULL);
    }
    s = IOSurfaceLookupFromMachPort(port);
    CHECK(s != NULL && IOSurfaceGetID(s) == number);
    if (s != NULL)
        CFRelease(s);
    CHECK(mach_port_deallocate(mach_task_self(), port) == KERN_SUCCESS);
    for (int i = 0; i < 1000 && (s = IOSurfaceLookup(number)) != NULL; i++) {
        CFRelease(s); // the kernel hears of the last right a little later
        usleep(1000);
    }
    CHECK(s == NULL);

    int made = 0;
    for (int i = 0; i < 600; i++) { // 9 GiB in all: more than there is
        s = surface_make(2048, 2048, 0);
        if (s == NULL)
            break;
        *(uint32_t *)IOSurfaceGetBaseAddress(s) = 1;
        CFRelease(s);
        made++;
    }
    CHECK(made == 600);
}

static void speed(void)
{
    IOSurfaceRef s = surface_make(64, 64, 0);
    const int turns = 2000;
    uint64_t start = now_ns();
    for (int i = 0; i < turns; i++) {
        IOSurfaceLock(s, 0, NULL);
        IOSurfaceUnlock(s, 0, NULL);
    }
    const uint64_t lock = (now_ns() - start) / turns;
    uint32_t sum = 0;
    start = now_ns();
    for (int i = 0; i < turns; i++)
        sum += IOSurfaceGetSeed(s);
    const uint64_t seed = (now_ns() - start) / turns;
    CHECK(sum == (uint32_t)turns * turns);
    CFRelease(s);
    start = now_ns();
    for (int i = 0; i < 200; i++)
        CFRelease(surface_make(1920, 1080, 0));
    printf("iosurface: lock and unlock %llu ns, seed %llu ns, a 1920 x 1080 one %llu ns\n", lock,
           seed, (now_ns() - start) / 200);
}

void alone(void)
{
    layout();
    planes();
    locks();
    values();
    class();
    lives();
    speed();
}
