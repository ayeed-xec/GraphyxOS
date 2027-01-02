// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The Image4 and AMFI interfaces xnu's trust cache code registers against
// (libkern/img4/interface.h, libkern/amfi/amfi.h, TrustCache/API.h). Every
// trust cache object must be a GRAPHYX TCHE image (trustcache.h) signed by
// the production key (key id 1) or, when this build was compiled with one, by
// the key Tools/tcsign generated for this build (key id 2, ADR-165); anything
// else is refused.

/* libkern.h provides kern_return_t and the kernel types amfi.h uses. */
#include <sys/errno.h>

#include <kern/locks.h>
#include <libkern/libkern.h>

#include <libkern/amfi/amfi.h>

/* The img4 shim needs the kernel target headers, not an SDK. */
#define XNU_KERNEL_PRIVATE 1
#include <libkern/img4/interface.h>
#undef XNU_KERNEL_PRIVATE

#include "../include/trustcache.h"
#include "Image4Internal.h"

/* Entitlements.cpp: reads the process's signed XML entitlements blob. */
extern kern_return_t image4_entitlement_copy(proc_t proc, const char *name, void **value);
extern kern_return_t image4_entitlement_boolean(proc_t proc, const char *name);
extern kern_return_t image4_entitlement_string(proc_t proc, const char *name, const char *value);

#if defined(TC_HAVE_BUILD_KEY)
/* Written by Tools/tcsign into the build directory; never in the tree. */
#include "tc_build_key.h"
#endif

#define IMAGE4_COMPONENT_IMAGE4 1u
#define IMAGE4_COMPONENT_TC 3u
#define IMAGE4_MAX_CACHES 16u
#define IMAGE4_FORMAT_VERSION 1u

static const TrustCache_t *loaded_caches[IMAGE4_MAX_CACHES];
static tc_validated_t validated_caches[IMAGE4_MAX_CACHES];
static uint32_t cache_count;
static lck_grp_t *image4_lock_group;
static lck_mtx_t *image4_cache_lock;

/* The table is append-only: a slot is filled before the count that publishes it. */
static uint32_t tc_published_count(void)
{
    return __atomic_load_n(&cache_count, __ATOMIC_ACQUIRE);
}

static const tc_key_t tc_keys[] = {
    {.key_id = TC_KEY_ID, .public_key = {TC_PRODUCTION_PUBLIC_KEY}},
#if defined(TC_HAVE_BUILD_KEY)
    {.key_id = TC_BUILD_KEY_ID, .public_key = TC_BUILD_PUBLIC_KEY},
#endif
};

static tc_result_t tc_check(const uint8_t *data, size_t length, tc_validated_t *out)
{
    return tc_validate_keys(data, length, tc_keys, sizeof(tc_keys) / sizeof(tc_keys[0]), out);
}

static void hex(char *out, const uint8_t *bytes, size_t count)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < count; i++) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 0x0f];
    }
    out[2 * count] = 0;
}

static TCReturn_t tc_return(TCReturnError_t error, uint32_t component, uint32_t unique)
{
    TCReturn_t result;

    result.error = error;
    result.component = component;
    result.uniqueError = unique;
    return result;
}

static TCReturn_t tc_ok(void)
{
    return tc_return(kTCReturnSuccess, IMAGE4_COMPONENT_TC, 0);
}

static bool tc_type_static(TCType_t type)
{
    return type == kTCTypeStatic || type == kTCTypeEngineering || type == kTCTypeLegacy;
}

static TCReturn_t tc_add(TrustCacheRuntime_t *runtime, TCType_t type, TrustCache_t *trustCache,
                         const uintptr_t data_addr, const size_t data_size, bool static_load)
{
    const uint8_t *data = (const uint8_t *)data_addr;
    tc_validated_t validated;
    tc_result_t result;

    if (trustCache == NULL || data == NULL || data_size == 0) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    if (static_load) {
        if (!tc_type_static(type)) {
            return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
        }
    }
    else {
        if (tc_type_static(type) || type < kTCTypeLTRS || type >= kTCTypeTotal) {
            return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
        }
    }
    result = tc_check(data, data_size, &validated);
    if (result != TC_OK) {
        printf("Image4: %s trust cache refused: %s\n", static_load ? "static" : "loadable",
               tc_result_name(result));
        return tc_return(kTCReturnError, IMAGE4_COMPONENT_TC, (uint32_t)result);
    }
    if (image4_cache_lock == NULL) {
        return tc_return(kTCReturnError, IMAGE4_COMPONENT_TC, 0);
    }
    lck_mtx_lock(image4_cache_lock);
    if (cache_count >= IMAGE4_MAX_CACHES) {
        lck_mtx_unlock(image4_cache_lock);
        return tc_return(kTCReturnOutOfMemory, IMAGE4_COMPONENT_TC, 0);
    }
    for (uint32_t i = 0; i < cache_count; i++) {
        if (memcmp(loaded_caches[i]->uuid, validated.uuid, TC_UUID_SIZE) == 0) {
            lck_mtx_unlock(image4_cache_lock);
            return tc_return(kTCReturnDuplicate, IMAGE4_COMPONENT_TC, 0);
        }
    }
    trustCache->type = type;
    trustCache->length = (uint32_t)validated.length;
    memcpy(trustCache->uuid, validated.uuid, TC_UUID_SIZE);
    trustCache->payload = data;
    loaded_caches[cache_count] = trustCache;
    validated_caches[cache_count] = validated;
    uint32_t published = cache_count + 1;
    __atomic_store_n(&cache_count, published, __ATOMIC_RELEASE);
    if (runtime != NULL) {
        runtime->numCaches = published;
    }
    lck_mtx_unlock(image4_cache_lock);
    {
        char uuid[2 * TC_UUID_SIZE + 1];
        hex(uuid, validated.uuid, TC_UUID_SIZE);
        printf(
            "Image4: %s trust cache loaded: %u entries, key id %u, uuid %s\n",
            static_load ? "static" : "loadable", validated.entry_count,
            (unsigned)(data[24] | (data[25] << 8) | (data[26] << 16) | ((uint32_t)data[27] << 24)),
            uuid);
    }
    return tc_ok();
}

static TCReturn_t tc_load_module(TrustCacheRuntime_t *runtime, const TCType_t type,
                                 TrustCache_t *trustCache, const uintptr_t dataAddr,
                                 const size_t dataSize)
{
    return tc_add(runtime, type, trustCache, dataAddr, dataSize, true);
}

static TCReturn_t tc_load(TrustCacheRuntime_t *runtime, TCType_t type, TrustCache_t *trustCache,
                          const uintptr_t payloadAddr, const size_t payloadSize,
                          const uintptr_t manifestAddr, const size_t manifestSize)
{
    const uint8_t *payload = (const uint8_t *)payloadAddr;
    const uint8_t *manifest = (const uint8_t *)manifestAddr;

    /*
     * TCHE images are self-signed and carry no external manifest. xnu's
     * user-space loader passes the object and its external manifest
     * separately, so a TCHE image is accepted there only when the external
     * manifest is the same signed image; any other manifest is refused.
     */
    if (manifestSize != 0) {
        if (manifest == NULL || manifestSize != payloadSize || payload == NULL ||
            memcmp(manifest, payload, payloadSize) != 0) {
            return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
        }
    }
    return tc_add(runtime, type, trustCache, payloadAddr, payloadSize, false);
}

static const TrustCache_t *tc_find(const TrustCacheQueryToken_t *queryToken, const uint8_t **entry)
{
    const TrustCache_t *tc = queryToken->trustCache;

    if (tc == NULL || queryToken->trustCacheEntry == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < tc_published_count(); i++) {
        if (loaded_caches[i] == tc) {
            if (entry != NULL) {
                *entry = (const uint8_t *)queryToken->trustCacheEntry;
            }
            return tc;
        }
    }
    return NULL;
}

static TCReturn_t tc_query(const TrustCacheRuntime_t *runtime, TCQueryType_t queryType,
                           const uint8_t CDHash[kTCEntryHashSize],
                           TrustCacheQueryToken_t *queryToken)
{
    (void)runtime;

    if (CDHash == NULL || queryToken == NULL || queryType >= kTCQueryTypeTotal) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    /* Static caches take precedence over loaded ones. */
    uint32_t published = tc_published_count();
    for (uint32_t pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < published; i++) {
            bool is_static = tc_type_static(loaded_caches[i]->type);
            const uint8_t *entry;

            if (pass == 0 && !is_static) {
                continue;
            }
            if (pass == 1 && is_static) {
                continue;
            }
            if (queryType == kTCQueryTypeStatic && !is_static) {
                continue;
            }
            if (queryType == kTCQueryTypeLoadable && is_static) {
                continue;
            }
            entry = tc_entry_find(&validated_caches[i], CDHash);
            if (entry != NULL) {
                queryToken->trustCache = loaded_caches[i];
                queryToken->trustCacheEntry = entry;
                return tc_ok();
            }
        }
    }
    queryToken->trustCache = NULL;
    queryToken->trustCacheEntry = NULL;
    return tc_return(kTCReturnNotFound, IMAGE4_COMPONENT_TC, 0);
}

static TCReturn_t tc_get_capabilities(const TrustCache_t *trustCache,
                                      TCCapabilities_t *capabilities)
{
    if (trustCache == NULL || capabilities == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *capabilities = kTCCapabilityNone;
    return tc_ok();
}

static TCReturn_t tc_query_get_type(const TrustCacheQueryToken_t *queryToken, TCType_t *typeRet)
{
    if (queryToken == NULL || queryToken->trustCache == NULL || typeRet == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *typeRet = queryToken->trustCache->type;
    return tc_ok();
}

static TCReturn_t tc_query_get_capabilities(const TrustCacheQueryToken_t *queryToken,
                                            TCCapabilities_t *capabilities)
{
    if (queryToken == NULL || queryToken->trustCache == NULL || capabilities == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *capabilities = kTCCapabilityNone;
    return tc_ok();
}

static TCReturn_t tc_query_get_hash_type(const TrustCacheQueryToken_t *queryToken,
                                         uint8_t *hashTypeRet)
{
    const uint8_t *entry = NULL;

    if (hashTypeRet == NULL || tc_find(queryToken, &entry) == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *hashTypeRet = entry[20];
    return tc_ok();
}

static TCReturn_t tc_query_get_flags(const TrustCacheQueryToken_t *queryToken, uint64_t *flagsRet)
{
    const uint8_t *entry = NULL;

    if (flagsRet == NULL || tc_find(queryToken, &entry) == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *flagsRet = (uint64_t)entry[21];
    return tc_ok();
}

static TCReturn_t tc_query_get_constraint_category(const TrustCacheQueryToken_t *queryToken,
                                                   uint8_t *constraintCategoryRet)
{
    const uint8_t *entry = NULL;

    if (constraintCategoryRet == NULL || tc_find(queryToken, &entry) == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *constraintCategoryRet = entry[22];
    return tc_ok();
}

static TCReturn_t tc_query_get_uuid(const TrustCacheQueryToken_t *queryToken,
                                    uint8_t returnUUID[kUUIDSize])
{
    if (queryToken == NULL || queryToken->trustCache == NULL || returnUUID == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    memcpy(returnUUID, queryToken->trustCache->uuid, kUUIDSize);
    return tc_ok();
}

static TCReturn_t tc_construct_invalid(TrustCache_t *trustCache, const uint8_t *moduleAddr,
                                       size_t moduleSize)
{
    (void)trustCache;
    (void)moduleAddr;
    (void)moduleSize;
    /* Replacing a cache with an invalid one is not implemented. */
    return tc_return(kTCReturnError, IMAGE4_COMPONENT_TC, 0);
}

static TCReturn_t tc_check_runtime_for_uuid(const TrustCacheRuntime_t *runtime,
                                            const uint8_t checkUUID[kUUIDSize],
                                            const TrustCache_t **trustCacheRet)
{
    (void)runtime;

    if (checkUUID == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    for (uint32_t i = 0; i < tc_published_count(); i++) {
        if (memcmp(loaded_caches[i]->uuid, checkUUID, kUUIDSize) == 0) {
            if (trustCacheRet != NULL) {
                *trustCacheRet = loaded_caches[i];
            }
            return tc_ok();
        }
    }
    if (trustCacheRet != NULL) {
        *trustCacheRet = NULL;
    }
    return tc_return(kTCReturnNotFound, IMAGE4_COMPONENT_TC, 0);
}

static TCReturn_t tc_extract_module(TrustCache_t *trustCache, const uint8_t *dataAddr,
                                    size_t dataSize)
{
    tc_validated_t validated;
    tc_result_t result;

    if (trustCache == NULL || dataAddr == NULL || dataSize == 0) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    result = tc_check(dataAddr, dataSize, &validated);
    if (result != TC_OK) {
        return tc_return(kTCReturnError, IMAGE4_COMPONENT_TC, (uint32_t)result);
    }
    trustCache->length = (uint32_t)validated.length;
    memcpy(trustCache->uuid, validated.uuid, TC_UUID_SIZE);
    trustCache->payload = dataAddr;
    return tc_ok();
}

static TCReturn_t tc_get_module(const TrustCache_t *trustCache, const uint8_t **moduleAddrRet,
                                size_t *moduleSizeRet)
{
    if (trustCache == NULL || moduleAddrRet == NULL || moduleSizeRet == NULL ||
        trustCache->payload == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    *moduleAddrRet = trustCache->payload;
    *moduleSizeRet = trustCache->length;
    return tc_ok();
}

static TCReturn_t tc_get_uuid(const TrustCache_t *trustCache, uint8_t returnUUID[kUUIDSize])
{
    if (trustCache == NULL || returnUUID == NULL) {
        return tc_return(kTCReturnInvalidParam, IMAGE4_COMPONENT_TC, 0);
    }
    memcpy(returnUUID, trustCache->uuid, kUUIDSize);
    return tc_ok();
}

/*
 * Only i4if_version is set. It stays below 15 so xnu's payload extraction from
 * an embedded IMG4 object declines cleanly (kern_trustcache.c,
 * load_trust_cache_with_type); the retired and IMG4 v15+ entries are absent.
 */
static const img4_interface_t image4_interface = {
    .i4if_version = IMAGE4_FORMAT_VERSION,
};

/*
 * xnu calls the OSEntitlements half of the AMFI interface without a NULL
 * check on every cs_blob and every IOTaskHasEntitlement query. GRAPHYX has no
 * entitlement store yet, so contexts need no adjustment (exec must not fail),
 * and every entitlement query is refused: no task or blob is entitled.
 */
static kern_return_t ent_adjust_context(void *os_entitlements, struct cs_blob *code_signing_blob,
                                        const CEContext_t *ce_ctx)
{
    (void)os_entitlements;
    (void)code_signing_blob;
    (void)ce_ctx;
    return KERN_SUCCESS;
}

static kern_return_t ent_adjust_context_with_monitor(void *os_entitlements,
                                                     const CEQueryContext_t ce_ctx,
                                                     const void *monitor_sig_obj,
                                                     const char *identity,
                                                     const uint32_t code_signing_flags)
{
    (void)os_entitlements;
    (void)ce_ctx;
    (void)monitor_sig_obj;
    (void)identity;
    (void)code_signing_flags;
    return KERN_SUCCESS;
}

static kern_return_t ent_adjust_context_without_monitor(void *os_entitlements,
                                                        struct cs_blob *code_signing_blob)
{
    (void)os_entitlements;
    (void)code_signing_blob;
    return KERN_SUCCESS;
}

static kern_return_t ent_query_boolean(const void *os_entitlements, const char *entitlement_name)
{
    (void)os_entitlements;
    (void)entitlement_name;
    return KERN_DENIED;
}

static kern_return_t ent_query_boolean_with_proc(const proc_t proc, const char *entitlement_name)
{
    return image4_entitlement_boolean(proc, entitlement_name);
}

static kern_return_t ent_query_string(const void *os_entitlements, const char *entitlement_name,
                                      const char *entitlement_value)
{
    (void)os_entitlements;
    (void)entitlement_name;
    (void)entitlement_value;
    return KERN_DENIED;
}

static kern_return_t ent_query_string_with_proc(const proc_t proc, const char *entitlement_name,
                                                const char *entitlement_value)
{
    return image4_entitlement_string(proc, entitlement_name, entitlement_value);
}

static kern_return_t ent_copy_as_object(const void *os_entitlements, const char *entitlement_name,
                                        void **entitlement_object)
{
    (void)os_entitlements;
    (void)entitlement_name;
    if (entitlement_object != NULL) {
        *entitlement_object = NULL;
    }
    return KERN_DENIED;
}

static kern_return_t ent_copy_as_object_with_proc(const proc_t proc, const char *entitlement_name,
                                                  void **entitlement_object)
{
    return image4_entitlement_copy(proc, entitlement_name, entitlement_object);
}

static void ent_invalidate(void *os_entitlements)
{
    (void)os_entitlements;
}

static void *ent_as_dict(void *os_entitlements)
{
    (void)os_entitlements;
    return NULL;
}

static bool ent_get_xml_blob(void *os_entitlements, CS_GenericBlob **blob)
{
    (void)os_entitlements;
    if (blob != NULL) {
        *blob = NULL;
    }
    return false;
}

static bool ent_get_transmuted_blob(void *os_entitlements, const CS_GenericBlob **blob)
{
    (void)os_entitlements;
    if (blob != NULL) {
        *blob = NULL;
    }
    return false;
}

static bool no_legacy_profile_exemptions(const uint8_t **profile, size_t *profileLength)
{
    (void)profile;
    (void)profileLength;
    return false;
}

static bool no_udid(const uint8_t **udid, size_t *udidLength)
{
    (void)udid;
    (void)udidLength;
    return false;
}

static void *no_context_object(CEQueryContext_t ctx)
{
    (void)ctx;
    return NULL;
}

static const amfi_t amfi_interface = {
    .OSEntitlements_invalidate = ent_invalidate,
    .OSEntitlements_asdict = ent_as_dict,
    .OSEntitlements_get_transmuted = ent_get_transmuted_blob,
    .OSEntitlements_get_xml = ent_get_xml_blob,
    .get_legacy_profile_exemptions = no_legacy_profile_exemptions,
    .get_udid = no_udid,
    .query_context_to_object = no_context_object,
    .TrustCache =
        {
            .version = TRUST_CACHE_INTERFACE_VERSION,
            .loadModule = tc_load_module,
            .load = tc_load,
            .query = tc_query,
            .getCapabilities = tc_get_capabilities,
            .queryGetTCType = tc_query_get_type,
            .queryGetCapabilities = tc_query_get_capabilities,
            .queryGetHashType = tc_query_get_hash_type,
            .queryGetFlags = tc_query_get_flags,
            .queryGetConstraintCategory = tc_query_get_constraint_category,
            .queryGetUUID = tc_query_get_uuid,
            .constructInvalid = tc_construct_invalid,
            .checkRuntimeForUUID = tc_check_runtime_for_uuid,
            .extractModule = tc_extract_module,
            .getModule = tc_get_module,
            .getUUID = tc_get_uuid,
        },
    .OSEntitlements =
        {
            .version = OSENTITLEMENTS_INTERFACE_VERSION,
            .adjustContext = ent_adjust_context,
            .adjustContextWithMonitor = ent_adjust_context_with_monitor,
            .adjustContextWithoutMonitor = ent_adjust_context_without_monitor,
            .queryEntitlementBoolean = ent_query_boolean,
            .queryEntitlementBooleanWithProc = ent_query_boolean_with_proc,
            .queryEntitlementString = ent_query_string,
            .queryEntitlementStringWithProc = ent_query_string_with_proc,
            .copyEntitlementAsOSObject = ent_copy_as_object,
            .copyEntitlementAsOSObjectWithProc = ent_copy_as_object_with_proc,
        },
};

/*
 * What the trust caches say about a cdhash, for the MAC policy
 * (Image4Policy.c): static caches first, as query does. An entry names
 * system code with TC_FLAG_PLATFORM; an entry without it is code the owner of
 * the build trusts and that is not part of the system.
 */
signature_trust_t image4_trust(const uint8_t cdhash[TC_HASH_SIZE])
{
    TrustCacheQueryToken_t token;
    TCReturn_t result = tc_query(NULL, kTCQueryTypeAll, cdhash, &token);
    const uint8_t *entry;

    /* A query that failed may have left the token as it was. */
    if (result.error != kTCReturnSuccess || token.trustCache == NULL ||
        token.trustCacheEntry == NULL) {
        return SIGNATURE_TRUST_NONE;
    }
    entry = token.trustCacheEntry;
    return (entry[21] & TC_FLAG_PLATFORM) != 0 ? SIGNATURE_TRUST_PLATFORM : SIGNATURE_TRUST_USER;
}

void image4_hex(char *out, const uint8_t *bytes, size_t count)
{
    hex(out, bytes, count);
}

int image4_register(void)
{
    image4_lock_group = lck_grp_alloc_init("Image4", LCK_GRP_ATTR_NULL);
    if (image4_lock_group == NULL) {
        return ENOMEM;
    }
    image4_cache_lock = lck_mtx_alloc_init(image4_lock_group, LCK_ATTR_NULL);
    if (image4_cache_lock == NULL) {
        lck_grp_free(image4_lock_group);
        image4_lock_group = NULL;
        return ENOMEM;
    }
    img4_interface_register(&image4_interface);
    amfi_interface_register(&amfi_interface);
    return image4_policy_register();
}
