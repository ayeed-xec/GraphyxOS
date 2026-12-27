// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// GRAPHYX trust cache parser and signature check (trustcache.h). Shared by
// the Image4 kext and its host test suite.

#include "../include/trustcache.h"
#include "../include/ed25519.h"

const uint8_t tc_production_public_key[32] = {TC_PRODUCTION_PUBLIC_KEY};

static uint32_t load32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

const char *tc_result_name(tc_result_t result)
{
    switch (result) {
    case TC_OK:
        return "ok";
    case TC_ERR_TOO_SHORT:
        return "too short";
    case TC_ERR_MAGIC:
        return "bad magic";
    case TC_ERR_VERSION:
        return "unsupported version";
    case TC_ERR_LAYOUT:
        return "bad layout";
    case TC_ERR_KEY_ID:
        return "unknown key id";
    case TC_ERR_TRUNCATED:
        return "truncated image";
    case TC_ERR_TRAILING:
        return "trailing bytes";
    case TC_ERR_ENTRY:
        return "invalid entry";
    case TC_ERR_SIGNATURE:
        return "bad signature";
    }
    return "unknown";
}

static bool entry_valid(const uint8_t *entry)
{
    bool nonzero = false;

    for (unsigned i = 0; i < TC_HASH_SIZE; i++) {
        if (entry[i] != 0) {
            nonzero = true;
        }
    }
    if (!nonzero) {
        return false;
    }
    if (entry[20] != TC_HASH_SHA1 && entry[20] != TC_HASH_SHA256) {
        return false;
    }
    if ((entry[21] & ~TC_FLAG_PLATFORM) != 0) {
        return false;
    }
    if (entry[22] != 0) {
        return false;
    }
    for (unsigned i = 23; i < TC_ENTRY_SIZE; i++) {
        if (entry[i] != 0) {
            return false;
        }
    }
    return true;
}

tc_result_t tc_validate(const uint8_t *data, size_t length, const uint8_t public_key[32],
                        uint32_t expected_key_id, tc_validated_t *out)
{
    uint32_t version, header_size, entry_count, entry_size, flags, key_id;
    size_t signed_length, total;
    static const char magic[4] = {'T', 'C', 'H', 'E'};

    if (data == NULL || out == NULL) {
        return TC_ERR_TOO_SHORT;
    }
    if (length < TC_HEADER_SIZE + TC_SIGNATURE_SIZE) {
        return TC_ERR_TOO_SHORT;
    }
    for (unsigned i = 0; i < 4; i++) {
        if (data[i] != (uint8_t)magic[i]) {
            return TC_ERR_MAGIC;
        }
    }
    version = load32_le(data + 4);
    if (version != TC_VERSION) {
        return TC_ERR_VERSION;
    }
    header_size = load32_le(data + 8);
    entry_count = load32_le(data + 12);
    entry_size = load32_le(data + 16);
    flags = load32_le(data + 20);
    key_id = load32_le(data + 24);

    if (header_size != TC_HEADER_SIZE || entry_size != TC_ENTRY_SIZE || flags != 0) {
        return TC_ERR_LAYOUT;
    }
    if (key_id != expected_key_id) {
        return TC_ERR_KEY_ID;
    }
    if (entry_count > TC_MAX_ENTRIES) {
        return TC_ERR_LAYOUT;
    }
    for (unsigned i = 44; i < TC_HEADER_SIZE; i++) {
        if (data[i] != 0) {
            return TC_ERR_LAYOUT;
        }
    }

    total = TC_HEADER_SIZE + (size_t)entry_count * TC_ENTRY_SIZE + TC_SIGNATURE_SIZE;
    if (length < total) {
        return TC_ERR_TRUNCATED;
    }
    if (length > total) {
        return TC_ERR_TRAILING;
    }

    for (uint32_t i = 0; i < entry_count; i++) {
        const uint8_t *entry = data + TC_HEADER_SIZE + (size_t)i * TC_ENTRY_SIZE;
        if (!entry_valid(entry)) {
            return TC_ERR_ENTRY;
        }
    }

    signed_length = total - TC_SIGNATURE_SIZE;
    if (!ed25519_verify(data + signed_length, data, signed_length, public_key)) {
        return TC_ERR_SIGNATURE;
    }

    out->data = data;
    out->length = length;
    out->entry_count = entry_count;
    for (unsigned i = 0; i < TC_UUID_SIZE; i++) {
        out->uuid[i] = data[28 + i];
    }
    return TC_OK;
}

tc_result_t tc_validate_keys(const uint8_t *data, size_t length, const tc_key_t *keys,
                             size_t key_count, tc_validated_t *out)
{
    tc_result_t result = TC_ERR_KEY_ID;

    if (keys == NULL) {
        return TC_ERR_KEY_ID;
    }
    for (size_t i = 0; i < key_count; i++) {
        result = tc_validate(data, length, keys[i].public_key, keys[i].key_id, out);
        if (result != TC_ERR_KEY_ID) {
            return result;
        }
    }
    return result;
}

bool tc_entry_contains(const tc_validated_t *tc, const uint8_t cdhash[TC_HASH_SIZE],
                       uint8_t *hash_type, uint8_t *flags)
{
    for (uint32_t i = 0; i < tc->entry_count; i++) {
        const uint8_t *entry = tc->data + TC_HEADER_SIZE + (size_t)i * TC_ENTRY_SIZE;
        bool match = true;
        for (unsigned j = 0; j < TC_HASH_SIZE; j++) {
            if (entry[j] != cdhash[j]) {
                match = false;
                break;
            }
        }
        if (match) {
            if (hash_type != NULL) {
                *hash_type = entry[20];
            }
            if (flags != NULL) {
                *flags = entry[21];
            }
            return true;
        }
    }
    return false;
}

const uint8_t *tc_entry_find(const tc_validated_t *tc, const uint8_t cdhash[TC_HASH_SIZE])
{
    for (uint32_t i = 0; i < tc->entry_count; i++) {
        const uint8_t *entry = tc->data + TC_HEADER_SIZE + (size_t)i * TC_ENTRY_SIZE;
        bool match = true;
        for (unsigned j = 0; j < TC_HASH_SIZE; j++) {
            if (entry[j] != cdhash[j]) {
                match = false;
                break;
            }
        }
        if (match) {
            return entry;
        }
    }
    return NULL;
}
