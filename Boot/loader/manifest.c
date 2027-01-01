// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "manifest.h"

#include "policy.h"

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cced25519.h>
#include <corecrypto/ccsha2.h>

#include <stddef.h>

#define OFFSET_VERSION 8u
#define OFFSET_TOTAL_SIZE 12u
#define OFFSET_KEY_ID 16u
#define OFFSET_ARCHITECTURE 20u
#define OFFSET_EPOCH 24u
#define OFFSET_POLICY 32u
#define OFFSET_BUILD_ID 40u
#define OFFSET_OBJECT_COUNT 56u
#define OFFSET_LINE_LENGTH 60u

static const uint8_t magic[8] = {'B', 'O', 'O', 'T', 'M', 'N', 'F', 'T'};

static const struct {
    uint8_t tag[4];
    uint64_t limit;
    enum trust_subject subject;
} kinds[MANIFEST_OBJECTS] = {
    [MANIFEST_KERNEL] = {{'k', 'r', 'n', 'l'}, 256ull << 20, TRUST_KERNEL},
    // The largest TCHE image: 64 + 4096 * 32 + 64 bytes.
    [MANIFEST_TRUST_CACHE] = {{'t', 'r', 's', 't'}, 131200ull, TRUST_TRUST_CACHE},
    // The loader hands the RAM disk's size over in 32 bits.
    [MANIFEST_RAMDISK] = {{'r', 'd', 's', 'k'}, 0xffffffffull, TRUST_RAMDISK},
};

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t read64(const uint8_t *p)
{
    return (uint64_t)read32(p) | (uint64_t)read32(p + 4) << 32;
}

static struct trust_verdict verdict(enum trust_subject subject, enum trust_reason reason)
{
    struct trust_verdict v = {subject, reason};
    return v;
}

const char *trust_subject_text(enum trust_subject subject)
{
    static const char *const text[] = {"manifest",     "kernel", "trust-cache", "ramdisk",
                                       "command-line", "policy", "epoch"};
    return (unsigned)subject < sizeof(text) / sizeof(text[0]) ? text[subject] : "manifest";
}

const char *trust_reason_text(enum trust_reason reason)
{
    static const char *const text[] = {"ok",  "missing",     "size",   "format",
                                       "key", "signature",   "digest", "architecture",
                                       "old", "not-allowed", "store"};
    return (unsigned)reason < sizeof(text) / sizeof(text[0]) ? text[reason] : "format";
}

uint64_t manifest_object_limit(enum manifest_object object)
{
    return (unsigned)object < MANIFEST_OBJECTS ? kinds[object].limit : 0;
}

struct trust_verdict manifest_verify(const uint8_t *data, uint64_t size,
                                     const struct manifest_key *keys, uint32_t key_count,
                                     uint32_t architecture, struct boot_manifest *out)
{
    // The envelope: constants, the file's own size and the key ring.
    if (size < MANIFEST_HEADER_BYTES + MANIFEST_OBJECT_BYTES + MANIFEST_SIGNATURE_BYTES ||
        size > MANIFEST_MAX_BYTES)
        return verdict(TRUST_MANIFEST, TRUST_SIZE);
    if (cc_cmp_safe(sizeof(magic), data, magic) != 0 ||
        read32(data + OFFSET_VERSION) != MANIFEST_VERSION)
        return verdict(TRUST_MANIFEST, TRUST_FORMAT);
    if (read32(data + OFFSET_TOTAL_SIZE) != size)
        return verdict(TRUST_MANIFEST, TRUST_SIZE);
    uint32_t key_id = read32(data + OFFSET_KEY_ID);
    const uint8_t *public_key = 0;
    for (uint32_t i = 0; i < key_count; i++) {
        if (keys[i].id == key_id && keys[i].public_key != 0)
            public_key = keys[i].public_key;
    }
    if (public_key == 0)
        return verdict(TRUST_MANIFEST, TRUST_KEY);

    size_t body = (size_t)size - MANIFEST_SIGNATURE_BYTES;
    if (cced25519_verify_strict(public_key, data + body, data, body) != 0)
        return verdict(TRUST_MANIFEST, TRUST_SIGNATURE);

    // The signature holds: from here the bytes are the signer's.
    if (read32(data + OFFSET_ARCHITECTURE) != architecture)
        return verdict(TRUST_MANIFEST, TRUST_ARCHITECTURE);
    uint32_t count = read32(data + OFFSET_OBJECT_COUNT);
    uint32_t line_length = read32(data + OFFSET_LINE_LENGTH);
    if (count == 0 || count > MANIFEST_OBJECTS || line_length > MANIFEST_COMMAND_LINE_MAX ||
        MANIFEST_HEADER_BYTES + count * MANIFEST_OBJECT_BYTES + line_length != body)
        return verdict(TRUST_MANIFEST, TRUST_FORMAT);

    struct manifest_entry entries[MANIFEST_OBJECTS];
    for (uint32_t k = 0; k < MANIFEST_OBJECTS; k++)
        entries[k].present = 0;
    uint32_t next = 0; // the first kind the next entry may be
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = data + MANIFEST_HEADER_BYTES + i * MANIFEST_OBJECT_BYTES;
        uint32_t kind = next;
        while (kind < MANIFEST_OBJECTS && cc_cmp_safe(4, entry, kinds[kind].tag) != 0)
            kind++;
        if (kind == MANIFEST_OBJECTS || read32(entry + 4) != 0)
            return verdict(TRUST_MANIFEST, TRUST_FORMAT);
        uint64_t object_size = read64(entry + 8);
        if (object_size == 0 || object_size > kinds[kind].limit)
            return verdict(kinds[kind].subject, TRUST_SIZE);
        entries[kind].present = 1;
        entries[kind].size = object_size;
        for (uint32_t b = 0; b < MANIFEST_DIGEST_BYTES; b++)
            entries[kind].digest[b] = entry[16 + b];
        next = kind + 1;
    }
    if (!entries[MANIFEST_KERNEL].present)
        return verdict(TRUST_MANIFEST, TRUST_FORMAT);

    const uint8_t *line = data + MANIFEST_HEADER_BYTES + count * MANIFEST_OBJECT_BYTES;
    for (uint32_t i = 0; i < line_length; i++) {
        if (line[i] < 0x20 || line[i] > 0x7e)
            return verdict(TRUST_COMMAND_LINE, TRUST_FORMAT);
    }
    uint64_t policy = read64(data + OFFSET_POLICY);
    switch (policy_check(key_id, policy, (const char *)line, line_length)) {
    case POLICY_OK:
        break;
    case POLICY_BAD_LINE:
        return verdict(TRUST_COMMAND_LINE, TRUST_NOT_ALLOWED);
    default:
        return verdict(TRUST_POLICY, TRUST_NOT_ALLOWED);
    }

    out->key_id = key_id;
    out->architecture = architecture;
    out->epoch = read64(data + OFFSET_EPOCH);
    out->policy = policy;
    for (uint32_t i = 0; i < MANIFEST_BUILD_ID_BYTES; i++)
        out->build_id[i] = data[OFFSET_BUILD_ID + i];
    for (uint32_t k = 0; k < MANIFEST_OBJECTS; k++) {
        out->objects[k].present = entries[k].present;
        out->objects[k].size = entries[k].present ? entries[k].size : 0;
        for (uint32_t b = 0; b < MANIFEST_DIGEST_BYTES; b++)
            out->objects[k].digest[b] = entries[k].present ? entries[k].digest[b] : 0;
    }
    out->command_line_length = line_length;
    for (uint32_t i = 0; i < line_length; i++)
        out->command_line[i] = (char)line[i];
    out->command_line[line_length] = 0;
    ccdigest(ccsha384_di(), (size_t)size, data, out->hash);
    return verdict(TRUST_MANIFEST, TRUST_OK);
}

struct trust_verdict manifest_object_check(const struct boot_manifest *manifest,
                                           enum manifest_object object, const uint8_t *data,
                                           uint64_t size)
{
    if ((unsigned)object >= MANIFEST_OBJECTS)
        return verdict(TRUST_MANIFEST, TRUST_FORMAT);
    enum trust_subject subject = kinds[object].subject;
    if (!manifest->objects[object].present)
        return verdict(subject, TRUST_NOT_ALLOWED);
    if (size != manifest->objects[object].size)
        return verdict(subject, TRUST_SIZE);
    uint8_t digest[CCSHA384_OUTPUT_SIZE];
    ccdigest(ccsha384_di(), (size_t)size, data, digest);
    int differs = cc_cmp_safe(sizeof(digest), digest, manifest->objects[object].digest);
    cc_clear(sizeof(digest), digest);
    return verdict(subject, differs ? TRUST_DIGEST : TRUST_OK);
}
