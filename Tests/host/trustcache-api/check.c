/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * S12 / WP1.11: TrustCache/API.h has to give XNU's four includers the types,
 * enums and signatures they name. This compiles the header the way a kernel
 * translation unit does and checks the values the kernel's checks depend on:
 * the hash and UUID sizes its buffers are declared with, the enum order its
 * comparisons use, and the shape of every interface typedef amfi.h declares.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <TrustCache/API.h>

static int passed;
static int failed;

static void check(const char *what, int ok)
{
    if (ok) {
        passed++;
    }
    else {
        printf("FAIL: %s\n", what);
        failed++;
    }
}

/* The interface shape amfi.h expects: these must be assignable to the
 * function pointer types it declares, or a provider cannot fill them in. */
static TCReturn_t fake_load(TrustCacheRuntime_t *runtime, TCType_t type, TrustCache_t *cache,
                            const uintptr_t payloadAddr, const size_t payloadSize,
                            const uintptr_t manifestAddr, const size_t manifestSize)
{
    (void)runtime;
    (void)type;
    (void)cache;
    (void)payloadAddr;
    (void)payloadSize;
    (void)manifestAddr;
    (void)manifestSize;
    return (TCReturn_t){.error = kTCReturnSuccess};
}

static TCReturn_t fake_query(const TrustCacheRuntime_t *runtime, TCQueryType_t queryType,
                             const uint8_t cdhash[kTCEntryHashSize], TrustCacheQueryToken_t *token)
{
    (void)runtime;
    (void)queryType;
    (void)cdhash;
    (void)token;
    return (TCReturn_t){.error = kTCReturnNotFound};
}

int main(void)
{
    check("kTCEntryHashSize is 20", kTCEntryHashSize == 20);
    check("kUUIDSize is 16", kUUIDSize == 16);

    check("kTCTypeInvalid is 0", kTCTypeInvalid == 0);
    check("kTCTypeStatic is 3", kTCTypeStatic == 3);
    check("kTCTypeCryptex1BootApp is 7", kTCTypeCryptex1BootApp == 7);
    check("kTCTypeTotal counts the named types", kTCTypeTotal == 8);
    check("kTCQueryTypeAll is 0", kTCQueryTypeAll == 0);
    check("the three query scopes are distinct and below kTCQueryTypeTotal",
          kTCQueryTypeAll != kTCQueryTypeStatic && kTCQueryTypeStatic != kTCQueryTypeLoadable &&
              kTCQueryTypeAll != kTCQueryTypeLoadable && kTCQueryTypeAll < kTCQueryTypeTotal &&
              kTCQueryTypeStatic < kTCQueryTypeTotal && kTCQueryTypeLoadable < kTCQueryTypeTotal);
    check("kTCReturnSuccess is 0", kTCReturnSuccess == 0);
    check("kTCReturnError is not a success", kTCReturnError != kTCReturnSuccess);

    TCReturn_t ret = {.error = kTCReturnDuplicate, .component = 0x2a, .uniqueError = 7};
    check("TCReturn_t carries error, component and uniqueError",
          ret.error == kTCReturnDuplicate && ret.component == 0x2a && ret.uniqueError == 7);
    check("TCReturn_t is three 32-bit words", sizeof(TCReturn_t) == 12);

    TrustCache_t cache;
    memset(&cache, 0, sizeof(cache));
    cache.type = kTCTypeStatic;
    cache.length = 0x1234;
    memset(cache.uuid, 0x5a, sizeof(cache.uuid));
    check("TrustCache_t holds a type, length and 16 byte UUID",
          cache.type == kTCTypeStatic && cache.length == 0x1234 && cache.uuid[0] == 0x5a &&
              sizeof(cache.uuid) == kUUIDSize);
    check("TrustCache_t payload is a pointer", sizeof(cache.payload) == sizeof(void *));

    uint8_t cdhash[kTCEntryHashSize];
    memset(cdhash, 0x11, sizeof(cdhash));
    TrustCacheQueryToken_t token = {.trustCache = &cache, .trustCacheEntry = cdhash};
    check("TrustCacheQueryToken_t names the cache and the entry",
          token.trustCache == &cache && token.trustCacheEntry == cdhash);

    /* The interface's own signature: the call kern_trustcache.c makes with
     * three bool policies and the IMG4 runtime, which is a pointer
     * (IMG4_RUNTIME_DEFAULT is `const img4_runtime_t *`). */
    void (*init)(TrustCacheRuntime_t *, TrustCacheMutableRuntime_t *, bool, bool, bool,
                 const struct _img4_runtime *) = trustCacheInitializeRuntime;
    check("trustCacheInitializeRuntime takes (runtime, mutable, 3 bools, runtime pointer)",
          init != NULL);
    TrustCacheRuntime_t initialized = {.numCaches = 1};
    TrustCacheMutableRuntime_t mutableInitialized = {.reserved = 1};
    init(&initialized, &mutableInitialized, true, false, false, NULL);
    check("the runtime call clears both halves",
          initialized.numCaches == 0 && mutableInitialized.reserved == 0);
    check("the runtime keeps the boot policy the kernel reads back",
          initialized.allowSecondStaticTC && !initialized.allowEngineeringTC);
    initialized.numCaches = 3;
    init(&initialized, &mutableInitialized, false, true, true, NULL);
    check("a second setup starts empty again with the new policy",
          initialized.numCaches == 0 && !initialized.allowSecondStaticTC &&
              initialized.allowEngineeringTC);

    /* The table kern_trustcache.c indexes by type before a user space load. */
    check("TCTypeConfig has one entry per type",
          sizeof(TCTypeConfig) / sizeof(TCTypeConfig[0]) == kTCTypeTotal);
    check("every type user space may load requires an entitlement value",
          TCTypeConfig[kTCTypeLTRS].entitlementValue != NULL &&
              TCTypeConfig[kTCTypeDTRS].entitlementValue != NULL &&
              TCTypeConfig[kTCTypeCryptex1BootOS].entitlementValue != NULL &&
              TCTypeConfig[kTCTypeCryptex1BootApp].entitlementValue != NULL);
    int distinct = 1;
    const TCType_t loadable[] = {kTCTypeLTRS, kTCTypeDTRS, kTCTypeCryptex1BootOS,
                                 kTCTypeCryptex1BootApp};
    for (size_t i = 0; i < sizeof(loadable) / sizeof(loadable[0]); i++) {
        for (size_t j = i + 1; j < sizeof(loadable) / sizeof(loadable[0]); j++) {
            if (TCTypeConfig[loadable[i]].entitlementValue != NULL &&
                TCTypeConfig[loadable[j]].entitlementValue != NULL &&
                strcmp(TCTypeConfig[loadable[i]].entitlementValue,
                       TCTypeConfig[loadable[j]].entitlementValue) == 0) {
                distinct = 0;
            }
        }
    }
    check("each loadable type has its own entitlement value", distinct);
    check("the types the kernel never loads from user space carry no value",
          TCTypeConfig[kTCTypeInvalid].entitlementValue == NULL &&
              TCTypeConfig[kTCTypeStatic].entitlementValue == NULL &&
              TCTypeConfig[kTCTypeEngineering].entitlementValue == NULL &&
              TCTypeConfig[kTCTypeLegacy].entitlementValue == NULL);

    /* amfi.h's interface fields, filled with functions of this shape. */
    TCReturn_t (*load)(TrustCacheRuntime_t *, TCType_t, TrustCache_t *, const uintptr_t,
                       const size_t, const uintptr_t, const size_t) = fake_load;
    TCReturn_t (*query)(const TrustCacheRuntime_t *, TCQueryType_t, const uint8_t[kTCEntryHashSize],
                        TrustCacheQueryToken_t *) = fake_query;
    TrustCacheRuntime_t runtime = {.numCaches = 0};
    TrustCacheMutableRuntime_t mutable = {.reserved = 0};
    check("a load returns kTCReturnSuccess",
          load(&runtime, kTCTypeEngineering, &cache, 0, 0, 0, 0).error == kTCReturnSuccess);
    check("a query returns kTCReturnNotFound",
          query(&runtime, kTCQueryTypeAll, cdhash, &token).error == kTCReturnNotFound);
    (void)mutable;

    printf("trustcache api: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
