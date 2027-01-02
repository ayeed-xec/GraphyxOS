/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The public header of FSEvents.framework: a program is told which directories changed. Names,
 * types and values are those of Apple's documentation ("File System Events"). Only what works is
 * declared; Docs/spec/FSEvents-exports.md has the rest.
 */

#ifndef __FSEVENTS__
#define __FSEVENTS__

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <sys/types.h>

CF_ASSUME_NONNULL_BEGIN
CF_IMPLICIT_BRIDGING_ENABLED
CF_EXTERN_C_BEGIN

typedef UInt32 FSEventStreamCreateFlags;
typedef UInt32 FSEventStreamEventFlags;
typedef UInt64 FSEventStreamEventId;

typedef struct __FSEventStream *FSEventStreamRef;
typedef const struct __FSEventStream *ConstFSEventStreamRef;

enum {
    kFSEventStreamCreateFlagNone = 0x00000000,
    /* The paths come as a CFArray of CFString. */
    kFSEventStreamCreateFlagUseCFTypes = 0x00000001,
    /* The first change after a quiet time is told at once, and only later ones are collected. */
    kFSEventStreamCreateFlagNoDefer = 0x00000002,
    kFSEventStreamCreateFlagWatchRoot = 0x00000004,
    kFSEventStreamCreateFlagIgnoreSelf = 0x00000008,
    kFSEventStreamCreateFlagFileEvents = 0x00000010,
    kFSEventStreamCreateFlagMarkSelf = 0x00000020,
    /* With UseCFTypes: a CFArray of CFDictionary with the keys below. */
    kFSEventStreamCreateFlagUseExtendedData = 0x00000040,
    kFSEventStreamCreateFlagFullHistory = 0x00000080,
};

#define kFSEventStreamEventExtendedDataPathKey CFSTR("path")
#define kFSEventStreamEventExtendedFileIDKey CFSTR("fileID")

enum {
    kFSEventStreamEventFlagNone = 0x00000000,
    /* Something changed at the path or anywhere below it. */
    kFSEventStreamEventFlagMustScanSubDirs = 0x00000001,
    kFSEventStreamEventFlagUserDropped = 0x00000002,
    kFSEventStreamEventFlagKernelDropped = 0x00000004,
    kFSEventStreamEventFlagEventIdsWrapped = 0x00000008,
    /* No change: what happened before the stream began is all told. */
    kFSEventStreamEventFlagHistoryDone = 0x00000010,
    kFSEventStreamEventFlagRootChanged = 0x00000020,
    kFSEventStreamEventFlagMount = 0x00000040,
    kFSEventStreamEventFlagUnmount = 0x00000080,
    /* Only with kFSEventStreamCreateFlagFileEvents. */
    kFSEventStreamEventFlagItemCreated = 0x00000100,
    kFSEventStreamEventFlagItemRemoved = 0x00000200,
    kFSEventStreamEventFlagItemInodeMetaMod = 0x00000400,
    kFSEventStreamEventFlagItemRenamed = 0x00000800,
    kFSEventStreamEventFlagItemModified = 0x00001000,
    kFSEventStreamEventFlagItemFinderInfoMod = 0x00002000,
    kFSEventStreamEventFlagItemChangeOwner = 0x00004000,
    kFSEventStreamEventFlagItemXattrMod = 0x00008000,
    kFSEventStreamEventFlagItemIsFile = 0x00010000,
    kFSEventStreamEventFlagItemIsDir = 0x00020000,
    kFSEventStreamEventFlagItemIsSymlink = 0x00040000,
    kFSEventStreamEventFlagOwnEvent = 0x00080000,
    kFSEventStreamEventFlagItemIsHardlink = 0x00100000,
    kFSEventStreamEventFlagItemIsLastHardlink = 0x00200000,
    kFSEventStreamEventFlagItemCloned = 0x00400000,
};

enum {
    kFSEventStreamEventIdSinceNow = 0xFFFFFFFFFFFFFFFFULL,
};

typedef struct FSEventStreamContext {
    CFIndex version; /* 0 */
    void *_Nullable info;
    CFAllocatorRetainCallBack _Nullable retain;
    CFAllocatorReleaseCallBack _Nullable release;
    CFAllocatorCopyDescriptionCallBack _Nullable copyDescription;
} FSEventStreamContext;

/* eventPaths is a char ** unless the stream was made with kFSEventStreamCreateFlagUseCFTypes. */
typedef CALLBACK_API_C(void, FSEventStreamCallback)(ConstFSEventStreamRef streamRef,
                                                    void *_Nullable clientCallBackInfo,
                                                    size_t numEvents, void *eventPaths,
                                                    const FSEventStreamEventFlags *eventFlags,
                                                    const FSEventStreamEventId *eventIds);

CF_EXPORT FSEventStreamRef _Nullable FSEventStreamCreate(
    CFAllocatorRef _Nullable allocator, FSEventStreamCallback callback,
    FSEventStreamContext *_Nullable context, CFArrayRef pathsToWatch,
    FSEventStreamEventId sinceWhen, CFTimeInterval latency, FSEventStreamCreateFlags flags)
    API_AVAILABLE(macos(10.5));

CF_EXPORT void FSEventStreamRetain(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));
CF_EXPORT void FSEventStreamRelease(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));

CF_EXPORT FSEventStreamEventId FSEventStreamGetLatestEventId(ConstFSEventStreamRef streamRef)
    API_AVAILABLE(macos(10.5));
CF_EXPORT dev_t FSEventStreamGetDeviceBeingWatched(ConstFSEventStreamRef streamRef)
    API_AVAILABLE(macos(10.5));
CF_EXPORT CFArrayRef FSEventStreamCopyPathsBeingWatched(ConstFSEventStreamRef streamRef)
    CF_RETURNS_RETAINED API_AVAILABLE(macos(10.5));

/* The latest event of the whole system. */
CF_EXPORT FSEventStreamEventId FSEventsGetCurrentEventId(void) API_AVAILABLE(macos(10.5));
/* NULL: no events are kept for that device, so numbers from before mean nothing. */
CF_EXPORT CFUUIDRef _Nullable FSEventsCopyUUIDForDevice(dev_t dev) CF_RETURNS_RETAINED
    API_AVAILABLE(macos(10.5));

CF_EXPORT void FSEventStreamScheduleWithRunLoop(FSEventStreamRef streamRef, CFRunLoopRef runLoop,
                                                CFStringRef runLoopMode)
    API_DEPRECATED("Use FSEventStreamSetDispatchQueue instead.", macos(10.5, 13.0));
CF_EXPORT void FSEventStreamUnscheduleFromRunLoop(FSEventStreamRef streamRef, CFRunLoopRef runLoop,
                                                  CFStringRef runLoopMode)
    API_DEPRECATED("Use FSEventStreamSetDispatchQueue instead.", macos(10.5, 13.0));
/* NULL ends the calls on the queue. */
CF_EXPORT void FSEventStreamSetDispatchQueue(FSEventStreamRef streamRef,
                                             dispatch_queue_t _Nullable q)
    API_AVAILABLE(macos(10.6));
CF_EXPORT void FSEventStreamInvalidate(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));

CF_EXPORT Boolean FSEventStreamStart(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));
CF_EXPORT void FSEventStreamStop(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));

/* The number of the latest event of this stream, 0 when it had none. */
CF_EXPORT FSEventStreamEventId FSEventStreamFlushAsync(FSEventStreamRef streamRef)
    API_AVAILABLE(macos(10.5));
/* The callback has had everything from before the call when this returns. */
CF_EXPORT void FSEventStreamFlushSync(FSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));

CF_EXPORT void FSEventStreamShow(ConstFSEventStreamRef streamRef) API_AVAILABLE(macos(10.5));
CF_EXPORT CFStringRef FSEventStreamCopyDescription(ConstFSEventStreamRef streamRef)
    CF_RETURNS_RETAINED API_AVAILABLE(macos(10.5));

/* At most 8 paths of directories, whose events are left out. */
CF_EXPORT Boolean FSEventStreamSetExclusionPaths(FSEventStreamRef streamRef,
                                                 CFArrayRef pathsToExclude)
    API_AVAILABLE(macos(10.9));

CF_EXTERN_C_END
CF_IMPLICIT_BRIDGING_DISABLED
CF_ASSUME_NONNULL_END

#endif
