// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The class of an IOSurfaceRef: each can be used as the other.

#ifndef IOSURFACEOBJC_H
#define IOSURFACEOBJC_H

#import <Foundation/Foundation.h>
#include <IOSurface/IOSurfaceTypes.h>

#ifdef __cplusplus
extern "C" {
#endif

NS_ASSUME_NONNULL_BEGIN

typedef NSString *IOSurfacePropertyKey;

// The same strings as kIOSurface...
extern IOSurfacePropertyKey const IOSurfacePropertyKeyAllocSize;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyWidth;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyHeight;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyBytesPerRow;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyBytesPerElement;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyElementWidth;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyElementHeight;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyOffset;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPixelFormat;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyCacheMode;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPixelSizeCastingAllowed;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyName;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneInfo;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneWidth;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneHeight;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneBytesPerRow;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneOffset;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneSize;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneBase;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneBytesPerElement;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneElementWidth;
extern IOSurfacePropertyKey const IOSurfacePropertyKeyPlaneElementHeight;

@interface IOSurface : NSObject

- (nullable instancetype)initWithProperties:(NSDictionary<IOSurfacePropertyKey, id> *)properties;

- (kern_return_t)lockWithOptions:(IOSurfaceLockOptions)options seed:(nullable uint32_t *)seed;
- (kern_return_t)unlockWithOptions:(IOSurfaceLockOptions)options seed:(nullable uint32_t *)seed;

@property(readonly) IOSurfaceID surfaceID;
@property(readonly) NSInteger allocationSize;
@property(readonly) NSInteger width;
@property(readonly) NSInteger height;
@property(readonly) void *baseAddress NS_RETURNS_INNER_POINTER;
@property(readonly) OSType pixelFormat;
@property(readonly) NSInteger bytesPerRow;
@property(readonly) NSInteger bytesPerElement;
@property(readonly) NSInteger elementWidth;
@property(readonly) NSInteger elementHeight;
@property(readonly) uint32_t seed;

@property(readonly) NSUInteger planeCount;
- (NSInteger)widthOfPlaneAtIndex:(NSUInteger)planeIndex;
- (NSInteger)heightOfPlaneAtIndex:(NSUInteger)planeIndex;
- (NSInteger)bytesPerRowOfPlaneAtIndex:(NSUInteger)planeIndex;
- (NSInteger)bytesPerElementOfPlaneAtIndex:(NSUInteger)planeIndex;
- (NSInteger)elementWidthOfPlaneAtIndex:(NSUInteger)planeIndex;
- (NSInteger)elementHeightOfPlaneAtIndex:(NSUInteger)planeIndex;
- (void *)baseAddressOfPlaneAtIndex:(NSUInteger)planeIndex NS_RETURNS_INNER_POINTER;

- (void)setAttachment:(id)anObject forKey:(NSString *)key;
- (nullable id)attachmentForKey:(NSString *)key;
- (void)removeAttachmentForKey:(NSString *)key;
- (void)setAllAttachments:(NSDictionary<NSString *, id> *)dict;
- (nullable NSDictionary<NSString *, id> *)allAttachments;
- (void)removeAllAttachments;

@property(readonly, getter=isInUse) BOOL inUse;
- (void)incrementUseCount;
- (void)decrementUseCount;
@property(readonly) int32_t localUseCount;

@property(readonly) BOOL allowsPixelSizeCasting;
- (kern_return_t)setPurgeable:(IOSurfacePurgeabilityState)newState
                     oldState:(nullable IOSurfacePurgeabilityState *)oldState;

@end

NS_ASSUME_NONNULL_END

#ifdef __cplusplus
}
#endif

#endif
