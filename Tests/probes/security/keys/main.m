// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../security.h"
#include "algorithms.h"
#include "vectors.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static NSString *const message = @"graphyx probe message";

struct named_algorithm {
    const char *name;
    SecKeyAlgorithm value;
};

static struct named_algorithm *algorithms;
static size_t algorithm_count;

static void collect_algorithms(void)
{
#define X(suffix) {#suffix, kSecKeyAlgorithm##suffix},
    struct named_algorithm const all[] = {EACH_ALGORITHM(X)};
#undef X
    algorithm_count = sizeof(all) / sizeof(all[0]);
    algorithms = malloc(sizeof(all));
    must(algorithms != NULL, "malloc");
    memcpy(algorithms, all, sizeof(all));
}

static NSMutableDictionary *in_memory(void)
{
    return [NSMutableDictionary dictionaryWithObject:@NO
                                              forKey:(__bridge NSString *)kSecAttrIsPermanent];
}

static id create(NSData *data, CFStringRef type, CFStringRef class, NSDictionary *extra,
                 NSError **error)
{
    NSMutableDictionary *attributes = in_memory();
    if (type != NULL)
        attributes[(__bridge NSString *)kSecAttrKeyType] = (__bridge NSString *)type;
    if (class != NULL)
        attributes[(__bridge NSString *)kSecAttrKeyClass] = (__bridge NSString *)class;
    if (extra != nil)
        [attributes addEntriesFromDictionary:extra];
    CFErrorRef cf_error = NULL;
    SecKeyRef key = SecKeyCreateWithData((__bridge CFDataRef)data,
                                         (__bridge CFDictionaryRef)attributes, &cf_error);
    if (error != NULL)
        *error = take_error(cf_error);
    else if (cf_error != NULL)
        CFRelease(cf_error);
    return CFBridgingRelease(key);
}

static id public_of(id key)
{
    return CFBridgingRelease(SecKeyCopyPublicKey((__bridge SecKeyRef)key));
}

static NSData *external(id key, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *data = take_data(SecKeyCopyExternalRepresentation((__bridge SecKeyRef)key, &cf_error));
    NSError *result = take_error(cf_error);
    if (error != NULL)
        *error = result;
    return data;
}

static void show_key(const char *name, id key)
{
    SecKeyRef ref = (__bridge SecKeyRef)key;
    probe_note("key", "case=%s block-size=%zu type-matches=%d description=%s", name,
               SecKeyGetBlockSize(ref), CFGetTypeID(ref) == SecKeyGetTypeID(),
               text(value_text(key)));
    NSDictionary *attributes = CFBridgingRelease(SecKeyCopyAttributes(ref));
    for (id attribute in sorted_keys(attributes))
        probe_note("attribute", "case=%s key=%s value=%s", name, text([attribute description]),
                   text(value_text(attributes[attribute])));
}

struct vector {
    const char *name;
    CFStringRef type;
    NSData *data;
    id private_key;
    id public_key;
};

#define KEY_COUNT 7
static struct vector keys[KEY_COUNT];
static id peers[3];

static void make_keys(void)
{
    struct vector const all[KEY_COUNT] = {
        {"rsa-1024", kSecAttrKeyTypeRSA, VECTOR(rsa_1024_private), nil, nil},
        {"rsa-2048", kSecAttrKeyTypeRSA, VECTOR(rsa_2048_private), nil, nil},
        {"rsa-3072", kSecAttrKeyTypeRSA, VECTOR(rsa_3072_private), nil, nil},
        {"rsa-4096", kSecAttrKeyTypeRSA, VECTOR(rsa_4096_private), nil, nil},
        {"ec-256", kSecAttrKeyTypeECSECPrimeRandom, VECTOR(ec_256_private), nil, nil},
        {"ec-384", kSecAttrKeyTypeECSECPrimeRandom, VECTOR(ec_384_private), nil, nil},
        {"ec-521", kSecAttrKeyTypeECSECPrimeRandom, VECTOR(ec_521_private), nil, nil},
    };
    for (int i = 0; i < KEY_COUNT; i++) {
        keys[i] = all[i];
        NSError *error = nil;
        keys[i].private_key =
            create(keys[i].data, keys[i].type, kSecAttrKeyClassPrivate, nil, &error);
        if (keys[i].private_key == nil) {
            probe_note("setup", "case=%s %s", keys[i].name, text(error_text(error)));
            exit(1);
        }
        keys[i].public_key = public_of(keys[i].private_key);
        must(keys[i].public_key != nil, "public key");
    }
    NSData *const peer_data[] = {VECTOR(peer_256_private), VECTOR(peer_384_private),
                                 VECTOR(peer_521_private)};
    for (int i = 0; i < 3; i++) {
        peers[i] = create(peer_data[i], kSecAttrKeyTypeECSECPrimeRandom, kSecAttrKeyClassPrivate,
                          nil, NULL);
        must(peers[i] != nil, "peer key");
    }
}

static void probe_representations(void)
{
    NSString *type = CFBridgingRelease(CFCopyTypeIDDescription(SecKeyGetTypeID()));
    probe_note("type", "description=%s runtime-class=%s", text(type),
               object_getClassName(keys[0].private_key));
    for (int i = 0; i < KEY_COUNT; i++) {
        char name[64];
        snprintf(name, sizeof(name), "%s-private", keys[i].name);
        show_key(name, keys[i].private_key);
        NSData *data = external(keys[i].private_key, NULL);
        probe_note("external", "case=%s equals-input=%d value=%s", name,
                   [data isEqualToData:keys[i].data], text(bytes_text(data)));
        snprintf(name, sizeof(name), "%s-public", keys[i].name);
        show_key(name, keys[i].public_key);
        data = external(keys[i].public_key, NULL);
        const unsigned char *b = data.bytes;
        probe_note("external", "case=%s first=%02x%02x%02x%02x value=%s", name, b[0], b[1], b[2],
                   b[3], text(bytes_text(data)));
    }
}

static void probe_identity(void)
{
    for (int i = 0; i < KEY_COUNT; i++) {
        id const again = create(keys[i].data, keys[i].type, kSecAttrKeyClassPrivate, nil, NULL);
        id const public_again = public_of(keys[i].private_key);
        id const from_data = create(external(keys[i].public_key, NULL), keys[i].type,
                                    kSecAttrKeyClassPublic, nil, NULL);
        id const public_of_public = public_of(keys[i].public_key);
        id const private = keys[i].private_key;
        id const public = keys[i].public_key;
        probe_note(
            "equal",
            "case=%s same-data-object=%d same-data=%d same-data-hash=%d public-twice-object=%d "
            "public-twice=%d public-from-data=%d public-from-data-hash=%d "
            "private-to-public=%d public-of-public=%d other-key=%d",
            keys[i].name, again == private, [again isEqual:private], [again hash] == [private hash],
            public_again == public, [public_again isEqual:public], [from_data isEqual:public],
            [from_data hash] == [public hash], [private isEqual:public],
            public_of_public == nil ? -1 : [public_of_public isEqual:public],
            [private isEqual:keys[(i + 1) % KEY_COUNT].private_key]);
    }
}

static void operations(char *out, id key, SecKeyAlgorithm algorithm)
{
    SecKeyRef ref = (__bridge SecKeyRef)key;
    SecKeyOperationType const types[] = {kSecKeyOperationTypeSign, kSecKeyOperationTypeVerify,
                                         kSecKeyOperationTypeEncrypt, kSecKeyOperationTypeDecrypt,
                                         kSecKeyOperationTypeKeyExchange};
    for (int i = 0; i < 5; i++)
        out[i] = SecKeyIsAlgorithmSupported(ref, types[i], algorithm) ? "SVEDX"[i] : '-';
    out[5] = '\0';
}

static void probe_support(void)
{
    probe_note("support-legend", "S=sign V=verify E=encrypt D=decrypt X=exchange");
    for (size_t a = 0; a < algorithm_count; a++) {
        NSMutableString *line = [NSMutableString string];
        for (int i = 0; i < KEY_COUNT; i++) {
            char private[6];
            char public[6];
            operations(private, keys[i].private_key, algorithms[a].value);
            operations(public, keys[i].public_key, algorithms[a].value);
            [line appendFormat:@" %s=%s/%s", keys[i].name, private, public];
        }
        probe_note("support", "algorithm=%s value=%s%s", algorithms[a].name,
                   text((__bridge NSString *)algorithms[a].value), text(line));
    }
}

static NSData *digest_of(NSData *data, const char *name)
{
    unsigned char out[CC_SHA512_DIGEST_LENGTH];
    CC_LONG const length = (CC_LONG)data.length;
    if (strstr(name, "SHA1") != NULL)
        return [NSData dataWithBytes:CC_SHA1(data.bytes, length, out) length:20];
    if (strstr(name, "SHA224") != NULL)
        return [NSData dataWithBytes:CC_SHA224(data.bytes, length, out) length:28];
    if (strstr(name, "SHA384") != NULL)
        return [NSData dataWithBytes:CC_SHA384(data.bytes, length, out) length:48];
    if (strstr(name, "SHA512") != NULL)
        return [NSData dataWithBytes:CC_SHA512(data.bytes, length, out) length:64];
    return [NSData dataWithBytes:CC_SHA256(data.bytes, length, out) length:32];
}

static NSData *sign(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *result = take_data(SecKeyCreateSignature((__bridge SecKeyRef)key, algorithm,
                                                     (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

static BOOL verify(id key, SecKeyAlgorithm algorithm, NSData *data, NSData *signature,
                   NSError **error)
{
    CFErrorRef cf_error = NULL;
    BOOL result =
        SecKeyVerifySignature((__bridge SecKeyRef)key, algorithm, (__bridge CFDataRef)data,
                              (__bridge CFDataRef)signature, &cf_error);
    *error = take_error(cf_error);
    return result;
}

static void probe_signatures(NSData *plain)
{
    NSMutableData *const block = [NSMutableData dataWithLength:256];
    memset((char *)block.mutableBytes + 1, 0x5a, 255);
    for (int i = 0; i < KEY_COUNT; i++) {
        for (size_t a = 0; a < algorithm_count; a++) {
            const char *name = algorithms[a].name;
            SecKeyAlgorithm const algorithm = algorithms[a].value;
            if (strstr(name, "Signature") == NULL ||
                !SecKeyIsAlgorithmSupported((__bridge SecKeyRef)keys[i].private_key,
                                            kSecKeyOperationTypeSign, algorithm))
                continue;
            NSData *input = strstr(name, "Message") != NULL ? plain : digest_of(plain, name);
            if (strcmp(name, "RSASignatureRaw") == 0) {
                if (i != 1)
                    continue;
                input = block;
            }
            NSError *error = nil;
            NSError *check_error = nil;
            NSData *first = sign(keys[i].private_key, algorithm, input, &error);
            NSData *second = sign(keys[i].private_key, algorithm, input, &error);
            if (first == nil) {
                probe_note("sign", "case=%s algorithm=%s %s", keys[i].name, name,
                           text(error_text(error)));
                continue;
            }
            BOOL const repeats = [first isEqualToData:second];
            BOOL const verified = verify(keys[i].public_key, algorithm, input, first, &check_error);
            BOOL const der = strstr(name, "X962") != NULL;
            probe_note("sign", "case=%s algorithm=%s input=%lu repeats=%d verifies=%d value=%s",
                       keys[i].name, name, (unsigned long)input.length, repeats, verified,
                       repeats ? text(bytes_text(first))
                       : der   ? "der"
                               : text([NSString
                                   stringWithFormat:@"%lu:random", (unsigned long)first.length]));
        }
    }
}

static void verify_note(const char *name, id key, SecKeyAlgorithm algorithm, NSData *data,
                        NSData *signature)
{
    NSError *error = nil;
    BOOL const ok = verify(key, algorithm, data, signature, &error);
    probe_note("verify", "case=%s result=%d %s", name, ok, text(error_text(error)));
}

static NSData *changed(NSData *data, NSUInteger index)
{
    NSMutableData *copy = [data mutableCopy];
    ((unsigned char *)copy.mutableBytes)[index] ^= 1;
    return copy;
}

static NSData *with_byte(NSData *data)
{
    NSMutableData *copy = [data mutableCopy];
    [copy appendBytes:"" length:1];
    return copy;
}

static NSData *shorter(NSData *data)
{
    return [data subdataWithRange:NSMakeRange(0, data.length - 1)];
}

static void probe_verification(NSData *plain)
{
    id const rsa = keys[1].public_key;
    id const p256 = keys[4].public_key;
    SecKeyAlgorithm const pss = kSecKeyAlgorithmRSASignatureMessagePSSSHA256;
    SecKeyAlgorithm const pkcs1 = kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA256;
    SecKeyAlgorithm const x962 = kSecKeyAlgorithmECDSASignatureMessageX962SHA256;
    NSData *const ecdsa = VECTOR(ecdsa_256_sha256);
    NSError *error = nil;
    NSData *const good = sign(keys[1].private_key, pkcs1, plain, &error);
    verify_note("pss-salt-32", rsa, pss, plain, VECTOR(pss_2048_salt_32));
    verify_note("pss-salt-20", rsa, pss, plain, VECTOR(pss_2048_salt_20));
    verify_note("ecdsa-256", p256, x962, plain, ecdsa);
    verify_note("ecdsa-384", keys[5].public_key, kSecKeyAlgorithmECDSASignatureMessageX962SHA384,
                plain, VECTOR(ecdsa_384_sha384));
    verify_note("ecdsa-521", keys[6].public_key, kSecKeyAlgorithmECDSASignatureMessageX962SHA512,
                plain, VECTOR(ecdsa_521_sha512));
    verify_note("ecdsa-with-private-key", keys[4].private_key, x962, plain, ecdsa);
    verify_note("ecdsa-other-message", p256, x962, changed(plain, 0), ecdsa);
    verify_note("ecdsa-changed", p256, x962, plain, changed(ecdsa, ecdsa.length - 1));
    verify_note("ecdsa-trailing-byte", p256, x962, plain, with_byte(ecdsa));
    verify_note("ecdsa-short", p256, x962, plain, shorter(ecdsa));
    verify_note("ecdsa-empty", p256, x962, plain, [NSData data]);
    verify_note("ecdsa-other-key", keys[5].public_key, x962, plain, ecdsa);
    verify_note("rfc4754-given-der", p256, kSecKeyAlgorithmECDSASignatureMessageRFC4754SHA256,
                plain, ecdsa);
    verify_note("rsa-good", rsa, pkcs1, plain, good);
    verify_note("rsa-changed", rsa, pkcs1, plain, changed(good, 10));
    verify_note("rsa-short", rsa, pkcs1, plain, shorter(good));
    verify_note("rsa-long", rsa, pkcs1, plain, with_byte(good));
    verify_note("rsa-other-hash", rsa, kSecKeyAlgorithmRSASignatureMessagePKCS1v15SHA512, plain,
                good);
    verify_note("rsa-digest-wrong-length", rsa, kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA256,
                plain, good);
    verify_note("rsa-with-ec-algorithm", rsa, x962, plain, good);

    struct {
        const char *name;
        id key;
        SecKeyAlgorithm algorithm;
        NSData *data;
    } const wrong[] = {
        {"sign-with-public-rsa", rsa, pkcs1, plain},
        {"sign-with-public-ec", p256, x962, plain},
        {"sign-rsa-with-ec-algorithm", keys[1].private_key, x962, plain},
        {"sign-ec-with-rsa-algorithm", keys[4].private_key, pkcs1, plain},
        {"sign-with-encryption-algorithm", keys[1].private_key, kSecKeyAlgorithmRSAEncryptionPKCS1,
         plain},
        {"sign-unknown-algorithm", keys[1].private_key, CFSTR("probe:unknown"), plain},
        {"sign-digest-too-short", keys[1].private_key,
         kSecKeyAlgorithmRSASignatureDigestPKCS1v15SHA256, plain},
        {"sign-pss-digest-too-short", keys[1].private_key,
         kSecKeyAlgorithmRSASignatureDigestPSSSHA256, plain},
        {"sign-ecdsa-digest-other-length", keys[4].private_key,
         kSecKeyAlgorithmECDSASignatureDigestX962SHA256, plain},
        {"sign-raw-too-long", keys[1].private_key, kSecKeyAlgorithmRSASignatureRaw,
         [NSMutableData dataWithLength:257]},
        {"sign-raw-short", keys[1].private_key, kSecKeyAlgorithmRSASignatureRaw, plain},
        {"sign-raw-pkcs1-too-long", keys[1].private_key,
         kSecKeyAlgorithmRSASignatureDigestPKCS1v15Raw, [NSMutableData dataWithLength:246]},
        {"sign-empty-message", keys[1].private_key, pkcs1, [NSData data]},
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        NSData *result = sign(wrong[i].key, wrong[i].algorithm, wrong[i].data, &error);
        probe_note("sign-odd", "case=%s length=%ld %s", wrong[i].name,
                   result != nil ? (long)result.length : -1L, text(error_text(error)));
    }
}

static NSData *seal(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *result = take_data(SecKeyCreateEncryptedData((__bridge SecKeyRef)key, algorithm,
                                                         (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

static NSData *unseal(id key, SecKeyAlgorithm algorithm, NSData *data, NSError **error)
{
    CFErrorRef cf_error = NULL;
    NSData *result = take_data(SecKeyCreateDecryptedData((__bridge SecKeyRef)key, algorithm,
                                                         (__bridge CFDataRef)data, &cf_error));
    *error = take_error(cf_error);
    return result;
}

static long longest(id key, SecKeyAlgorithm algorithm)
{
    NSError *error = nil;
    for (long length = 600; length >= 0; length--) {
        if (seal(key, algorithm, [NSMutableData dataWithLength:(NSUInteger)length], &error))
            return length;
    }
    return -1;
}

static void decrypt_note(const char *name, id key, SecKeyAlgorithm algorithm, NSData *data)
{
    NSError *error = nil;
    NSData *result = unseal(key, algorithm, data, &error);
    probe_note("decrypt", "case=%s value=%s %s", name, text(bytes_text(result)),
               text(error_text(error)));
}

static void probe_encryption(NSData *plain)
{
    int const chosen[] = {0, 1, 4, 5, 6};
    for (size_t c = 0; c < sizeof(chosen) / sizeof(chosen[0]); c++) {
        struct vector const *k = &keys[chosen[c]];
        for (size_t a = 0; a < algorithm_count; a++) {
            const char *name = algorithms[a].name;
            SecKeyAlgorithm const algorithm = algorithms[a].value;
            if (!SecKeyIsAlgorithmSupported((__bridge SecKeyRef)k->public_key,
                                            kSecKeyOperationTypeEncrypt, algorithm))
                continue;
            NSError *error = nil;
            NSError *back_error = nil;
            NSData *first = seal(k->public_key, algorithm, plain, &error);
            NSData *second = seal(k->public_key, algorithm, plain, &error);
            if (first == nil) {
                probe_note("encrypt", "case=%s algorithm=%s %s", k->name, name,
                           text(error_text(error)));
                continue;
            }
            NSData *back = unseal(k->private_key, algorithm, first, &back_error);
            BOOL const repeats = [first isEqualToData:second];
            long const limit = strstr(name, "GCM") != NULL ? -2 : longest(k->public_key, algorithm);
            probe_note("encrypt",
                       "case=%s algorithm=%s input=%lu output=%lu repeats=%d round-trip=%d "
                       "decrypted=%lu longest-input=%s",
                       k->name, name, (unsigned long)plain.length, (unsigned long)first.length,
                       repeats, [back isEqualToData:plain], (unsigned long)back.length,
                       limit == -2 ? "not-asked" : text([NSString stringWithFormat:@"%ld", limit]));
        }
    }
    id const rsa = keys[1].private_key;
    SecKeyAlgorithm const pkcs1 = kSecKeyAlgorithmRSAEncryptionPKCS1;
    SecKeyAlgorithm const oaep = kSecKeyAlgorithmRSAEncryptionOAEPSHA256;
    SecKeyAlgorithm const ecies = kSecKeyAlgorithmECIESEncryptionStandardVariableIVX963SHA256AESGCM;
    decrypt_note("pkcs1", rsa, pkcs1, VECTOR(cipher_pkcs1));
    decrypt_note("oaep-sha1", rsa, kSecKeyAlgorithmRSAEncryptionOAEPSHA1, VECTOR(cipher_oaep_sha1));
    decrypt_note("oaep-sha256", rsa, oaep, VECTOR(cipher_oaep_sha256));
    decrypt_note("oaep-sha512", rsa, kSecKeyAlgorithmRSAEncryptionOAEPSHA512,
                 VECTOR(cipher_oaep_sha512));
    decrypt_note("raw", rsa, kSecKeyAlgorithmRSAEncryptionRaw, VECTOR(cipher_pkcs1));
    decrypt_note("oaep-other-hash", rsa, oaep, VECTOR(cipher_oaep_sha1));
    decrypt_note("oaep-changed", rsa, oaep, changed(VECTOR(cipher_oaep_sha256), 100));
    decrypt_note("oaep-short", rsa, oaep, shorter(VECTOR(cipher_oaep_sha256)));
    decrypt_note("oaep-long", rsa, oaep, with_byte(VECTOR(cipher_oaep_sha256)));
    decrypt_note("empty", rsa, oaep, [NSData data]);
    decrypt_note("public-key", keys[1].public_key, oaep, VECTOR(cipher_oaep_sha256));
    decrypt_note("ecies-empty", keys[4].private_key, ecies, [NSData data]);
    decrypt_note("ecies-short", keys[4].private_key, ecies, [NSMutableData dataWithLength:80]);
    NSError *error = nil;
    NSData *sealed = seal(keys[4].public_key, ecies, plain, &error);
    decrypt_note("ecies-changed-tag", keys[4].private_key, ecies,
                 changed(sealed, sealed.length - 1));
    decrypt_note("ecies-changed-point", keys[4].private_key, ecies, changed(sealed, 5));
    NSData *big = [NSMutableData dataWithLength:300];
    NSData *result = seal(keys[1].public_key, oaep, big, &error);
    probe_note("encrypt-odd", "case=oaep-too-long length=%ld %s",
               result != nil ? (long)result.length : -1L, text(error_text(error)));
    result = seal(keys[1].public_key, pkcs1, big, &error);
    probe_note("encrypt-odd", "case=pkcs1-too-long length=%ld %s",
               result != nil ? (long)result.length : -1L, text(error_text(error)));
    result = seal(keys[1].private_key, oaep, plain, &error);
    probe_note("encrypt-odd", "case=private-key length=%ld %s",
               result != nil ? (long)result.length : -1L, text(error_text(error)));
}

static NSString *exchange_text(id key, const char *algorithm_name, SecKeyAlgorithm algorithm,
                               id peer, NSDictionary *parameters)
{
    CFErrorRef cf_error = NULL;
    NSData *result = take_data(
        SecKeyCopyKeyExchangeResult((__bridge SecKeyRef)key, algorithm, (__bridge SecKeyRef)peer,
                                    (__bridge CFDictionaryRef)parameters, &cf_error));
    return [NSString stringWithFormat:@"algorithm=%s value=%@ %@", algorithm_name,
                                      bytes_text(result), error_text(take_error(cf_error))];
}

static void exchange_note(const char *name, id key, const char *algorithm_name,
                          SecKeyAlgorithm algorithm, id peer, NSDictionary *parameters)
{
    probe_note("exchange", "case=%s %s", name,
               text(exchange_text(key, algorithm_name, algorithm, peer, parameters)));
}

static void probe_exchange(void)
{
    NSString *const size = (__bridge NSString *)kSecKeyKeyExchangeParameterRequestedSize;
    NSString *const info = (__bridge NSString *)kSecKeyKeyExchangeParameterSharedInfo;
    NSData *const shared = [@"probe shared info" dataUsingEncoding:NSUTF8StringEncoding];
    for (int i = 0; i < 3; i++) {
        id const peer = public_of(peers[i]);
        for (size_t a = 0; a < algorithm_count; a++) {
            const char *name = algorithms[a].name;
            if (strstr(name, "KeyExchange") == NULL)
                continue;
            BOOL const derives = strstr(name, "X963") != NULL;
            exchange_note(keys[4 + i].name, keys[4 + i].private_key, name, algorithms[a].value,
                          peer,
                          derives
                              ? @{size : @48,
                                  info : shared}
                              : @{});
        }
    }
    id const p256 = keys[4].private_key;
    id const peer = public_of(peers[0]);
    SecKeyAlgorithm const plain = kSecKeyAlgorithmECDHKeyExchangeStandard;
    SecKeyAlgorithm const derived = kSecKeyAlgorithmECDHKeyExchangeStandardX963SHA256;
    exchange_note("other-direction", peers[0], "standard", plain, keys[4].public_key, @{});
    exchange_note("no-shared-info", p256, "x963-sha256", derived, peer, @{size : @32});
    exchange_note("no-size", p256, "x963-sha256", derived, peer, @{});
    exchange_note("size-one", p256, "x963-sha256", derived, peer, @{size : @1});
    exchange_note("size-1000", p256, "x963-sha256", derived, peer, @{size : @1000});
    exchange_note("size-string", p256, "x963-sha256", derived, peer, @{size : @"32"});
    exchange_note("other-curve", p256, "standard", plain, keys[5].public_key, @{});
    exchange_note("private-peer", p256, "standard", plain, peers[0], @{});
    exchange_note("rsa-peer", p256, "standard", plain, keys[1].public_key, @{});
    exchange_note("rsa-key", keys[1].private_key, "standard", plain, peer, @{});
    exchange_note("public-key", keys[4].public_key, "standard", plain, peer, @{});
}

static void create_note(const char *name, NSData *data, CFStringRef type, CFStringRef class,
                        NSDictionary *extra)
{
    NSError *error = nil;
    id const key = create(data, type, class, extra, &error);
    probe_note("create", "case=%s made=%d block-size=%ld %s", name, key != nil,
               key != nil ? (long)SecKeyGetBlockSize((__bridge SecKeyRef)key) : -1L,
               text(error_text(error)));
}

static void probe_creation(void)
{
    CFStringRef const rsa = kSecAttrKeyTypeRSA;
    CFStringRef const ec = kSecAttrKeyTypeECSECPrimeRandom;
    CFStringRef const private = kSecAttrKeyClassPrivate;
    CFStringRef const public = kSecAttrKeyClassPublic;
    NSString *const bits = (__bridge NSString *)kSecAttrKeySizeInBits;
    NSString *const type_key = (__bridge NSString *)kSecAttrKeyType;
    NSData *const rsa_private = VECTOR(rsa_2048_private);
    NSData *const rsa_public = external(keys[1].public_key, NULL);
    NSData *const ec_private = VECTOR(ec_256_private);
    NSData *const ec_public = external(keys[4].public_key, NULL);
    NSMutableData *compressed = [[ec_public subdataWithRange:NSMakeRange(0, 33)] mutableCopy];
    const unsigned char *point = ec_public.bytes;
    ((unsigned char *)compressed.mutableBytes)[0] = 2 + (point[64] & 1);
    NSMutableData *zero_scalar = [ec_private mutableCopy];
    memset((char *)zero_scalar.mutableBytes + 65, 0, 32);
    NSMutableData *big_scalar = [ec_private mutableCopy];
    memset((char *)big_scalar.mutableBytes + 65, 0xff, 32);

    create_note("rsa-private", rsa_private, rsa, private, nil);
    create_note("rsa-size-says-1024", rsa_private, rsa, private, @{bits : @1024});
    create_note("rsa-size-is-text", rsa_private, rsa, private, @{bits : @"2048"});
    create_note("rsa-type-is-number", rsa_private, NULL, private, @{type_key : @42});
    create_note("rsa-pkcs8", VECTOR(rsa_2048_pkcs8), rsa, private, nil);
    create_note("rsa-spki", VECTOR(rsa_2048_spki), rsa, public, nil);
    create_note("rsa-public", rsa_public, rsa, public, nil);
    create_note("rsa-public-as-private", rsa_public, rsa, private, nil);
    create_note("rsa-private-as-public", rsa_private, rsa, public, nil);
    create_note("rsa-as-ec", rsa_private, ec, private, nil);
    create_note("rsa-truncated", shorter(rsa_private), rsa, private, nil);
    create_note("rsa-trailing-byte", with_byte(rsa_private), rsa, private, nil);
    create_note("rsa-public-truncated", shorter(rsa_public), rsa, public, nil);
    create_note("rsa-public-trailing-byte", with_byte(rsa_public), rsa, public, nil);
    create_note("rsa-changed-prime", changed(rsa_private, 700), rsa, private, nil);
    create_note("rsa-empty", [NSData data], rsa, private, nil);
    create_note("ec-private", ec_private, ec, private, nil);
    create_note("ec-sec1", VECTOR(ec_256_sec1), ec, private, nil);
    create_note("ec-spki", VECTOR(ec_256_spki), ec, public, nil);
    create_note("ec-public", ec_public, ec, public, nil);
    create_note("ec-public-compressed", compressed, ec, public, nil);
    create_note("ec-public-as-private", ec_public, ec, private, nil);
    create_note("ec-private-as-public", ec_private, ec, public, nil);
    create_note("ec-public-off-curve", changed(ec_public, 64), ec, public, nil);
    create_note("ec-private-other-point", changed(ec_private, 64), ec, private, nil);
    create_note("ec-private-other-scalar", changed(ec_private, 96), ec, private, nil);
    create_note("ec-private-zero-scalar", zero_scalar, ec, private, nil);
    create_note("ec-private-large-scalar", big_scalar, ec, private, nil);
    create_note("ec-truncated", shorter(ec_private), ec, private, nil);
    create_note("ec-trailing-byte", with_byte(ec_private), ec, private, nil);
    create_note("ec-scalar-only", [ec_private subdataWithRange:NSMakeRange(65, 32)], ec, private,
                nil);
    create_note("ec-empty", [NSData data], ec, public, nil);
    create_note("ec-old-type-name", ec_private, kSecAttrKeyTypeEC, private, nil);
    create_note("no-type", rsa_private, NULL, private, nil);
    create_note("no-class", rsa_private, rsa, NULL, nil);
    create_note("unknown-type", rsa_private, CFSTR("probe"), private, nil);
    create_note("unknown-type-number", rsa_private, CFSTR("4242"), private, nil);
    create_note("aes-type", rsa_private, kSecAttrKeyTypeAES, private, nil);
    create_note("symmetric-class", rsa_private, rsa, kSecAttrKeyClassSymmetric, nil);
}

static void probe_random_keys(void)
{
    NSString *const modern = (__bridge NSString *)kSecUseDataProtectionKeychain;
    NSString *const type = (__bridge NSString *)kSecAttrKeyType;
    NSString *const bits = (__bridge NSString *)kSecAttrKeySizeInBits;
    NSString *const label = (__bridge NSString *)kSecAttrApplicationLabel;
    struct {
        const char *name;
        CFStringRef type;
        id size;
    } const rows[] = {
        {"rsa-512", kSecAttrKeyTypeRSA, @512},
        {"rsa-1024", kSecAttrKeyTypeRSA, @1024},
        {"rsa-2048", kSecAttrKeyTypeRSA, @2048},
        {"rsa-2047", kSecAttrKeyTypeRSA, @2047},
        {"rsa-text-size", kSecAttrKeyTypeRSA, @"1024"},
        {"rsa-no-size", kSecAttrKeyTypeRSA, nil},
        {"ec-192", kSecAttrKeyTypeECSECPrimeRandom, @192},
        {"ec-224", kSecAttrKeyTypeECSECPrimeRandom, @224},
        {"ec-256", kSecAttrKeyTypeECSECPrimeRandom, @256},
        {"ec-384", kSecAttrKeyTypeECSECPrimeRandom, @384},
        {"ec-521", kSecAttrKeyTypeECSECPrimeRandom, @521},
        {"ec-300", kSecAttrKeyTypeECSECPrimeRandom, @300},
        {"ec-no-size", kSecAttrKeyTypeECSECPrimeRandom, nil},
        {"no-type", NULL, @256},
    };
    for (int use_modern = 1; use_modern >= 0; use_modern--) {
        for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
            NSMutableDictionary *parameters = in_memory();
            if (use_modern)
                parameters[modern] = @YES;
            if (rows[i].type != NULL)
                parameters[type] = (__bridge NSString *)rows[i].type;
            if (rows[i].size == nil && !use_modern)
                continue;
            if (rows[i].size != nil)
                parameters[bits] = rows[i].size;
            const char *path = use_modern ? "data-protection" : "default";
            CFErrorRef cf_error = NULL;
            id const key = CFBridgingRelease(
                SecKeyCreateRandomKey((__bridge CFDictionaryRef)parameters, &cf_error));
            NSError *const error = take_error(cf_error);
            probe_note("random-key", "path=%s case=%s made=%d block-size=%ld %s", path,
                       rows[i].name, key != nil,
                       key != nil ? (long)SecKeyGetBlockSize((__bridge SecKeyRef)key) : -1L,
                       text(error_text(error)));
            if (key == nil ||
                (strcmp(rows[i].name, "rsa-2048") != 0 && strcmp(rows[i].name, "ec-256") != 0))
                continue;
            id const public = public_of(key);
            NSDictionary *attributes =
                CFBridgingRelease(SecKeyCopyAttributes((__bridge SecKeyRef)key));
            for (id attribute in sorted_keys(attributes)) {
                id const value = attributes[attribute];
                BOOL const varies = [value isKindOfClass:[NSData class]];
                probe_note("random-attribute", "path=%s case=%s key=%s value=%s", path,
                           rows[i].name, text([attribute description]),
                           varies ? "data" : text(value_text(value)));
            }
            NSDictionary *public_attributes =
                public != nil ? CFBridgingRelease(SecKeyCopyAttributes((__bridge SecKeyRef) public))
                              : nil;
            probe_note("random-public", "path=%s case=%s present=%d same-label=%d", path,
                       rows[i].name, public != nil,
                       [public_attributes[label] isEqual:attributes[label]]);
        }
    }
}

static void probe_random_bytes(void)
{
    unsigned char buffer[64] = {0};
    int const zero = SecRandomCopyBytes(kSecRandomDefault, 0, buffer);
    int untouched = 1;
    for (size_t i = 0; i < sizeof(buffer); i++)
        untouched &= buffer[i] == 0;
    probe_note("random-bytes", "case=zero-count result=%d buffer-untouched=%d", zero, untouched);
    int const filled = SecRandomCopyBytes(kSecRandomDefault, 32, buffer);
    int changed_bytes = 0;
    int past_end = 0;
    for (size_t i = 0; i < sizeof(buffer); i++) {
        changed_bytes |= i < 32 && buffer[i] != 0;
        past_end |= i >= 32 && buffer[i] != 0;
    }
    probe_note("random-bytes", "case=32 result=%d filled=%d past-end=%d default-is-null=%d", filled,
               changed_bytes, past_end, kSecRandomDefault == NULL);
}

static NSString *default_key_text(CFStringRef type, id size)
{
    NSMutableDictionary *parameters = in_memory();
    parameters[(__bridge NSString *)kSecAttrKeyType] = (__bridge NSString *)type;
    if (size != nil)
        parameters[(__bridge NSString *)kSecAttrKeySizeInBits] = size;
    CFErrorRef error = NULL;
    SecKeyRef key = SecKeyCreateRandomKey((__bridge CFDictionaryRef)parameters, &error);
    return [NSString
        stringWithFormat:@"path=default made=%d %@", key != NULL, error_text(take_error(error))];
}

static void child_cases(void)
{
    in_child("random-key", "rsa-no-size", ^{
      return default_key_text(kSecAttrKeyTypeRSA, nil);
    });
    in_child("random-key", "ec-no-size", ^{
      return default_key_text(kSecAttrKeyTypeECSECPrimeRandom, nil);
    });
    in_child("random-bytes", "null-buffer", ^{
      void *volatile none = NULL;
      errno = 0;
      int const result = SecRandomCopyBytes(kSecRandomDefault, 16, none);
      return [NSString stringWithFormat:@"result=%d errno=%d", result, errno];
    });
    in_child("random-bytes", "null-buffer-zero-count", ^{
      void *volatile none = NULL;
      errno = 0;
      int const result = SecRandomCopyBytes(kSecRandomDefault, 0, none);
      return [NSString stringWithFormat:@"result=%d errno=%d", result, errno];
    });
    in_child("random-bytes", "other-generator", ^{
      unsigned char bytes[16];
      SecRandomRef volatile other = (SecRandomRef)(uintptr_t)1;
      errno = 0;
      int const result = SecRandomCopyBytes(other, sizeof(bytes), bytes);
      return [NSString stringWithFormat:@"result=%d errno=%d", result, errno];
    });
    in_child("null", "create-with-null-data", ^{
      NSMutableDictionary *attributes = in_memory();
      attributes[(__bridge NSString *)kSecAttrKeyType] = (__bridge NSString *)kSecAttrKeyTypeRSA;
      attributes[(__bridge NSString *)kSecAttrKeyClass] =
          (__bridge NSString *)kSecAttrKeyClassPrivate;
      CFDataRef volatile none = NULL;
      CFErrorRef error = NULL;
      SecKeyRef key = SecKeyCreateWithData(none, (__bridge CFDictionaryRef)attributes, &error);
      return [NSString stringWithFormat:@"made=%d %@", key != NULL, error_text(take_error(error))];
    });
    in_child("null", "public-key-of-null", ^{
      SecKeyRef volatile none = NULL;
      return [NSString stringWithFormat:@"result=%d", SecKeyCopyPublicKey(none) != NULL];
    });
    in_child("null", "block-size-of-null", ^{
      SecKeyRef volatile none = NULL;
      return [NSString stringWithFormat:@"result=%zu", SecKeyGetBlockSize(none)];
    });
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        NSData *const plain = [message dataUsingEncoding:NSUTF8StringEncoding];
        collect_algorithms();
        make_keys();
        if (child_name() != NULL) {
            child_cases();
            return 0;
        }
        probe_representations();
        probe_identity();
        probe_support();
        probe_signatures(plain);
        probe_verification(plain);
        probe_encryption(plain);
        probe_exchange();
        probe_creation();
        probe_random_keys();
        probe_random_bytes();
        child_cases();
    }
    return 0;
}
