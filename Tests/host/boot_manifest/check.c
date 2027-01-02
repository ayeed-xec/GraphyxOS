// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The boot manifest's verifier (Boot/loader/manifest.c, policy.c) on the
// host. The manifests are written here, byte by byte from the layout in
// Docs/design/BOOT-TRUST.md, and signed with the first test key of RFC 8032
// section 7.1; the digest vector is FIPS 180-4's "abc". Nothing here comes
// from Boot/mkmanifest: run.sh checks that tool against this verifier.
#include "epoch.h"
#include "manifest.h"
#include "policy.h"

#include <corecrypto/ccdigest.h>
#include <corecrypto/cced25519.h>
#include <corecrypto/ccsha2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// RFC 8032 section 7.1, TEST 1: the secret key and its public key.
static const uint8_t test_seed[32] = {
    0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a, 0xf4, 0x92, 0xec, 0x2c, 0xc4,
    0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
static const uint8_t test_public[32] = {
    0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe, 0xd3, 0xc9, 0x64, 0x07, 0x3a,
    0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6, 0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a};
// RFC 8032 section 7.1, TEST 2: another key, which signs what the loader
// was not built to accept.
static const uint8_t other_seed[32] = {
    0x4c, 0xcd, 0x08, 0x9b, 0x28, 0xff, 0x96, 0xda, 0x9d, 0xb6, 0xc3, 0x46, 0xec, 0x11, 0x4e, 0x0f,
    0x5b, 0x8a, 0x31, 0x9f, 0x35, 0xab, 0xa6, 0x24, 0xda, 0x8c, 0xf6, 0xed, 0x4f, 0xb8, 0xa6, 0xfb};

// FIPS 180-4, SHA-384 of "abc".
static const uint8_t abc_digest[48] = {
    0xcb, 0x00, 0x75, 0x3f, 0x45, 0xa3, 0x5e, 0x8b, 0xb5, 0xa0, 0x3d, 0x69, 0x9a, 0xc6, 0x50, 0x07,
    0x27, 0x2c, 0x32, 0xab, 0x0e, 0xde, 0xd1, 0x63, 0x1a, 0x8b, 0x60, 0x5a, 0x43, 0xff, 0x5b, 0xed,
    0x80, 0x86, 0x07, 0x2b, 0xa1, 0xe7, 0xcc, 0x23, 0x58, 0xba, 0xec, 0xa1, 0x34, 0xc8, 0x25, 0xa7};

static unsigned long checks, failures;

static void check(int ok, const char *what, unsigned long detail)
{
    checks++;
    if (!ok) {
        failures++;
        if (failures <= 20)
            printf("FAIL %s (%lu)\n", what, detail);
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

struct recipe {
    uint32_t version;
    uint32_t key_id;
    uint32_t architecture;
    uint64_t epoch;
    uint64_t policy;
    uint32_t count;
    const char *tags[4];
    uint32_t flags[4];
    uint64_t sizes[4];
    const char *line;
    const uint8_t *seed;
    const uint8_t *public_key;
};

static const struct recipe good = {
    .version = 1,
    .key_id = 2,
    .architecture = MANIFEST_ARCH_X86_64,
    .epoch = 7,
    .policy = POLICY_DEVELOPER | POLICY_KERNEL_DEBUG,
    .count = 3,
    .tags = {"krnl", "trst", "rdsk"},
    .sizes = {3, 3, 3},
    .line = "debug=0x14e serial=3 -v rd=md0",
    .seed = test_seed,
    .public_key = test_public,
};

// Writes and signs a manifest; every object's digest is that of "abc".
static size_t build(const struct recipe *r, uint8_t *out)
{
    size_t line = strlen(r->line);
    size_t body = 64 + 64 * (size_t)r->count + line;
    memset(out, 0, body + 64);
    memcpy(out, "BOOTMNFT", 8);
    put32(out + 8, r->version);
    put32(out + 12, (uint32_t)(body + 64));
    put32(out + 16, r->key_id);
    put32(out + 20, r->architecture);
    put64(out + 24, r->epoch);
    put64(out + 32, r->policy);
    for (int i = 0; i < 16; i++)
        out[40 + i] = (uint8_t)(0xa0 + i);
    put32(out + 56, r->count);
    put32(out + 60, (uint32_t)line);
    for (uint32_t i = 0; i < r->count; i++) {
        uint8_t *o = out + 64 + 64 * i;
        memcpy(o, r->tags[i], 4);
        put32(o + 4, r->flags[i]);
        put64(o + 8, r->sizes[i]);
        memcpy(o + 16, abc_digest, 48);
    }
    memcpy(out + 64 + 64 * (size_t)r->count, r->line, line);
    cced25519_sign(out + body, out, body, r->seed);
    return body + 64;
}

static const struct manifest_key ring[] = {{2, test_public}};
static const struct manifest_key production_ring[] = {{1, test_public}};

static struct trust_verdict verify(const uint8_t *data, size_t size, struct boot_manifest *m)
{
    return manifest_verify(data, size, ring, 1, MANIFEST_ARCH_X86_64, m);
}

static void expect(const struct recipe *r, enum trust_subject subject, enum trust_reason reason,
                   const char *what)
{
    uint8_t buf[MANIFEST_MAX_BYTES + 256];
    struct boot_manifest m;
    size_t size = build(r, buf);
    struct trust_verdict v = verify(buf, size, &m);
    check(v.subject == subject && v.reason == reason, what, (unsigned long)v.reason);
}

static void test_good(void)
{
    uint8_t buf[MANIFEST_MAX_BYTES];
    struct boot_manifest m;
    size_t size = build(&good, buf);
    struct trust_verdict v = verify(buf, size, &m);
    check(v.reason == TRUST_OK, "good manifest", (unsigned long)v.reason);
    check(m.key_id == 2 && m.epoch == 7 && m.architecture == MANIFEST_ARCH_X86_64, "fields", 0);
    check(m.policy == (POLICY_DEVELOPER | POLICY_KERNEL_DEBUG), "policy", 0);
    check(m.build_id[0] == 0xa0 && m.build_id[15] == 0xaf, "build id", 0);
    check(m.command_line_length == strlen(good.line) && strcmp(m.command_line, good.line) == 0,
          "command line", 0);
    for (int i = 0; i < MANIFEST_OBJECTS; i++)
        check(m.objects[i].present && m.objects[i].size == 3 &&
                  memcmp(m.objects[i].digest, abc_digest, 48) == 0,
              "object", (unsigned long)i);
    uint8_t whole[48];
    ccdigest(ccsha384_di(), size, buf, whole);
    check(memcmp(whole, m.hash, 48) == 0, "manifest hash", 0);

    // Every bit of every byte, the signature's and the digests' included.
    for (size_t i = 0; i < size; i++) {
        for (int bit = 0; bit < 8; bit++) {
            buf[i] ^= (uint8_t)(1u << bit);
            v = verify(buf, size, &m);
            check(v.reason != TRUST_OK, "flipped bit accepted",
                  (unsigned long)(i * 8 + (size_t)bit));
            buf[i] ^= (uint8_t)(1u << bit);
        }
    }
    // Every shorter length, and longer ones.
    for (size_t n = 0; n < size; n++) {
        v = verify(buf, n, &m);
        check(v.reason != TRUST_OK, "truncated accepted", (unsigned long)n);
    }
    uint8_t longer[MANIFEST_MAX_BYTES + 64];
    memcpy(longer, buf, size);
    memset(longer + size, 0, sizeof(longer) - size);
    v = verify(longer, size + 1, &m);
    check(v.reason != TRUST_OK, "one more byte accepted", 0);
    v = verify(longer, MANIFEST_MAX_BYTES + 1, &m);
    check(v.subject == TRUST_MANIFEST && v.reason == TRUST_SIZE, "too large", 0);
    v = verify(buf, size, &m);
    check(v.reason == TRUST_OK, "good again", 0);

    // The architecture and the key ring are the loader's, not the file's.
    v = manifest_verify(buf, size, ring, 1, MANIFEST_ARCH_ARM64, &m);
    check(v.subject == TRUST_MANIFEST && v.reason == TRUST_ARCHITECTURE, "other architecture", 0);
    v = manifest_verify(buf, size, production_ring, 1, MANIFEST_ARCH_X86_64, &m);
    check(v.subject == TRUST_MANIFEST && v.reason == TRUST_KEY, "key not in the ring", 0);
    v = manifest_verify(buf, size, ring, 0, MANIFEST_ARCH_X86_64, &m);
    check(v.subject == TRUST_MANIFEST && v.reason == TRUST_KEY, "empty ring", 0);
}

static void test_refusals(void)
{
    struct recipe r;

    r = good;
    r.seed = other_seed;
    expect(&r, TRUST_MANIFEST, TRUST_SIGNATURE, "signed by another key");
    r = good;
    r.version = 2;
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "version 2");
    r = good;
    r.key_id = 3;
    expect(&r, TRUST_MANIFEST, TRUST_KEY, "key id 3");
    r = good;
    r.count = 0;
    r.line = "a=0123456789 b=0123456789 c=0123456789 d=0123456789 e=0123456789 f=0123456789 g=0";
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "no object");
    r = good;
    r.count = 4;
    r.tags[3] = "rdsk";
    r.sizes[3] = 3;
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "four objects");
    r = good;
    r.count = 2;
    r.tags[0] = "trst";
    r.tags[1] = "rdsk";
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "no kernel");
    r = good;
    r.tags[1] = "rdsk";
    r.tags[2] = "trst";
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "objects out of order");
    r = good;
    r.tags[2] = "trst";
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "one object twice");
    r = good;
    r.tags[1] = "abcd";
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "unknown tag");
    r = good;
    r.flags[1] = 1;
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "object flags");
    r = good;
    r.sizes[0] = 0;
    expect(&r, TRUST_KERNEL, TRUST_SIZE, "empty kernel");
    r = good;
    r.sizes[0] = manifest_object_limit(MANIFEST_KERNEL) + 1;
    expect(&r, TRUST_KERNEL, TRUST_SIZE, "kernel above its limit");
    r = good;
    r.sizes[1] = manifest_object_limit(MANIFEST_TRUST_CACHE) + 1;
    expect(&r, TRUST_TRUST_CACHE, TRUST_SIZE, "trust cache above its limit");
    r = good;
    r.sizes[2] = 0x100000000ull;
    expect(&r, TRUST_RAMDISK, TRUST_SIZE, "RAM disk above its limit");
    r = good;
    r.line = "rd=md0\tdebug=1";
    expect(&r, TRUST_COMMAND_LINE, TRUST_FORMAT, "control character in the line");
    r = good;
    r.line = "rd=md0 caf\xc3\xa9";
    expect(&r, TRUST_COMMAND_LINE, TRUST_FORMAT, "non-ASCII in the line");

    // A kernel alone, and the longest line.
    r = good;
    r.count = 1;
    r.line = "";
    expect(&r, TRUST_MANIFEST, TRUST_OK, "kernel alone, empty line");
    static char longest[MANIFEST_COMMAND_LINE_MAX + 2];
    memset(longest, 'a', MANIFEST_COMMAND_LINE_MAX);
    r.line = longest;
    expect(&r, TRUST_MANIFEST, TRUST_OK, "longest line");
    longest[MANIFEST_COMMAND_LINE_MAX] = 'a';
    expect(&r, TRUST_MANIFEST, TRUST_FORMAT, "line one too long");
}

static void policy_case(uint32_t key, uint64_t policy, const char *line, enum policy_verdict want,
                        const char *what)
{
    check(policy_check(key, policy, line, (uint32_t)strlen(line)) == want, what, 0);
}

static void test_policy(void)
{
    const uint64_t dev = POLICY_DEVELOPER;
    policy_case(1, 0, "", POLICY_OK, "production, nothing");
    policy_case(1, 0, "-v rd=md0  cpus=4 maxmem=4096 -noprogress", POLICY_OK,
                "production, allowed");
    policy_case(1, dev, "", POLICY_BAD_WORD, "production key in developer mode");
    policy_case(1, POLICY_UNSEALED_ROOT, "", POLICY_BAD_WORD, "production key, unsealed root");
    policy_case(1, 0x100000000ull, "", POLICY_BAD_WORD, "production key, mask without its bit");
    policy_case(0, 0, "", POLICY_BAD_WORD, "key 0");
    policy_case(3, 0, "", POLICY_BAD_WORD, "key 3");
    policy_case(2, 0, "-v", POLICY_OK, "build key, no relaxation");
    policy_case(2, POLICY_KERNEL_DEBUG, "", POLICY_BAD_WORD, "a bit without developer");
    policy_case(2, dev | 0x40, "", POLICY_BAD_WORD, "reserved bit");
    policy_case(2, dev | 0x80000000ull, "", POLICY_BAD_WORD, "reserved high bit");
    policy_case(2, dev | 0x7700000000ull, "", POLICY_BAD_WORD, "mask without its bit");
    policy_case(2, dev | POLICY_INTEGRITY_MASK | 0x7700000000ull, "", POLICY_OK,
                "mask with its bit");
    policy_case(2, dev, "serial=3 keepsyms=1", POLICY_OK, "developer, free words");
    policy_case(2, dev, "serial=3 debug=0x14e", POLICY_BAD_LINE, "debug without its bit");
    policy_case(2, dev | POLICY_KERNEL_DEBUG, "debug=0x14e", POLICY_OK, "debug with its bit");
    static const char *const refused[] = {"debug=0x14e",
                                          "serial=3",
                                          "rd=disk0s1",
                                          "rd=md0x",
                                          "rd=md",
                                          "cpus=",
                                          "cpus=4x",
                                          "cpus=-1",
                                          "-vv",
                                          "-x",
                                          "-s",
                                          "maxmem=0x1",
                                          "cpus",
                                          "amfi=1",
                                          "=",
                                          "cpus=12345678901",
                                          "authenticated-root=0"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        policy_case(1, 0, refused[i], POLICY_BAD_LINE, refused[i]);
        policy_case(2, 0, refused[i], POLICY_BAD_LINE, refused[i]);
    }
    policy_case(1, 0, "-v debug=1", POLICY_BAD_LINE, "a refused word after an allowed one");

    // The verifier applies the same rules.
    struct recipe r = good;
    r.policy = POLICY_DEVELOPER;
    expect(&r, TRUST_COMMAND_LINE, TRUST_NOT_ALLOWED, "manifest: debug without its bit");
    r = good;
    r.policy = POLICY_KERNEL_DEBUG;
    expect(&r, TRUST_POLICY, TRUST_NOT_ALLOWED, "manifest: a bit without developer");
    r = good;
    r.policy = 0;
    r.line = "-v rd=md0";
    expect(&r, TRUST_MANIFEST, TRUST_OK, "manifest: build key, strict");
    r.line = "-v serial=3";
    expect(&r, TRUST_COMMAND_LINE, TRUST_NOT_ALLOWED, "manifest: strict, a free word");

    uint8_t buf[MANIFEST_MAX_BYTES];
    struct boot_manifest m;
    r = good;
    r.key_id = 1;
    size_t size = build(&r, buf);
    struct trust_verdict v =
        manifest_verify(buf, size, production_ring, 1, MANIFEST_ARCH_X86_64, &m);
    check(v.subject == TRUST_POLICY && v.reason == TRUST_NOT_ALLOWED,
          "manifest: production key in developer mode", (unsigned long)v.reason);
    r.policy = 0;
    r.line = "rd=md0";
    size = build(&r, buf);
    v = manifest_verify(buf, size, production_ring, 1, MANIFEST_ARCH_X86_64, &m);
    check(v.reason == TRUST_OK, "manifest: production key, strict", (unsigned long)v.reason);
}

static void epoch_case(uint32_t key, uint64_t epoch, uint64_t loader_floor, enum epoch_store state,
                       uint64_t stored, enum epoch_verdict want, uint64_t want_floor,
                       const char *what)
{
    uint64_t floor = 0xdeadbeefull;
    enum epoch_verdict got = epoch_decide(key, epoch, loader_floor, state, stored, &floor);
    check(got == want && (want == EPOCH_NO_STORE || floor == want_floor), what, 0);
}

static void test_epoch(void)
{
    const enum epoch_store none = EPOCH_STORE_ABSENT;
    const enum epoch_store value = EPOCH_STORE_VALUE;
    const enum epoch_store broken = EPOCH_STORE_UNREADABLE;

    epoch_case(1, 0, 0, none, 0, EPOCH_ACCEPT_AND_STORE, 0, "production, first boot stores");
    epoch_case(1, 5, 0, none, 99, EPOCH_ACCEPT_AND_STORE, 0, "an absent store has no value");
    epoch_case(1, 5, 5, value, 5, EPOCH_ACCEPT, 5, "production, equal epoch stores nothing");
    epoch_case(1, 6, 5, value, 5, EPOCH_ACCEPT_AND_STORE, 5, "production, a higher epoch stores");
    epoch_case(1, 6, 2, value, 9, EPOCH_OLD, 9, "production, below the stored epoch");
    epoch_case(1, 6, 9, value, 2, EPOCH_OLD, 9, "production, below the loader's floor");
    epoch_case(1, 8, 9, none, 0, EPOCH_OLD, 9, "production, reset store, below the floor");
    epoch_case(1, 9, 0, broken, 0, EPOCH_NO_STORE, 0, "production, store cannot be read");
    epoch_case(1, UINT64_MAX, 0, broken, 0, EPOCH_NO_STORE, 0,
               "production, no epoch stands in for the store");
    epoch_case(1, 9, 9, (enum epoch_store)7, 0, EPOCH_NO_STORE, 0,
               "an unknown state is unreadable");
    epoch_case(2, 0, 0, none, 0, EPOCH_ACCEPT, 0, "build key, first boot stores nothing");
    epoch_case(2, 9, 0, value, 5, EPOCH_ACCEPT, 5, "build key, a higher epoch stores nothing");
    epoch_case(2, UINT64_MAX, 0, value, 5, EPOCH_ACCEPT, 5, "build key never raises the store");
    epoch_case(2, 4, 0, value, 5, EPOCH_OLD, 5, "build key, below the stored epoch");
    epoch_case(2, 4, 5, none, 0, EPOCH_OLD, 5, "build key, below the loader's floor");
    epoch_case(2, 4, 4, broken, 77, EPOCH_ACCEPT, 4, "build key, unreadable store is left out");
    epoch_case(2, 3, 4, broken, 0, EPOCH_OLD, 4, "build key, unreadable store, floor holds");
    epoch_case(1, UINT64_MAX, UINT64_MAX, value, UINT64_MAX, EPOCH_ACCEPT, UINT64_MAX,
               "the largest epoch is an epoch");
    for (uint32_t key = 0; key < 6; key++) {
        if (key == 1)
            continue;
        uint64_t floor = 0;
        check(epoch_decide(key, 100, 0, value, 1, &floor) == EPOCH_ACCEPT, "only key 1 stores", 0);
    }
}

static void test_objects(void)
{
    uint8_t buf[MANIFEST_MAX_BYTES];
    struct boot_manifest m;
    struct recipe r = good;
    r.count = 2; // no RAM disk
    size_t size = build(&r, buf);
    struct trust_verdict v = verify(buf, size, &m);
    check(v.reason == TRUST_OK, "two objects", 0);

    uint8_t abc[4] = {'a', 'b', 'c', 'd'};
    v = manifest_object_check(&m, MANIFEST_KERNEL, abc, 3);
    check(v.reason == TRUST_OK, "kernel digest", (unsigned long)v.reason);
    v = manifest_object_check(&m, MANIFEST_TRUST_CACHE, abc, 3);
    check(v.reason == TRUST_OK, "trust cache digest", (unsigned long)v.reason);
    v = manifest_object_check(&m, MANIFEST_KERNEL, abc, 2);
    check(v.subject == TRUST_KERNEL && v.reason == TRUST_SIZE, "kernel shorter", 0);
    v = manifest_object_check(&m, MANIFEST_KERNEL, abc, 4);
    check(v.subject == TRUST_KERNEL && v.reason == TRUST_SIZE, "kernel longer", 0);
    v = manifest_object_check(&m, MANIFEST_RAMDISK, abc, 3);
    check(v.subject == TRUST_RAMDISK && v.reason == TRUST_NOT_ALLOWED, "object not named", 0);
    for (int i = 0; i < 3; i++) {
        for (int bit = 0; bit < 8; bit++) {
            abc[i] ^= (uint8_t)(1u << bit);
            v = manifest_object_check(&m, MANIFEST_TRUST_CACHE, abc, 3);
            check(v.subject == TRUST_TRUST_CACHE && v.reason == TRUST_DIGEST, "altered object",
                  (unsigned long)(i * 8 + bit));
            abc[i] ^= (uint8_t)(1u << bit);
        }
    }
    // Every bit of the digest the manifest holds.
    for (int i = 0; i < 48; i++) {
        for (int bit = 0; bit < 8; bit++) {
            m.objects[0].digest[i] ^= (uint8_t)(1u << bit);
            v = manifest_object_check(&m, MANIFEST_KERNEL, abc, 3);
            check(v.reason == TRUST_DIGEST, "altered digest", (unsigned long)(i * 8 + bit));
            m.objects[0].digest[i] ^= (uint8_t)(1u << bit);
        }
    }
    check(strcmp(trust_subject_text(TRUST_TRUST_CACHE), "trust-cache") == 0 &&
              strcmp(trust_reason_text(TRUST_NOT_ALLOWED), "not-allowed") == 0 &&
              strcmp(trust_subject_text(TRUST_EPOCH), "epoch") == 0 &&
              strcmp(trust_reason_text(TRUST_STORE), "store") == 0,
          "message words", 0);
}

// With a file: a manifest from Boot/mkmanifest, and the objects it names.
// usage: check <manifest> <public key file> <arch> <kernel> [<trust cache>|- [<ramdisk>]]
static uint8_t *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        printf("cannot open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc((size_t)n + 1);
    if (p == NULL || fread(p, 1, (size_t)n, f) != (size_t)n)
        exit(2);
    fclose(f);
    *size = (size_t)n;
    return p;
}

static int check_files(int argc, char **argv)
{
    size_t size, key_size;
    uint8_t *data = slurp(argv[1], &size);
    uint8_t *key = slurp(argv[2], &key_size);
    if (key_size != 32)
        exit(2);
    uint32_t arch = strcmp(argv[3], "arm64") == 0     ? MANIFEST_ARCH_ARM64
                    : strcmp(argv[3], "riscv64") == 0 ? MANIFEST_ARCH_RISCV64
                                                      : MANIFEST_ARCH_X86_64;
    const struct manifest_key keys[] = {{1, key}, {2, key}};
    struct boot_manifest m;
    struct trust_verdict v = manifest_verify(data, size, keys, 2, arch, &m);
    for (int i = 4; i < argc && v.reason == TRUST_OK; i++) {
        if (strcmp(argv[i], "-") == 0)
            continue;
        size_t n;
        uint8_t *object = slurp(argv[i], &n);
        v = manifest_object_check(&m, (enum manifest_object)(i - 4), object, n);
        free(object);
    }
    if (v.reason != TRUST_OK)
        printf("refused %s %s\n", trust_subject_text(v.subject), trust_reason_text(v.reason));
    else
        printf("accepted key=%u epoch=%llu policy=0x%llx line=%s\n", m.key_id,
               (unsigned long long)m.epoch, (unsigned long long)m.policy, m.command_line);
    free(data);
    free(key);
    return v.reason != TRUST_OK;
}

int main(int argc, char **argv)
{
    if (argc >= 5)
        return check_files(argc, argv);
    test_good();
    test_refusals();
    test_policy();
    test_epoch();
    test_objects();
    printf("boot_manifest: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
