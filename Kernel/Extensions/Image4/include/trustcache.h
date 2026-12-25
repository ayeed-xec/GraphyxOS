/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#ifndef TRUSTCACHE_H
#define TRUSTCACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * GRAPHYX trust cache, version 1 (little-endian on disk):
 *
 *   header (64 bytes)
 *   entries[entry_count] (32 bytes each)
 *   Ed25519 signature (64 bytes) over header + entries
 *
 * The signature is checked against a pinned public key and the header's key id.
 * Nothing here parses Apple's Image4 manifest format.
 */
#define TC_VERSION 1u
#define TC_HEADER_SIZE 64u
#define TC_ENTRY_SIZE 32u
#define TC_SIGNATURE_SIZE 64u
#define TC_HASH_SIZE 20u
#define TC_UUID_SIZE 16u
#define TC_MAX_ENTRIES 4096u
#define TC_MAX_BYTES (TC_HEADER_SIZE + TC_MAX_ENTRIES * TC_ENTRY_SIZE + TC_SIGNATURE_SIZE)
/* Key id 1: the production key, whose private half is kept off the tree. */
#define TC_KEY_ID 1u
/*
 * Key id 2: a key Tools/tcsign generates for one build. Its public half is
 * compiled into that build's kext (TC_BUILD_PUBLIC_KEY) and its private half
 * is never written, so only caches signed by that build are accepted.
 */
#define TC_BUILD_KEY_ID 2u

/* Entry hash types use the code signing blob values. */
#define TC_HASH_SHA1 1u
#define TC_HASH_SHA256 2u

/* The only entry flag defined in version 1: a platform binary. */
#define TC_FLAG_PLATFORM 0x01u

typedef enum {
    TC_OK = 0,
    TC_ERR_TOO_SHORT,
    TC_ERR_MAGIC,
    TC_ERR_VERSION,
    TC_ERR_LAYOUT,
    TC_ERR_KEY_ID,
    TC_ERR_TRUNCATED,
    TC_ERR_TRAILING,
    TC_ERR_ENTRY,
    TC_ERR_SIGNATURE,
} tc_result_t;

typedef struct {
    const uint8_t *data;
    size_t length;
    uint32_t entry_count;
    uint8_t uuid[TC_UUID_SIZE];
} tc_validated_t;

/* The production public key, pinned; tc_production_public_key holds it. */
#define TC_PRODUCTION_PUBLIC_KEY                                                                   \
    {                                                                                              \
        0x45, 0x74, 0x99, 0x25, 0x0a, 0x0b, 0xff, 0xac, 0x8c, 0x97, 0x4d, 0x83, 0x22, 0x4a, 0xbf,  \
            0x1f, 0x97, 0x3b, 0x28, 0x9d, 0x9c, 0x00, 0x5f, 0x50, 0x4b, 0xbf, 0xad, 0x98, 0x31,    \
            0x02, 0xb4, 0x43                                                                       \
    }

extern const uint8_t tc_production_public_key[32];

/* A key the validator accepts: the key id an image names and its public key. */
typedef struct {
    uint32_t key_id;
    uint8_t public_key[32];
} tc_key_t;

const char *tc_result_name(tc_result_t result);

/*
 * Validates a trust cache image in place. On TC_OK, out describes it and the
 * entries can be read with tc_entry_contains. Any unsigned, wrongly signed,
 * wrongly keyed or malformed image is refused.
 */
tc_result_t tc_validate(const uint8_t *data, size_t length, const uint8_t public_key[32],
                        uint32_t expected_key_id, tc_validated_t *out);

/*
 * Validates against a key ring: the key whose id the image names is used, and
 * an image naming an id the ring lacks is refused with TC_ERR_KEY_ID.
 */
tc_result_t tc_validate_keys(const uint8_t *data, size_t length, const tc_key_t *keys,
                             size_t key_count, tc_validated_t *out);

const uint8_t *tc_entry_find(const tc_validated_t *tc, const uint8_t cdhash[TC_HASH_SIZE]);
bool tc_entry_contains(const tc_validated_t *tc, const uint8_t cdhash[TC_HASH_SIZE],
                       uint8_t *hash_type, uint8_t *flags);

#ifdef __cplusplus
}
#endif

#endif /* TRUSTCACHE_H */
