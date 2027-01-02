// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_MANIFEST_H
#define LOADER_MANIFEST_H

#include <stdint.h>

/*
 * The boot manifest, \system\boot.manifest (Docs/design/BOOT-TRUST.md,
 * section 3; ADR-811). Little-endian, fixed offsets:
 *
 *    0  magic "BOOTMNFT"            8
 *    8  version (1)                 4
 *   12  total size                  4
 *   16  key id                      4
 *   20  architecture                4   a Mach-O CPU type
 *   24  epoch                       8
 *   32  policy                      8   policy.h
 *   40  build id                   16
 *   56  object count (1 to 3)       4
 *   60  command line length         4
 *   64  objects, 64 bytes each: tag 4, flags 4 (zero), size 8, SHA-384 48
 *       command line: printable ASCII, no terminator
 *       Ed25519 signature over every byte before it   64
 *
 * This code calls no firmware service and allocates nothing, so the host
 * tests run it as the loader does.
 */
#define MANIFEST_MAX_BYTES 4096u
#define MANIFEST_HEADER_BYTES 64u
#define MANIFEST_OBJECT_BYTES 64u
#define MANIFEST_SIGNATURE_BYTES 64u
#define MANIFEST_DIGEST_BYTES 48u
#define MANIFEST_BUILD_ID_BYTES 16u
#define MANIFEST_PUBLIC_KEY_BYTES 32u
#define MANIFEST_COMMAND_LINE_MAX 1023u
#define MANIFEST_VERSION 1u

#define MANIFEST_ARCH_X86_64 0x01000007u
#define MANIFEST_ARCH_ARM64 0x0100000cu
#define MANIFEST_ARCH_RISCV64 0x01000018u

// The objects a manifest can name, in the order it must name them. Each has
// one file on the boot volume; the manifest holds no path.
enum manifest_object {
    MANIFEST_KERNEL = 0,      // \system\kernelcache
    MANIFEST_TRUST_CACHE = 1, // \system\trustcache.img
    MANIFEST_RAMDISK = 2,     // \system\ramdisk.dmg
    MANIFEST_OBJECTS = 3
};

// What a refusal is about and why: "LOADER ERR trust <subject> <reason>".
enum trust_subject {
    TRUST_MANIFEST = 0,
    TRUST_KERNEL = 1,
    TRUST_TRUST_CACHE = 2,
    TRUST_RAMDISK = 3,
    TRUST_COMMAND_LINE = 4,
    TRUST_POLICY = 5,
    TRUST_EPOCH = 6
};

enum trust_reason {
    TRUST_OK = 0,
    TRUST_MISSING = 1,
    TRUST_SIZE = 2,
    TRUST_FORMAT = 3,
    TRUST_KEY = 4,
    TRUST_SIGNATURE = 5,
    TRUST_DIGEST = 6,
    TRUST_ARCHITECTURE = 7,
    TRUST_OLD = 8,
    TRUST_NOT_ALLOWED = 9,
    TRUST_STORE = 10
};

struct trust_verdict {
    enum trust_subject subject;
    enum trust_reason reason;
};

const char *trust_subject_text(enum trust_subject subject);
const char *trust_reason_text(enum trust_reason reason);

// One key the loader was built with.
struct manifest_key {
    uint32_t id;
    const uint8_t *public_key; // MANIFEST_PUBLIC_KEY_BYTES
};

struct manifest_entry {
    int present;
    uint64_t size;
    uint8_t digest[MANIFEST_DIGEST_BYTES];
};

struct boot_manifest {
    uint32_t key_id;
    uint32_t architecture;
    uint64_t epoch;
    uint64_t policy;
    uint8_t build_id[MANIFEST_BUILD_ID_BYTES];
    struct manifest_entry objects[MANIFEST_OBJECTS];
    uint32_t command_line_length;
    char command_line[MANIFEST_COMMAND_LINE_MAX + 1]; // terminated
    uint8_t hash[MANIFEST_DIGEST_BYTES];              // SHA-384 of the whole file
};

// The largest file each object may be.
uint64_t manifest_object_limit(enum manifest_object object);

/*
 * Proves the size bytes at data, the whole file as it was read, and only
 * then reads their fields into out. Before the signature holds, four fields
 * are compared with constants, the file's size and the key ring; nothing else
 * is looked at. out is filled only when the reason is TRUST_OK.
 */
struct trust_verdict manifest_verify(const uint8_t *data, uint64_t size,
                                     const struct manifest_key *keys, uint32_t key_count,
                                     uint32_t architecture, struct boot_manifest *out);

/*
 * Compares the size bytes at data, an object's whole file in memory, with
 * what the manifest says of it: the size, then the SHA-384 digest in constant
 * time. An object the manifest does not name is refused as not allowed.
 */
struct trust_verdict manifest_object_check(const struct boot_manifest *manifest,
                                           enum manifest_object object, const uint8_t *data,
                                           uint64_t size);

#endif
