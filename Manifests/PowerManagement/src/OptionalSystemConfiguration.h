/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What powerd uses of SystemConfiguration.framework. The framework is opened
 * when a function is first called, as IOKit.framework does it, so powerd also
 * runs on a system without it (ADR-1288). There a function answers as the real
 * one does when it cannot reach configd.
 */

#ifndef OPTIONAL_SYSTEM_CONFIGURATION_H
#define OPTIONAL_SYSTEM_CONFIGURATION_H

#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SCValidation.h>
#include <dispatch/dispatch.h>
#include <sys/types.h>

typedef const struct __SCDynamicStore *SCDynamicStoreRef;
typedef const struct __SCPreferences *SCPreferencesRef;

typedef struct {
    CFIndex version;
    void *info;
    const void *(*retain)(const void *info);
    void (*release)(const void *info);
    CFStringRef (*copyDescription)(const void *info);
} SCDynamicStoreContext;

typedef void (*SCDynamicStoreCallBack)(SCDynamicStoreRef store, CFArrayRef changedKeys, void *info);
typedef void (*SCDynamicStoreDisconnectCallBack)(SCDynamicStoreRef store, void *info);

enum {
    kSCStatusFailed = 1001,
    kSCStatusAccessError = 1003,
};

#define kSCDynamicStoreDomainState CFSTR("State:")
#define kSCPreferencesOptionRemoveWhenEmpty CFSTR("remove-when-empty")

int SCError(void);
SCDynamicStoreRef SCDynamicStoreCreate(CFAllocatorRef allocator, CFStringRef name,
                                       SCDynamicStoreCallBack callout,
                                       SCDynamicStoreContext *context);
CFPropertyListRef SCDynamicStoreCopyValue(SCDynamicStoreRef store, CFStringRef key);
Boolean SCDynamicStoreSetValue(SCDynamicStoreRef store, CFStringRef key, CFPropertyListRef value);
Boolean SCDynamicStoreRemoveValue(SCDynamicStoreRef store, CFStringRef key);
Boolean SCDynamicStoreSetMultiple(SCDynamicStoreRef store, CFDictionaryRef keysToSet,
                                  CFArrayRef keysToRemove, CFArrayRef keysToNotify);
Boolean SCDynamicStoreSetNotificationKeys(SCDynamicStoreRef store, CFArrayRef keys,
                                          CFArrayRef patterns);
Boolean SCDynamicStoreSetDispatchQueue(SCDynamicStoreRef store, dispatch_queue_t queue);
Boolean SCDynamicStoreSetDisconnectCallBack(SCDynamicStoreRef store,
                                            SCDynamicStoreDisconnectCallBack callout);
CFStringRef SCDynamicStoreCopyConsoleUser(SCDynamicStoreRef store, uid_t *uid, gid_t *gid);
CFStringRef SCDynamicStoreKeyCreateConsoleUser(CFAllocatorRef allocator);
CFStringRef SCDynamicStoreKeyCreate(CFAllocatorRef allocator, CFStringRef format, ...)
    CF_FORMAT_FUNCTION(2, 3);

SCPreferencesRef SCPreferencesCreate(CFAllocatorRef allocator, CFStringRef name,
                                     CFStringRef prefsID);
SCPreferencesRef SCPreferencesCreateWithOptions(CFAllocatorRef allocator, CFStringRef name,
                                                CFStringRef prefsID, const void *authorization,
                                                CFDictionaryRef options);
CFPropertyListRef SCPreferencesGetValue(SCPreferencesRef prefs, CFStringRef key);
Boolean SCPreferencesSetValue(SCPreferencesRef prefs, CFStringRef key, CFPropertyListRef value);
Boolean SCPreferencesRemoveValue(SCPreferencesRef prefs, CFStringRef key);
Boolean SCPreferencesRemoveAllValues(SCPreferencesRef prefs);
Boolean SCPreferencesCommitChanges(SCPreferencesRef prefs);
Boolean SCPreferencesLock(SCPreferencesRef prefs, Boolean wait);
Boolean SCPreferencesUnlock(SCPreferencesRef prefs);

#endif
