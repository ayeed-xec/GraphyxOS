/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "OptionalSystemConfiguration.h"

#include <dlfcn.h>

static void *function_named(const char *name)
{
    static void *framework;
    static dispatch_once_t once;

    dispatch_once(&once, ^{
      framework = dlopen("/System/Library/Frameworks/SystemConfiguration.framework/Versions/A/"
                         "SystemConfiguration",
                         RTLD_LAZY | RTLD_LOCAL);
    });
    return framework != NULL ? dlsym(framework, name) : NULL;
}

/* A function of the framework that answers `missing` without it. */
#define OPTIONAL(result, name, parameters, arguments, missing)                                     \
    result name parameters                                                                         \
    {                                                                                              \
        static result(*real) parameters;                                                           \
        static dispatch_once_t once;                                                               \
        dispatch_once(&once, ^{                                                                    \
          real = (result(*) parameters)function_named(#name);                                      \
        });                                                                                        \
        return real != NULL ? real arguments : (missing);                                          \
    }

OPTIONAL(int, SCError, (void), (), kSCStatusFailed)
OPTIONAL(SCDynamicStoreRef, SCDynamicStoreCreate,
         (CFAllocatorRef allocator, CFStringRef name, SCDynamicStoreCallBack callout,
          SCDynamicStoreContext *context),
         (allocator, name, callout, context), NULL)
OPTIONAL(CFPropertyListRef, SCDynamicStoreCopyValue, (SCDynamicStoreRef store, CFStringRef key),
         (store, key), NULL)
OPTIONAL(Boolean, SCDynamicStoreSetValue,
         (SCDynamicStoreRef store, CFStringRef key, CFPropertyListRef value), (store, key, value),
         false)
OPTIONAL(Boolean, SCDynamicStoreRemoveValue, (SCDynamicStoreRef store, CFStringRef key),
         (store, key), false)
OPTIONAL(Boolean, SCDynamicStoreSetMultiple,
         (SCDynamicStoreRef store, CFDictionaryRef keysToSet, CFArrayRef keysToRemove,
          CFArrayRef keysToNotify),
         (store, keysToSet, keysToRemove, keysToNotify), false)
OPTIONAL(Boolean, SCDynamicStoreSetNotificationKeys,
         (SCDynamicStoreRef store, CFArrayRef keys, CFArrayRef patterns), (store, keys, patterns),
         false)
OPTIONAL(Boolean, SCDynamicStoreSetDispatchQueue, (SCDynamicStoreRef store, dispatch_queue_t queue),
         (store, queue), false)
OPTIONAL(Boolean, SCDynamicStoreSetDisconnectCallBack,
         (SCDynamicStoreRef store, SCDynamicStoreDisconnectCallBack callout), (store, callout),
         false)
OPTIONAL(CFStringRef, SCDynamicStoreCopyConsoleUser,
         (SCDynamicStoreRef store, uid_t *uid, gid_t *gid), (store, uid, gid), NULL)
OPTIONAL(CFStringRef, SCDynamicStoreKeyCreateConsoleUser, (CFAllocatorRef allocator), (allocator),
         NULL)

/* Only a format, which needs no framework. */
CFStringRef SCDynamicStoreKeyCreate(CFAllocatorRef allocator, CFStringRef format, ...)
{
    CFStringRef key;
    va_list arguments;

    va_start(arguments, format);
    key = CFStringCreateWithFormatAndArguments(allocator, NULL, format, arguments);
    va_end(arguments);
    return key;
}

OPTIONAL(SCPreferencesRef, SCPreferencesCreate,
         (CFAllocatorRef allocator, CFStringRef name, CFStringRef prefsID),
         (allocator, name, prefsID), NULL)
OPTIONAL(SCPreferencesRef, SCPreferencesCreateWithOptions,
         (CFAllocatorRef allocator, CFStringRef name, CFStringRef prefsID,
          const void *authorization, CFDictionaryRef options),
         (allocator, name, prefsID, authorization, options), NULL)
OPTIONAL(CFPropertyListRef, SCPreferencesGetValue, (SCPreferencesRef prefs, CFStringRef key),
         (prefs, key), NULL)
OPTIONAL(Boolean, SCPreferencesSetValue,
         (SCPreferencesRef prefs, CFStringRef key, CFPropertyListRef value), (prefs, key, value),
         false)
OPTIONAL(Boolean, SCPreferencesRemoveValue, (SCPreferencesRef prefs, CFStringRef key), (prefs, key),
         false)
OPTIONAL(Boolean, SCPreferencesRemoveAllValues, (SCPreferencesRef prefs), (prefs), false)
OPTIONAL(Boolean, SCPreferencesCommitChanges, (SCPreferencesRef prefs), (prefs), false)
OPTIONAL(Boolean, SCPreferencesLock, (SCPreferencesRef prefs, Boolean wait), (prefs, wait), false)
OPTIONAL(Boolean, SCPreferencesUnlock, (SCPreferencesRef prefs), (prefs), false)
