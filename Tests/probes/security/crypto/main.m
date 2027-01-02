// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <CommonCrypto/CommonCrypto.h>
#include <dlfcn.h>

#include "../keys/vectors.h"
#include "../security.h"
#include "vectors.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wunused-const-variable"

static id create(NSData *data, CFStringRef type, CFStringRef class, NSError **error)
{
    NSDictionary *const attributes = @{
        (__bridge NSString *)kSecAttrIsPermanent : @NO,
        (__bridge NSString *)kSecAttrKeyType : (__bridge NSString *)type,
        (__bridge NSString *)kSecAttrKeyClass : (__bridge NSString *)class,
    };
    CFErrorRef cf_error = NULL;
    SecKeyRef key = SecKeyCreateWithData((__bridge CFDataRef)data,
                                         (__bridge CFDictionaryRef)attributes, &cf_error);
    *error = take_error(cf_error);
    return CFBridgingRelease(key);
}

static id private_key(NSData *data, CFStringRef type)
{
    NSError *error = nil;
    id const key = create(data, type, kSecAttrKeyClassPrivate, &error);
    if (key == nil) {
        probe_note("setup", "%s", text(error_text(error)));
        exit(1);
    }
    return key;
}

static id public_of(id key)
{
    return CFBridgingRelease(SecKeyCopyPublicKey((__bridge SecKeyRef)key));
}

static NSData *sign(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *const result = take_data(SecKeyCreateSignature((__bridge SecKeyRef)key, algorithm,
                                                           (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

static BOOL verify(id key, SecKeyAlgorithm algorithm, NSData *data, NSData *signature)
{
    CFErrorRef cf_error = NULL;
    BOOL const result =
        SecKeyVerifySignature((__bridge SecKeyRef)key, algorithm, (__bridge CFDataRef)data,
                              (__bridge CFDataRef)signature, &cf_error);
    (void)take_error(cf_error);
    return result;
}

static NSData *key_encrypt(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *const result = take_data(SecKeyCreateEncryptedData(
        (__bridge SecKeyRef)key, algorithm, (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

static NSData *decrypt(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *const result = take_data(SecKeyCreateDecryptedData(
        (__bridge SecKeyRef)key, algorithm, (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

// The padded block that a signature holds: PKCS #1 v1.5 is the same each time, so
// it answers whether a digest of another length is put in as it is.
static void probe_digest_lengths(void)
{
    id const key = private_key(VECTOR(rsa_2048_private), kSecAttrKeyTypeRSA);
    id const public = public_of(key);
    struct {
        const char *name;
        SecKeyAlgorithm algorithm;
        size_t digest;
    } const algorithms[] = {
        {"pkcs1-sha1", kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA1, 20},
        {"pkcs1-sha256", kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA256, 32},
        {"pkcs1-sha512", kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA512, 64},
        {"pss-sha1", kSecKeyAlgorithmRSASignatureDigestPSSSHA1, 20},
        {"pss-sha256", kSecKeyAlgorithmRSASignatureDigestPSSSHA256, 32},
        {"pss-sha512", kSecKeyAlgorithmRSASignatureDigestPSSSHA512, 64},
    };
    for (size_t a = 0; a < sizeof(algorithms) / sizeof(algorithms[0]); a++) {
        size_t const lengths[] = {0, 1, algorithms[a].digest - 1, algorithms[a].digest,
                                  algorithms[a].digest + 1};
        for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            unsigned char bytes[65];
            for (size_t j = 0; j < sizeof(bytes); j++)
                bytes[j] = (unsigned char)(0x40 + j);
            NSData *const digest = [NSData dataWithBytes:bytes length:lengths[i]];
            NSError *error = nil;
            NSError *open_error = nil;
            NSData *const signature = sign(key, algorithms[a].algorithm, digest, &error);
            // The public operation alone opens a signature.
            NSData *const block =
                signature == nil
                    ? nil
                    : key_encrypt(public, kSecKeyAlgorithmRSAEncryptionRaw, signature, &open_error);
            probe_note(
                "digest-length", "algorithm=%s length=%zu verifies=%d block=%s %s",
                algorithms[a].name, lengths[i],
                signature == nil ? -1 : verify(public, algorithms[a].algorithm, digest, signature),
                block == nil ? "null" : text(hex(block)), text(error_text(error)));
        }
    }
}

// A PKCS #1 v1.5 ciphertext that holds no message: an error, or a message that was
// made up, and then always the same one for the same bytes or not.
static void probe_implicit_rejection(void)
{
    id const key = private_key(VECTOR(rsa_2048_private), kSecAttrKeyTypeRSA);
    for (int i = 0; i < 8; i++) {
        unsigned char bytes[sizeof(cipher_pkcs1)];
        NSError *error = nil;
        NSError *again_error = nil;
        memcpy(bytes, cipher_pkcs1, sizeof(bytes));
        bytes[sizeof(bytes) - 1] ^= (unsigned char)i;
        NSData *const cipher = [NSData dataWithBytes:bytes length:sizeof(bytes)];
        NSData *const plain = decrypt(key, kSecKeyAlgorithmRSAEncryptionPKCS1, cipher, &error);
        NSData *const again =
            decrypt(key, kSecKeyAlgorithmRSAEncryptionPKCS1, cipher, &again_error);
        probe_note("rejection", "case=last-byte-xor-%d value=%s same-again=%d %s", i,
                   plain == nil
                       ? "null"
                       : text([NSString
                             stringWithFormat:@"%lu:%@", (unsigned long)plain.length, hex(plain)]),
                   plain == again || [plain isEqual:again], text(error_text(error)));
    }
}

typedef CFDataRef (*wrap_function)(SecKeyRef, int, CFDataRef, CFDictionaryRef, CFDictionaryRef *,
                                   CFErrorRef *);

static NSString *constant(const char *name)
{
    CFStringRef const *const value = (CFStringRef const *)dlsym(RTLD_DEFAULT, name);
    return value == NULL ? nil : (__bridge NSString *)*value;
}

// OpenPGP session keys. The keys are test vectors, so what is wrapped can be opened
// elsewhere and shows the padding.
static void probe_session_keys(void)
{
    wrap_function const wrap = (wrap_function)dlsym(RTLD_DEFAULT, "_SecKeyCopyWrapKey");
    wrap_function const unwrap = (wrap_function)dlsym(RTLD_DEFAULT, "_SecKeyCopyUnwrapKey");
    NSString *const symmetric = constant("_kSecKeyWrapPGPSymAlg");
    NSString *const fingerprint = constant("_kSecKeyWrapPGPFingerprint");
    NSString *const algorithm = constant("_kSecKeyWrapPGPWrapAlg");
    NSString *const names[] = {constant("_kSecKeyWrapRFC6637WrapDigestSHA256KekAES128"),
                               constant("_kSecKeyWrapRFC6637WrapDigestSHA512KekAES256")};
    BOOL const all = wrap != NULL && unwrap != NULL && symmetric != nil && fingerprint != nil &&
                     algorithm != nil && names[0] != nil && names[1] != nil;
    probe_note("pgp-names", "wrap=%d unwrap=%d constants=%d", wrap != NULL, unwrap != NULL, all);
    if (!all)
        return;
    id const all_keys[] = {private_key(VECTOR(ec_256_private), kSecAttrKeyTypeECSECPrimeRandom),
                           private_key(VECTOR(ec_521_private), kSecAttrKeyTypeECSECPrimeRandom)};
    size_t const lengths[] = {0, 1, 5, 16, 21, 24, 29, 32, 37, 236, 237};
    unsigned char session[256];
    for (size_t i = 0; i < sizeof(session); i++)
        session[i] = (unsigned char)i;
    for (int k = 0; k < 2; k++) {
        for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            NSDictionary *const parameters = @{
                symmetric : @9,
                fingerprint : [@"a probe fingerprint!" dataUsingEncoding:NSASCIIStringEncoding],
                algorithm : names[k],
            };
            CFErrorRef cf_error = NULL;
            NSData *const plain = [NSData dataWithBytes:session length:lengths[i]];
            NSData *const wrapped = take_data(
                wrap((__bridge SecKeyRef)public_of(all_keys[k]), 1, (__bridge CFDataRef)plain,
                     (__bridge CFDictionaryRef)parameters, NULL, &cf_error));
            NSError *const error = take_error(cf_error);
            NSData *back = nil;
            if (wrapped != nil) {
                cf_error = NULL;
                back = take_data(unwrap((__bridge SecKeyRef)all_keys[k], 1,
                                        (__bridge CFDataRef)wrapped,
                                        (__bridge CFDictionaryRef)parameters, NULL, &cf_error));
                (void)take_error(cf_error);
            }
            probe_note("pgp-wrap", "curve=%s length=%zu back=%d value=%s %s",
                       k == 0 ? "p256" : "p521", lengths[i], [back isEqualToData:plain],
                       wrapped == nil ? "null" : text(hex(wrapped)), text(error_text(error)));
        }
    }
}

typedef SecKeyRef (*make_function)(CFAllocatorRef, const uint8_t *, CFIndex, uint32_t);

// Files of SEC 1: ec_256_sec1 of the keys probe, taken apart and changed. Its parts
// are 30 77, 02 01 01, 04 20 <32>, a0 0a <10>, a1 44 03 42 00 <65>.
static void probe_sec1(void)
{
    make_function const make = (make_function)dlsym(RTLD_DEFAULT, "SecKeyCreateECPrivateKey");
    probe_note("sec1-names", "function=%d size=%zu", make != NULL, sizeof(ec_256_sec1));
    if (make == NULL)
        return;
    must(sizeof(ec_256_sec1) == 121 && ec_256_sec1[1] == 0x77 && ec_256_sec1[39] == 0xa0 &&
             ec_256_sec1[51] == 0xa1,
         "the parts of ec_256_sec1");
    static const char *const cases[] = {
        "whole",       "no-point",  "no-curve",     "neither",   "byte-after",
        "other-point", "point-off", "version-2",    "zero",      "above-order",
        "other-curve", "length-81", "short-number", "truncated", "compressed-form",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const char *const name = cases[i];
        NSMutableData *const file = [VECTOR(ec_256_sec1) mutableCopy];
        unsigned char *bytes = file.mutableBytes;
        if (strcmp(name, "no-point") == 0) {
            file.length = 51;
            bytes[1] = 49;
        }
        else if (strcmp(name, "no-curve") == 0) {
            bytes[1] = 0x77 - 12;
            [file replaceBytesInRange:NSMakeRange(39, 12) withBytes:NULL length:0];
        }
        else if (strcmp(name, "neither") == 0) {
            file.length = 39;
            bytes[1] = 37;
        }
        else if (strcmp(name, "byte-after") == 0)
            [file increaseLengthBy:1];
        else if (strcmp(name, "other-point") == 0) {
            // The peer's point: x and y stand in the X9.63 form behind the 04.
            memcpy(bytes + 57, peer_256_private + 1, 64);
        }
        else if (strcmp(name, "point-off") == 0)
            bytes[120] ^= 1;
        else if (strcmp(name, "version-2") == 0)
            bytes[4] = 2;
        else if (strcmp(name, "zero") == 0)
            memset(bytes + 7, 0, 32);
        else if (strcmp(name, "above-order") == 0)
            memset(bytes + 7, 0xff, 32);
        else if (strcmp(name, "other-curve") == 0)
            bytes[50] ^= 1;
        else if (strcmp(name, "length-81") == 0) {
            unsigned char const form = 0x81;
            [file replaceBytesInRange:NSMakeRange(1, 0) withBytes:&form length:1];
        }
        else if (strcmp(name, "short-number") == 0) {
            bytes[1] = 0x76;
            bytes[6] = 31;
            [file replaceBytesInRange:NSMakeRange(7, 1) withBytes:NULL length:0];
        }
        else if (strcmp(name, "truncated") == 0)
            file.length = 120;
        else if (strcmp(name, "compressed-form") == 0) {
            file.length = 121 - 32;
            bytes[1] = 0x77 - 32;
            bytes[52] = 0x24;
            bytes[54] = 0x22;
            bytes[56] = 2 + (ec_256_sec1[120] & 1);
        }
        in_child("sec1", name, ^{
          id const key =
              CFBridgingRelease(make(kCFAllocatorDefault, file.bytes, (CFIndex)file.length, 1));
          if (key == nil)
              return @"made=0";
          CFErrorRef cf_error = NULL;
          NSData *const data =
              take_data(SecKeyCopyExternalRepresentation((__bridge SecKeyRef)key, &cf_error));
          return
              [NSString stringWithFormat:@"made=1 value=%@ %@", data == nil ? @"null" : hex(data),
                                         error_text(take_error(cf_error))];
        });
    }
}

// Long keys: whether they are taken, and what they sign.
static void probe_long_keys(void)
{
    struct {
        const char *name;
        NSData *data;
    } const long_keys[] = {{"rsa-4097", VECTOR(rsa_4097_private)},
                           {"rsa-8192", VECTOR(rsa_8192_private)}};
    NSData *const message = [@"graphyx probe message" dataUsingEncoding:NSASCIIStringEncoding];
    for (size_t i = 0; i < sizeof(long_keys) / sizeof(long_keys[0]); i++) {
        NSError *error = nil;
        id const key =
            create(long_keys[i].data, kSecAttrKeyTypeRSA, kSecAttrKeyClassPrivate, &error);
        probe_note("long-key", "case=%s made=%d block-size=%ld %s", long_keys[i].name, key != nil,
                   key == nil ? -1L : (long)SecKeyGetBlockSize((__bridge SecKeyRef)key),
                   text(error_text(error)));
        if (key == nil)
            continue;
        SecKeyAlgorithm const algorithm = kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA512;
        NSData *const signature = sign(key, algorithm, message, &error);
        probe_note("long-sign", "case=%s verifies=%d value=%s %s", long_keys[i].name,
                   signature == nil ? -1 : verify(public_of(key), algorithm, message, signature),
                   text(bytes_text(signature)), text(error_text(error)));
    }
    int const sizes[] = {4096, 4097, 6144, 8192, 8208};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        int const bits = sizes[i];
        char name[32];
        snprintf(name, sizeof(name), "rsa-%d", bits);
        in_child("long-random", name, ^{
          NSDictionary *const attributes = @{
              (__bridge NSString *)kSecAttrKeyType : (__bridge NSString *)kSecAttrKeyTypeRSA,
              (__bridge NSString *)kSecAttrKeySizeInBits : @(bits),
              (__bridge NSString *)kSecUseDataProtectionKeychain : @YES,
              (__bridge NSString *)kSecAttrIsPermanent : @NO,
          };
          CFErrorRef cf_error = NULL;
          alarm(120);
          id const key = CFBridgingRelease(
              SecKeyCreateRandomKey((__bridge CFDictionaryRef)attributes, &cf_error));
          return [NSString
              stringWithFormat:@"made=%d block-size=%ld %@", key != nil,
                               key == nil ? -1L : (long)SecKeyGetBlockSize((__bridge SecKeyRef)key),
                               error_text(take_error(cf_error))];
        });
    }
}

// CommonCrypto's GCM calls are not in the SDK's headers.
typedef CCCryptorStatus (*gcm_data_function)(CCCryptorRef, const void *, size_t);
typedef CCCryptorStatus (*gcm_text_function)(CCCryptorRef, const void *, size_t, void *);
typedef CCCryptorStatus (*gcm_final_function)(CCCryptorRef, void *, size_t *);

static CCCryptorRef gcm_cryptor(CCOperation operation)
{
    static const unsigned char key[16] = "a probe's key 16";
    CCMode const mode_gcm = 11;
    CCCryptorRef cryptor = NULL;
    CCCryptorStatus const status =
        CCCryptorCreateWithMode(operation, mode_gcm, kCCAlgorithmAES, ccNoPadding, NULL, key,
                                sizeof(key), NULL, 0, 0, 0, &cryptor);
    if (status != kCCSuccess) {
        probe_note("setup", "gcm status=%d", status);
        exit(1);
    }
    return cryptor;
}

// The old call for the tag: which lengths it refuses, and what it writes then.
static void probe_gcm_calls(void)
{
    gcm_data_function const set_iv = (gcm_data_function)dlsym(RTLD_DEFAULT, "CCCryptorGCMSetIV");
    gcm_data_function const add_aad = (gcm_data_function)dlsym(RTLD_DEFAULT, "CCCryptorGCMAddAAD");
    gcm_text_function const encrypt_text =
        (gcm_text_function)dlsym(RTLD_DEFAULT, "CCCryptorGCMEncrypt");
    gcm_text_function const decrypt_text =
        (gcm_text_function)dlsym(RTLD_DEFAULT, "CCCryptorGCMDecrypt");
    gcm_final_function const final = (gcm_final_function)dlsym(RTLD_DEFAULT, "CCCryptorGCMFinal");
    BOOL const all = set_iv != NULL && add_aad != NULL && encrypt_text != NULL &&
                     decrypt_text != NULL && final != NULL;
    probe_note("gcm-names", "all=%d", all);
    if (!all)
        return;
    static const unsigned char iv[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    static const unsigned char plain[20] = "twenty bytes of text";
    size_t const lengths[] = {0, 3, 15, 16, 17, 20, 32};
    unsigned char out[20];
    unsigned char tag[64];
    for (CCOperation operation = kCCEncrypt; operation <= kCCDecrypt; operation++) {
        for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            CCCryptorRef const cryptor = gcm_cryptor(operation);
            CCCryptorStatus const iv_status = set_iv(cryptor, iv, sizeof(iv));
            CCCryptorStatus const text_status =
                (operation == kCCEncrypt ? encrypt_text : decrypt_text)(cryptor, plain,
                                                                        sizeof(plain), out);
            size_t length = lengths[i];
            memset(tag, 0xa5, sizeof(tag));
            CCCryptorStatus const status = final(cryptor, tag, &length);
            probe_note("gcm-final",
                       "operation=%s length=%zu iv=%d text=%d status=%d length-after=%zu buffer=%s",
                       operation == kCCEncrypt ? "encrypt" : "decrypt", lengths[i], iv_status,
                       text_status, status, length,
                       text(hex([NSData dataWithBytes:tag length:sizeof(tag)])));
            CCCryptorRelease(cryptor);
        }
    }

    CCCryptorRef cryptor = gcm_cryptor(kCCEncrypt);
    probe_note("gcm-order", "case=aad-before-iv status=%d", add_aad(cryptor, iv, sizeof(iv)));
    CCCryptorRelease(cryptor);
    cryptor = gcm_cryptor(kCCEncrypt);
    probe_note("gcm-order", "case=text-before-iv status=%d",
               encrypt_text(cryptor, plain, sizeof(plain), out));
    CCCryptorRelease(cryptor);
    cryptor = gcm_cryptor(kCCEncrypt);
    size_t length = 16;
    probe_note("gcm-order", "case=tag-before-iv status=%d", final(cryptor, tag, &length));
    CCCryptorRelease(cryptor);
    cryptor = gcm_cryptor(kCCEncrypt);
    (void)set_iv(cryptor, iv, sizeof(iv));
    (void)encrypt_text(cryptor, plain, sizeof(plain), out);
    probe_note("gcm-order", "case=aad-after-text status=%d", add_aad(cryptor, iv, sizeof(iv)));
    CCCryptorRelease(cryptor);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    // Making the long keys takes longer than what else a probe asks.
    alarm(600);
    @autoreleasepool {
        if (child_name() == NULL) {
            probe_digest_lengths();
            probe_implicit_rejection();
            probe_session_keys();
            probe_gcm_calls();
        }
        probe_sec1();
        probe_long_keys();
    }
    return 0;
}
