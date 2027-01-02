// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The class of the objects that surface.c makes. CoreFoundation counts their references.

#import <IOSurface/IOSurfaceObjC.h>
#import <IOSurface/IOSurfaceRef.h>
#include <objc/runtime.h>

#include "surface.h"

extern CFTypeRef _CFNonObjCRetain(CFTypeRef cf);
extern void _CFNonObjCRelease(CFTypeRef cf);

// What +alloc gives. A surface is made of its properties, so only -initWithProperties: can.
@interface IOSurfacePlaceholder : IOSurface
@end

#define SELF ((IOSurfaceRef)self)

@implementation IOSurface

+ (id)allocWithZone:(struct _NSZone *)zone
{
    (void)zone;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static id placeholder;
    pthread_mutex_lock(&lock);
    if (placeholder == nil)
        placeholder = class_createInstance([IOSurfacePlaceholder class], 0);
    pthread_mutex_unlock(&lock);
    return placeholder;
}

- (instancetype)initWithProperties:(NSDictionary<IOSurfacePropertyKey, id> *)properties
{
    [self release];
    return (id)IOSurfaceCreate((CFDictionaryRef)properties);
}

- (id)retain
{
    return (id)_CFNonObjCRetain(self);
}

- (oneway void)release
{
    _CFNonObjCRelease(self);
}

- (NSUInteger)retainCount
{
    // CoreFoundation exports no function that counts without asking this method.
    const IMP count = class_getMethodImplementation(objc_getClass("__NSCFType"), _cmd);
    return ((NSUInteger(*)(id, SEL))count)(self, _cmd);
}

- (BOOL)_tryRetain
{
    return _CFTryRetain(self) != NULL;
}

- (BOOL)_isDeallocating
{
    return _CFIsDeallocating(self);
}

- (BOOL)allowsWeakReference
{
    return !_CFIsDeallocating(self);
}

- (BOOL)retainWeakReference
{
    return _CFTryRetain(self) != NULL;
}

- (CFTypeID)_cfTypeID
{
    return IOSurfaceGetTypeID();
}

- (NSString *)description
{
    return [(NSString *)CFCopyDescription(self) autorelease];
}

- (kern_return_t)lockWithOptions:(IOSurfaceLockOptions)options seed:(uint32_t *)seed
{
    return IOSurfaceLock(SELF, options, seed);
}

- (kern_return_t)unlockWithOptions:(IOSurfaceLockOptions)options seed:(uint32_t *)seed
{
    return IOSurfaceUnlock(SELF, options, seed);
}

- (IOSurfaceID)surfaceID
{
    return IOSurfaceGetID(SELF);
}

- (NSInteger)allocationSize
{
    return (NSInteger)IOSurfaceGetAllocSize(SELF);
}

- (NSInteger)width
{
    return (NSInteger)IOSurfaceGetWidth(SELF);
}

- (NSInteger)height
{
    return (NSInteger)IOSurfaceGetHeight(SELF);
}

- (void *)baseAddress
{
    return IOSurfaceGetBaseAddress(SELF);
}

- (OSType)pixelFormat
{
    return IOSurfaceGetPixelFormat(SELF);
}

- (NSInteger)bytesPerRow
{
    return (NSInteger)IOSurfaceGetBytesPerRow(SELF);
}

- (NSInteger)bytesPerElement
{
    return (NSInteger)IOSurfaceGetBytesPerElement(SELF);
}

- (NSInteger)elementWidth
{
    return (NSInteger)IOSurfaceGetElementWidth(SELF);
}

- (NSInteger)elementHeight
{
    return (NSInteger)IOSurfaceGetElementHeight(SELF);
}

- (uint32_t)seed
{
    return IOSurfaceGetSeed(SELF);
}

- (NSUInteger)planeCount
{
    return IOSurfaceGetPlaneCount(SELF);
}

- (NSInteger)widthOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetWidthOfPlane(SELF, planeIndex);
}

- (NSInteger)heightOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetHeightOfPlane(SELF, planeIndex);
}

- (NSInteger)bytesPerRowOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetBytesPerRowOfPlane(SELF, planeIndex);
}

- (NSInteger)bytesPerElementOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetBytesPerElementOfPlane(SELF, planeIndex);
}

- (NSInteger)elementWidthOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetElementWidthOfPlane(SELF, planeIndex);
}

- (NSInteger)elementHeightOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return (NSInteger)IOSurfaceGetElementHeightOfPlane(SELF, planeIndex);
}

- (void *)baseAddressOfPlaneAtIndex:(NSUInteger)planeIndex
{
    return IOSurfaceGetBaseAddressOfPlane(SELF, planeIndex);
}

- (void)setAttachment:(id)anObject forKey:(NSString *)key
{
    IOSurfaceSetValue(SELF, (CFStringRef)key, anObject);
}

- (id)attachmentForKey:(NSString *)key
{
    return [(id)IOSurfaceCopyValue(SELF, (CFStringRef)key) autorelease];
}

- (void)removeAttachmentForKey:(NSString *)key
{
    IOSurfaceRemoveValue(SELF, (CFStringRef)key);
}

- (void)setAllAttachments:(NSDictionary<NSString *, id> *)dict
{
    IOSurfaceSetValues(SELF, (CFDictionaryRef)dict);
}

- (NSDictionary<NSString *, id> *)allAttachments
{
    return [(NSDictionary *)IOSurfaceCopyAllValues(SELF) autorelease];
}

- (void)removeAllAttachments
{
    IOSurfaceRemoveAllValues(SELF);
}

- (BOOL)isInUse
{
    return IOSurfaceIsInUse(SELF);
}

- (void)incrementUseCount
{
    IOSurfaceIncrementUseCount(SELF);
}

- (void)decrementUseCount
{
    IOSurfaceDecrementUseCount(SELF);
}

- (int32_t)localUseCount
{
    return IOSurfaceGetUseCount(SELF);
}

- (BOOL)allowsPixelSizeCasting
{
    return IOSurfaceAllowsPixelSizeCasting(SELF);
}

- (kern_return_t)setPurgeable:(IOSurfacePurgeabilityState)newState
                     oldState:(IOSurfacePurgeabilityState *)oldState
{
    uint32_t before = 0;
    const kern_return_t result = IOSurfaceSetPurgeable(SELF, newState, &before);
    if (result == KERN_SUCCESS && oldState != NULL)
        *oldState = (IOSurfacePurgeabilityState)before;
    return result;
}

@end

@implementation IOSurfacePlaceholder // one for the process, and no surface

- (id)init
{
    return nil;
}

- (id)retain
{
    return self;
}

- (oneway void)release
{
}

- (NSUInteger)retainCount
{
    return NSUIntegerMax;
}

- (BOOL)_tryRetain
{
    return YES;
}

- (BOOL)_isDeallocating
{
    return NO;
}

- (NSString *)description
{
    return @"<IOSurface: not initialized>";
}

@end
