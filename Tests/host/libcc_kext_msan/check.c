/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MemorySanitizer taint checks for the secret inputs of the libcc_kext DES,
 * RSA, elliptic-curve, Diffie-Hellman and SRP code.  Each secret is marked uninitialized with
 * __msan_poison before the call; any branch, table index or address computed from it makes MSan
 * abort the run.  The result is unpoisoned and compared with the same operation on untainted bytes
 * (or a published vector), so a constant-time rewrite that no longer computes the answer fails here
 * too.
 */
#include <sanitizer/msan_interface.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdh_gp.h>
#include <corecrypto/ccec_priv.h>
#include <corecrypto/cch2c.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsrp.h>

#include "../libcc_kext_rsa/keys.h"
#include "../libcc_kext_rsa_openssl/keys.h"

static int passed;
static int failed;

/* SRP rejects a protocol-invalid share (zero, or at or above N) through a
   nonzero return. That code is a declassified protocol outcome derived from
   the secret-bearing values, so the test folds it into a sink instead of
   branching on it; an internal branch on a secret still aborts under MSan. */
/* A status says whether the operation was done, which its caller may know. */
static int declassified(int rc)
{
    __msan_unpoison(&rc, sizeof rc);
    return rc;
}

static unsigned rc_sink;

static void take_rc(int rc)
{
    rc_sink ^= (unsigned)rc;
}

static void expect(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static int unhex(const char *hex, uint8_t *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned hi, lo;
        char a = hex[2 * i];
        char b = hex[2 * i + 1];

        if (a >= '0' && a <= '9') {
            hi = (unsigned)(a - '0');
        }
        else if (a >= 'a' && a <= 'f') {
            hi = (unsigned)(a - 'a' + 10);
        }
        else {
            return -1;
        }
        if (b >= '0' && b <= '9') {
            lo = (unsigned)(b - '0');
        }
        else if (b >= 'a' && b <= 'f') {
            lo = (unsigned)(b - 'a' + 10);
        }
        else {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* RFC 5054 Appendix B, the published 1024-bit SRP-6a handshake. */
static const char rfc_srp_s[] = "beb25379d1a8581eb5a727673a2441ee";
static const char rfc_srp_k[] = "7556aa045aef2cdd07abaf0f665c3e818913186f";
static const char rfc_srp_x[] = "94b7555aabe9127cc58ccf4993db6cf84d16c124";
static const char rfc_srp_a[] = "60975527035cf2ad1989806f0407210bc81edc04e2762a56afd529ddda2d4393";
static const char rfc_srp_b[] = "e487cb59d31ac550471e81f00f6928e01dda08e974a004f49e61f5d105284d20";
static const char rfc_srp_v[] = "7e273de8696ffc4f4e337d05b4b375beb0dde1569e8fa00a9886d8129bada1f18"
                                "22223ca1a605b530e379ba4729fdc59f"
                                "105b4787e5186f5c671085a1447b52a48cf1970b4fb6f8400bbf4cebfbb168152"
                                "e08ab5ea53d15c1aff87b2b9da6e04e"
                                "058ad51cc72bfc9033b564e26480d78e955a5e29e7ab245db2be315e2099afb";
static const char rfc_srp_A[] = "61d5e490f6f1b79547b0704c436f523dd0e560f0c64115bb72557ec44352e8903"
                                "211c04692272d8b2d1a5358a2cf1b6e"
                                "0bfcf99f921530ec8e39356179eae45e42ba92aeaced825171e1e8b9af6d9c03e"
                                "1327f44be087ef06530e69f66615261"
                                "eef54073ca11cf5858f0edfdfe15efeab349ef5d76988a3672fac47b0769447b";
static const char rfc_srp_B[] = "bd0c61512c692c0cb6d041fa01bb152d4916a1e77af46ae105393011baf38964d"
                                "c46a0670dd125b95a981652236f99d9"
                                "b681cbf87837ec996c6da04453728610d0c6ddb58b318885d7d82c7f8deb75ce7"
                                "bd4fbaa37089e6f9c6059f388838e7a"
                                "00030b331eb76840910440b1b27aaeaeeb4012b7d7665238a8e3fb004b117b58";
static const char rfc_srp_u[] = "ce38b9593487da98554ed47d70a7ae5f462ef019";
static const char rfc_srp_S[] = "b0dc82babcf30674ae450c0287745e7990a3381f63b387aaf271a10d233861e35"
                                "9b48220f7c4693c9ae12b0a6f67809f"
                                "0876e2d013800d6c41bb59b6d5979b5c00a172b4a2a5903a0bdcaf8a709585eb2"
                                "afafa8f3499b200210dcc1f10eb3394"
                                "3cd67fc88a2f39a4be5bec4ec0a3212dc346d7e474b29ede8a469ffeca686e5a";

/* The 2048-bit RSA key from Tests/host/libcc_kext_rsa_sign, made with OpenSSL. */
static const char rsa_modulus_hex[] =
    "c30e99ba56d3a4d335da1e4628f0115690f01a1ab8d1ac1c1f5c6e45c5745753"
    "be544bd2b3fcbdb4850082765956bb484828aabb64f2aa0eddba2e9b18053717"
    "d4e94163b20ad0eed7f44a442c5e440c697217aed1bfff0c2bce6cbd37c11622"
    "e313aa94dcd27c92679cca00a5451f138c37a6c4ea934e7cd6360887f973e1af"
    "597ba6cbce23d5310987533d8105485c0c49e257f0856b1c6c53533c99a9e887"
    "1d7f845299ba9b627f1f3bafe4d623894c619f434a8b454a4a04d802ee6ce422"
    "e768508c4eac40ff2b1eee6c75b972779eaad253854f7f8b78f57e6b187a5259"
    "b8fba9204c544b2e02a5036910e3a65f4f2a46b1b7062f249d285f734861dbef";
static const char rsa_exponent_hex[] = "010001";
static const char rsa_d_hex[] = "340a582f63ecf183bc51665457a5bd2a785ee6c80c593c6f005afbbcb7b2937d"
                                "ef40b43e11f13377cf2854a658ad9027f7c089d497593acfde8e46d2f034abff"
                                "3ab9c4cd617a0b463ded9a46d8038a6a3953cc47c304537a9ed1632794917a63"
                                "726c13cdc5a08ec5ccc90307eb1026fb632491e4e5a4c982faefcd94e193ee39"
                                "10005071b1e1c69ab09ee705b75c73be083e9aa91871e5f21ee83d4df9ba49ca"
                                "288fed1467e125ec01d63be1ca9ab78ebab8651b1d50e16f9409e2d03152ea5b"
                                "a82bdbe004a6ed2e61c3e1c8589ea2724547a88937dbc453978ae21407421b8a"
                                "242d6c3b3e403e036e2804aaa45855d4cb6a731b02536ea9458515ede7cf9981";
static const char rsa_p_hex[] = "e5e6fa0f77bd3100bedb58709ec33bd39c98d2965e49398d4a103a99525c3f5f"
                                "5f3ab9b4281dbb165812940a40f4eba0b664debc27a2b669c42408a35787d1c0"
                                "69ffdba988457ab89f6b5bda923f9230bc5a8457fb43abed8cd0475a39e10b3c"
                                "dd022fc502789fec2657cd71f6be01ac4779ae652e9332489b98c82b5ffef641";
static const char rsa_q_hex[] = "d933030f4291e9d462d5eac61d2fa1006065a1c304e78c2c3877a79eae453fca"
                                "8c1f23c74b0a3bcd5d2c939e1b8501991c1ce091e073d3fdb5dd6e1c7cb703f8"
                                "3005ac196c2f06087b97a4d6b22a41b7063e797430e1ca0d0ceb7d9f6cd991e5"
                                "5be2bebb2a889b24666f1b8b01ae9bc42f9193cfe306feb920d7ffd550c5262f";
static const char rsa_digest_hex[] =
    "36f4bf079ffbe7db89c8ac963ab7111b2ea65c7156e6280075c9076719edd64d";
static const char rsa_sig_hex[] =
    "7fbdd68b7cf7831fd7a79a07762500d1456dba7c4b344a22e7098dfd483ef272"
    "c11825d213b90040d890c7dbb9f6aea5436623ebac6126bc6215aa117dabb538"
    "bec6faaa01f969c8a9234643b8ae295e1afb5ee98a74ee51e484bb81dbaf7c50"
    "657f78ef3edf1798962a146b65f2e6e5e4678fa1102ed8fff608841d27db4329"
    "b91d117b3605929f3ffcf7f83dedf7416a13382e23fdbaa667a5c72b6da1f8eb"
    "ed7d12a8a453fe0cde8d3b97a77d8360eae20db0e338d310939cf9066cc6e15b"
    "f7092300b8801cdb5091f132fc78785fec540cfca6180424e2ba406b89b67db7"
    "b99404c2dc5dcf9326532104a332c523864dcd11266833048eab80d5f7d3c04f";

static void test_des(void)
{
    uint8_t key[24], pt[8], ref[8], out[8], iv[8], ref_iv[8], out_iv[8];
    struct ccdes_key sched;

    unhex("133457799bbcdff1", key, 8);
    unhex("0123456789abcdef", pt, 8);
    ccdes_init(&sched, 8, key);
    ccdes_ecb_encrypt(&sched, pt, ref);
    ccdes_ecb_decrypt(&sched, ref, pt);
    memcpy(iv, pt, 8);

    /* Key taint: the schedule and every round derive from a poisoned key. */
    __msan_poison(key, 8);
    ccdes_init(&sched, 8, key);
    ccdes_ecb_encrypt(&sched, pt, out);
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, ref, 8) == 0, "DES encryption with a tainted key");

    /* Data taint: a fixed schedule, the block varies. */
    unhex("133457799bbcdff1", key, 8);
    ccdes_init(&sched, 8, key);
    __msan_poison(pt, 8);
    ccdes_ecb_encrypt(&sched, pt, out);
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, ref, 8) == 0, "DES encryption with a tainted block");

    /* The chaining modes copy the block and IV through the same core. */
    unhex("0123456789abcdef", pt, 8);
    ccdes_init(&sched, 8, key);
    ccdes_cbc_encrypt(&sched, iv, 1, pt, ref);
    memcpy(ref_iv, iv, 8);
    memcpy(iv, pt, 8);
    __msan_poison(iv, 8);
    __msan_poison(pt, 8);
    ccdes_cbc_encrypt(&sched, iv, 1, pt, out);
    memcpy(out_iv, iv, 8);
    __msan_unpoison(out, sizeof out);
    __msan_unpoison(out_iv, sizeof out_iv);
    expect(memcmp(out, ref, 8) == 0 && memcmp(out_iv, ref_iv, 8) == 0,
           "DES-CBC with a tainted IV and block");

    unhex("0123456789abcdef23456789abcdef01456789abcdef0123", key, 24);
    unhex("0123456789abcdef", pt, 8);
    ccdes_init(&sched, 24, key);
    ccdes3_ecb_encrypt(&sched, pt, ref);
    __msan_poison(key, 24);
    ccdes_init(&sched, 24, key);
    ccdes3_ecb_encrypt(&sched, pt, out);
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, ref, 8) == 0, "3DES encryption with a tainted key");
    unhex("0123456789abcdef23456789abcdef01456789abcdef0123", key, 24);
    ccdes_init(&sched, 24, key);
    __msan_poison(pt, 8);
    ccdes3_ecb_encrypt(&sched, pt, out);
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, ref, 8) == 0, "3DES encryption with a tainted block");
}

static void test_rsa(void)
{
    const struct ccdigest_info *di = ccsha256_di();
    uint8_t modulus[256], exponent[3], d[256];
    uint8_t p[128], q[128];
    uint8_t digest[32], salt[32], want[256], ref[256], sig[256], sig2[256];
    struct rsa_numbers key;
    struct rsa_private crt, direct;

    unhex(rsa_modulus_hex, modulus, sizeof modulus);
    unhex(rsa_exponent_hex, exponent, sizeof exponent);
    unhex(rsa_d_hex, d, sizeof d);
    unhex(rsa_p_hex, p, sizeof p);
    unhex(rsa_q_hex, q, sizeof q);
    unhex(rsa_digest_hex, digest, sizeof digest);
    unhex(rsa_sig_hex, want, sizeof want);
    memset(salt, 0x5a, sizeof salt);
    memset(&key, 0, sizeof key);
    key.modulus = modulus;
    key.modulus_len = sizeof modulus;
    key.exponent = exponent;
    key.exponent_len = sizeof exponent;
    key.d = d;
    key.d_len = sizeof d;
    key.p = p;
    key.p_len = sizeof p;
    key.q = q;
    key.q_len = sizeof q;

    expect(rsa_private_init(&crt, &key) == 0, "RSA CRT context init");
    expect(rsa_sign_pkcs1(&crt, di, digest, 256, ref) == 0 && memcmp(ref, want, sizeof want) == 0,
           "RSA PKCS#1 v1.5 signature matches the OpenSSL vector");
    expect(rsa_sign_pss(&crt, di, digest, salt, sizeof salt, 256, sig2) == 0,
           "RSA PSS reference signature");

    __msan_poison(d, sizeof d);
    __msan_poison(p, sizeof p);
    __msan_poison(q, sizeof q);
    expect(rsa_private_init(&crt, &key) == 0, "RSA CRT context init with tainted key");
    expect(declassified(rsa_sign_pkcs1(&crt, di, digest, 256, sig)) == 0,
           "RSA PKCS#1 v1.5 sign with tainted CRT key");
    __msan_unpoison(sig, sizeof sig);
    expect(memcmp(sig, want, sizeof want) == 0, "RSA PKCS#1 v1.5 result with tainted CRT key");
    expect(declassified(rsa_sign_pss(&crt, di, digest, salt, sizeof salt, 256, sig)) == 0,
           "RSA PSS sign with tainted CRT key");
    __msan_unpoison(sig, sizeof sig);
    expect(memcmp(sig, sig2, sizeof sig) == 0, "RSA PSS result with tainted CRT key");

    key.p = key.q = NULL;
    key.p_len = key.q_len = 0;
    unhex(rsa_d_hex, d, sizeof d);
    expect(rsa_private_init(&direct, &key) == 0, "RSA direct context init");
    expect(rsa_sign_pkcs1(&direct, di, digest, 256, ref) == 0 &&
               memcmp(ref, want, sizeof want) == 0,
           "RSA direct signature matches the OpenSSL vector");
    expect(rsa_sign_pss(&direct, di, digest, salt, sizeof salt, 256, sig2) == 0,
           "RSA direct PSS reference signature");
    __msan_poison(d, sizeof d);
    expect(rsa_private_init(&direct, &key) == 0, "RSA direct context init with tainted key");
    expect(declassified(rsa_sign_pkcs1(&direct, di, digest, 256, sig)) == 0,
           "RSA PKCS#1 v1.5 sign with tainted direct key");
    __msan_unpoison(sig, sizeof sig);
    expect(memcmp(sig, want, sizeof want) == 0, "RSA PKCS#1 v1.5 result with tainted direct key");
    expect(declassified(rsa_sign_pss(&direct, di, digest, salt, sizeof salt, 256, sig)) == 0,
           "RSA PSS sign with tainted direct key");
    __msan_unpoison(sig, sizeof sig);
    expect(memcmp(sig, sig2, sizeof sig) == 0, "RSA PSS result with tainted direct key");
}

/* Decryption with a tainted key: what it finds in the block may show only in
   its one answer. */
static void test_rsa_decrypt(void)
{
    const struct ccdigest_info *di = ccsha256_di();
    static const uint8_t message[] = "a message";
    static const uint8_t bytes[] = "random enough, and none of them zero";
    struct rsa_salt rng = rsa_fixed_salt(bytes, sizeof bytes - 1);
    uint8_t exponent[3], p[128], q[128];
    uint8_t good[2][256], out[256];
    struct rsa_numbers key;
    static struct rsa_private pair;
    ccrsa_full_ctx_t fk = rsa_private_key(&pair);

    unhex(rsa_exponent_hex, exponent, sizeof exponent);
    unhex(rsa_p_hex, p, sizeof p);
    unhex(rsa_q_hex, q, sizeof q);
    memset(&key, 0, sizeof key);
    key.exponent = exponent;
    key.exponent_len = sizeof exponent;
    key.p = p;
    key.p_len = sizeof p;
    key.q = q;
    key.q_len = sizeof q;
    __msan_poison(p, sizeof p);
    __msan_poison(q, sizeof q);
    expect(rsa_private_init(&pair, &key) == 0, "RSA key from tainted primes");
    for (int oaep = 0; oaep < 2; oaep++) {
        size_t len = sizeof good[0];
        int rc = oaep ? ccrsa_encrypt_oaep(ccrsa_ctx_public(fk), di, &rng.state, &len, good[1],
                                           sizeof message, message, 0, NULL)
                      : ccrsa_encrypt_eme_pkcs1v15(ccrsa_ctx_public(fk), &rng.state, &len, good[0],
                                                   sizeof message, message);

        expect(rc == 0, "RSA encrypt for a tainted key");
        for (int damaged = 0; damaged < 2; damaged++) {
            good[oaep][200] ^= (uint8_t)damaged;
            len = sizeof out;
            rc = oaep ? ccrsa_decrypt_oaep(fk, di, &len, out, 256, good[1], 0, NULL)
                      : ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, 256, good[0]);
            __msan_unpoison(&len, sizeof len);
            __msan_unpoison(out, sizeof out);
            expect(damaged ? rc != 0 && len == sizeof out
                           : rc == 0 && len == sizeof message &&
                                 memcmp(out, message, sizeof message) == 0,
                   "RSA decrypt with a tainted key");
        }
    }
}

static void test_srp(void)
{
    const struct ccdigest_info *di = &ccsha1_ltc_di;
    const struct ccsrp_group *gp = &ccsrp_group_1024;
    uint8_t s[16], k[20], x[20], a[32], b[32], u[20];
    uint8_t v[128], A[128], B[128], S[128], out[128], key[20], want_key[20];

    unhex(rfc_srp_s, s, sizeof s);
    unhex(rfc_srp_k, k, sizeof k);
    unhex(rfc_srp_x, x, sizeof x);
    unhex(rfc_srp_a, a, sizeof a);
    unhex(rfc_srp_b, b, sizeof b);
    unhex(rfc_srp_u, u, sizeof u);
    unhex(rfc_srp_v, v, sizeof v);
    unhex(rfc_srp_A, A, sizeof A);
    unhex(rfc_srp_B, B, sizeof B);
    unhex(rfc_srp_S, S, sizeof S);

    __msan_poison(x, sizeof x);
    take_rc(ccsrp_verifier(gp, x, sizeof x, out));
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, v, sizeof v) == 0, "SRP verifier with a tainted x");
    unhex(rfc_srp_x, x, sizeof x);

    __msan_poison(a, sizeof a);
    take_rc(ccsrp_client_public(gp, a, sizeof a, out));
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, A, sizeof A) == 0, "SRP client public with a tainted a");
    unhex(rfc_srp_a, a, sizeof a);

    __msan_poison(b, sizeof b);
    __msan_poison(v, sizeof v);
    take_rc(ccsrp_server_public(gp, k, sizeof k, v, b, sizeof b, out));
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, B, sizeof B) == 0, "SRP server public with tainted b and v");
    unhex(rfc_srp_b, b, sizeof b);
    unhex(rfc_srp_v, v, sizeof v);

    __msan_poison(x, sizeof x);
    __msan_poison(a, sizeof a);
    take_rc(ccsrp_client_secret(gp, B, k, sizeof k, x, sizeof x, a, sizeof a, u, sizeof u, out));
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, S, sizeof S) == 0, "SRP client secret with tainted a and x");
    expect(ccsrp_session_key(di, S, sizeof S, want_key) == 0, "SRP session key reference");
    __msan_poison(out, sizeof out);
    expect(ccsrp_session_key(di, out, sizeof out, key) == 0, "SRP session key with a tainted S");
    __msan_unpoison(key, sizeof key);
    expect(memcmp(key, want_key, sizeof want_key) == 0, "SRP session key result with a tainted S");
    unhex(rfc_srp_x, x, sizeof x);
    unhex(rfc_srp_a, a, sizeof a);

    __msan_poison(b, sizeof b);
    __msan_poison(v, sizeof v);
    take_rc(ccsrp_server_secret(gp, A, v, u, sizeof u, b, sizeof b, out));
    __msan_unpoison(out, sizeof out);
    expect(memcmp(out, S, sizeof S) == 0, "SRP server secret with tainted b and v");
}

/* A generator whose bytes are all secret; ccrng itself seeds from the machine,
   which MSan counts as known. */
static int tainted_generate(struct ccrng_state *rng, size_t len, void *out)
{
    static uint32_t next = 1; /* no short period: RSA-8192 takes 1024 at once */
    uint8_t *bytes = out;

    (void)rng;
    for (size_t i = 0; i < len; i++) {
        next = next * 1664525u + 1013904223u;
        bytes[i] = (uint8_t)(next >> 24);
    }
    __msan_poison(out, len);
    return 0;
}

static struct ccrng_state tainted = {.generate = tainted_generate};

static void test_curve(size_t bits)
{
    ccec_const_cp_t cp = ccec_get_cp(bits);
    const cc_size n = ccec_cp_n(cp);
    static const uint8_t digest[48] = "the digest of a message";
    uint8_t file[1 + 3 * 66], secret[2][66], sig[200];
    size_t len = sizeof sig, bytes = ccec_cp_prime_size(cp);
    bool valid = false;
    ccec_full_ctx_decl_cp(cp, a);
    ccec_full_ctx_decl_cp(cp, b);
    ccec_full_ctx_decl_cp(cp, blind);
    ccec_full_ctx_decl_cp(cp, unblind);
    ccec_pub_ctx_decl_cp(cp, hidden);

    printf("P-%zu\n", bits);
    expect(declassified(ccec_generate_key(cp, &tainted, a)) == 0, "EC key from tainted bytes");
    expect(__msan_test_shadow(ccec_ctx_k(a), ccn_sizeof_n(n)) >= 0, "the EC key is tainted");
    expect(declassified(ccec_generate_key(cp, &tainted, b)) == 0, "a second EC key");

    expect(declassified(ccec_sign(a, sizeof digest, digest, &len, sig, &tainted)) == 0,
           "ECDSA with a tainted key");
    __msan_unpoison(&len, sizeof len);
    __msan_unpoison(sig, sizeof sig);
    __msan_unpoison(ccec_ctx_x(ccec_ctx_public(a)), 2 * ccn_sizeof_n(n));
    __msan_unpoison(ccec_ctx_x(ccec_ctx_public(b)), 2 * ccn_sizeof_n(n));
    expect(ccec_verify(ccec_ctx_public(a), sizeof digest, digest, len, sig, &valid) == 0 && valid,
           "ECDSA signature by a tainted key");

    for (int i = 0; i < 2; i++) {
        len = bytes;
        expect(declassified(ccecdh_compute_shared_secret(i ? b : a, ccec_ctx_public(i ? a : b),
                                                         &len, secret[i], &tainted)) == 0,
               "ECDH with a tainted key");
        __msan_unpoison(secret[i], bytes);
    }
    expect(memcmp(secret[0], secret[1], bytes) == 0, "ECDH secret");

    ccec_x963_export(1, file, a);
    expect(declassified(ccec_x963_import_priv(cp, 1 + 3 * bytes, file, b)) == 0,
           "EC import of a tainted key");

    expect(declassified(ccec_generate_blinding_keys(cp, &tainted, blind, unblind)) == 0,
           "EC blinding keys from tainted bytes");
    expect(declassified(ccec_blind(&tainted, blind, ccec_ctx_public(a), hidden)) == 0,
           "EC blinding");
    __msan_unpoison(ccec_ctx_x(hidden), 2 * ccn_sizeof_n(n));
    expect(declassified(ccec_unblind(&tainted, unblind, hidden, hidden)) == 0, "EC unblinding");
    __msan_unpoison(ccec_ctx_x(hidden), 2 * ccn_sizeof_n(n));
    expect(ccn_cmp(2 * n, ccec_ctx_x(hidden), ccec_ctx_x(ccec_ctx_public(a))) == 0,
           "EC point after unblinding");
}

/* A key file of SEC 1 whose number is tainted, with its point and without. */
static void test_ec_file(size_t bits)
{
    ccec_const_cp_t cp = ccec_get_cp(bits);
    const size_t bytes = ccec_cp_prime_size(cp);
    uint8_t x963[1 + 3 * 66], file[300], again[1 + 3 * 66];
    static const uint8_t version = 1;
    static const uint8_t no_bits = 0;
    ccec_full_ctx_decl_cp(cp, a);
    ccec_full_ctx_decl_cp(cp, b);

    printf("SEC 1, P-%zu\n", bits);
    expect(declassified(ccec_generate_key(cp, &tainted, a)) == 0, "EC key for a file");
    __msan_unpoison(ccec_ctx_x(ccec_ctx_public(a)), 2 * ccn_sizeof_n(ccec_cp_n(cp)));
    ccec_x963_export(1, x963, a);
    for (int with_point = 0; with_point < 2; with_point++) {
        uint8_t *const all = file + sizeof file;
        uint8_t *end = all;

        if (with_point) {
            end = ccder_encode_body(1 + 2 * bytes, x963, file, end);
            end = ccder_encode_body(1, &no_bits, file, end);
            end = ccder_encode_tl(CCDER_BIT_STRING, 2 + 2 * bytes, file, end);
            end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 1, all,
                                              file, end);
        }
        end = ccder_encode_body(bytes, x963 + 1 + 2 * bytes, file, end);
        end = ccder_encode_tl(CCDER_OCTET_STRING, bytes, file, end);
        end = ccder_encode_body(1, &version, file, end);
        end = ccder_encode_tl(CCDER_INTEGER, 1, file, end);
        end = ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SEQUENCE, all, file, end);
        expect(end != NULL && __msan_test_shadow(end, (size_t)(all - end)) >= 0,
               "the number in the file is tainted");
        expect(declassified(ccec_der_import_priv(cp, (size_t)(all - end), end, b)) == 0,
               "SEC 1 import of a tainted key");
        ccec_x963_export(1, again, b);
        __msan_unpoison(again, sizeof again);
        __msan_unpoison(x963, sizeof x963);
        expect(memcmp(again, x963, 1 + 3 * bytes) == 0, "SEC 1 key after its import");
        __msan_poison(x963 + 1 + 2 * bytes, bytes);
    }
}

/* RFC 6637 with a tainted key on either side and a tainted session key. */
static void test_rfc6637(void)
{
    static const uint8_t fingerprint[20] = "a fingerprint";
    ccec_const_cp_t cp = ccec_cp_256();
    uint8_t session[32], wrapped[200], out[32], algorithm = 0;
    size_t len = sizeof out, size;
    ccec_full_ctx_decl_cp(cp, key);

    expect(declassified(ccec_generate_key(cp, &tainted, key)) == 0, "EC key for a session key");
    __msan_unpoison(ccec_ctx_x(ccec_ctx_public(key)), 2 * ccn_sizeof_n(ccec_cp_n(cp)));
    memset(session, 0x35, sizeof session);
    __msan_poison(session, sizeof session);
    size = ccec_rfc6637_wrap_key_size(ccec_ctx_public(key), 0, sizeof session);
    expect(declassified(ccec_rfc6637_wrap_key(ccec_ctx_public(key), wrapped, 0, 9, sizeof session,
                                              session, &ccec_rfc6637_dh_curve_p256,
                                              &ccec_rfc6637_wrap_sha256_kek_aes128, fingerprint,
                                              &tainted)) == 0,
           "wrapping a tainted session key");
    __msan_unpoison(wrapped, sizeof wrapped);
    for (int damaged = 0; damaged < 2; damaged++) {
        wrapped[size - 3] ^= (uint8_t)damaged;
        expect((declassified(ccec_rfc6637_unwrap_key(
                    key, &len, out, 0, &algorithm, &ccec_rfc6637_dh_curve_p256,
                    &ccec_rfc6637_unwrap_sha256_kek_aes128, fingerprint, size, wrapped)) == 0) ==
                   (damaged == 0),
               "unwrapping with a tainted key");
    }
    __msan_unpoison(session, sizeof session);
    __msan_unpoison(out, sizeof out);
    expect(len == sizeof session && memcmp(out, session, len) == 0, "the session key");
}

/* The decoders alone, on tainted blocks, good and bad. */
static void test_rsa_decoders(void)
{
    static const uint8_t message[] = "a message";
    static const uint8_t bytes[] = "random enough, and none of them zero";
    const struct ccdigest_info *di = ccsha256_di();
    struct rsa_salt rng = rsa_fixed_salt(bytes, sizeof bytes - 1);
    uint8_t out[256];
    cc_unit block[ccn_nof(2048)];

    for (int oaep = 0; oaep < 2; oaep++) {
        expect((oaep ? ccrsa_oaep_encode(di, &rng.state, 256, block, sizeof message, message)
                     : ccrsa_eme_pkcs1v15_encode(&rng.state, 256, block, sizeof message,
                                                 message)) == 0,
               "an RSA block");
        for (int damaged = 0; damaged < 2; damaged++) {
            size_t len = sizeof out;
            int rc;

            __msan_unpoison(block, sizeof block);
            block[31] ^= (cc_unit)damaged << 48;
            __msan_poison(block, sizeof block);
            rc = declassified(oaep ? ccrsa_oaep_decode(di, &len, out, 256, block)
                                   : ccrsa_eme_pkcs1v15_decode(&len, out, 256, block));
            __msan_unpoison(&len, sizeof len);
            __msan_unpoison(out, sizeof out);
            expect(damaged ? rc == CCERR_RSA_PADDING && len == sizeof out
                           : rc == 0 && len == sizeof message &&
                                 memcmp(out, message, sizeof message) == 0,
                   "an RSA decoder on a tainted block");
        }
        __msan_unpoison(block, sizeof block);
    }
}

/* Tainted primes at the lengths only user space has: the key from them, from d,
   the private operation, and a decryption that never says whether it was one. */
static void test_rsa_long(size_t i)
{
    static cc_unit first[2][ccrsa_full_ctx_n_(ccn_nof(8192))];
    static uint8_t p[512], q[512], d[1024], m[1024], out[2][1024];
    static cc_unit x[2][ccn_nof(8192)];
    const size_t k = (long_keys[i].bits + 7) / 8;
    const cc_size n = ccn_nof_size(k);
    const uint8_t e[3] = {long_keys[i].e >> 16 & 0xff, long_keys[i].e >> 8 & 0xff,
                          long_keys[i].e & 0xff};
    ccrsa_full_ctx_t fk = (ccrsa_full_ctx_t)first[0];
    ccrsa_full_ctx_t again = (ccrsa_full_ctx_t)first[1];
    size_t len = k - 11;

    printf("RSA-%zu\n", long_keys[i].bits);
    memcpy(p, long_keys[i].p, long_keys[i].p_len);
    memcpy(q, long_keys[i].q, long_keys[i].q_len);
    __msan_poison(p, sizeof p);
    __msan_poison(q, sizeof q);
    ccrsa_ctx_n(fk) = n;
    expect(declassified(ccrsa_make_priv(fk, 3, e, long_keys[i].p_len, p, long_keys[i].q_len, q)) ==
               0,
           "a long RSA key from tainted primes");
    __msan_unpoison(ccrsa_ctx_m(fk), ccn_sizeof_n(n));
    ccn_write_uint_padded(n, ccrsa_ctx_m(fk), k, m);
    ccn_write_uint_padded(n, ccrsa_ctx_d(fk), k, d);
    ccrsa_ctx_n(again) = n;
    expect(declassified(ccrsa_recover_priv(again, k, m, 3, e, k, d, &tainted)) == 0,
           "a long RSA key from a tainted d");
    ccn_seti(n, x[0], 0x123456789);
    expect(declassified(ccrsa_priv_crypt(fk, x[1], x[0])) == 0, "a long private operation");
    /* The block itself stays tainted: it is never padded right. */
    for (int j = 0; j < 2; j++) {
        expect(declassified(
                   ccrsa_eme_pkcs1v15_decode_safe(j ? again : fk, &len, out[j], k, x[1])) == 0,
               "a decryption that does not tell");
        __msan_unpoison(&len, sizeof len);
        __msan_unpoison(out[j], sizeof out[j]);
        expect(len <= k - 11, "the length it makes up");
        if (j == 0) {
            len = k - 11;
        }
    }
    expect(memcmp(out[0], out[1], len) == 0, "the same answer from both keys");
    __msan_unpoison(x[1], sizeof x[1]);
    expect(ccrsa_pub_crypt(ccrsa_ctx_public(fk), x[1], x[1]) == 0 && ccn_cmp(n, x[0], x[1]) == 0,
           "the public operation undoes it");
}

/* A password is hashed to a curve in SPAKE2+ and its like. */
static void test_h2c(const struct cch2c_info *info, size_t bits)
{
    ccec_const_cp_t cp = ccec_get_cp(bits);
    uint8_t password[] = "correct horse";
    ccec_pub_ctx_decl_cp(cp, want);
    ccec_pub_ctx_decl_cp(cp, got);

    printf("hash to P-%zu\n", bits);
    expect(cch2c(info, 3, "tag", sizeof password, password, want) == 0, "hash to curve");
    __msan_poison(password, sizeof password);
    expect(declassified(cch2c(info, 3, "tag", sizeof password, password, got)) == 0,
           "hash to curve of a tainted password");
    __msan_unpoison(ccec_ctx_x(got), 2 * ccn_sizeof_n(ccec_cp_n(cp)));
    expect(ccn_cmp(2 * ccec_cp_n(cp), ccec_ctx_x(got), ccec_ctx_x(want)) == 0,
           "point of a tainted password");
}

static void test_dh(void)
{
    ccdh_const_gp_t gp = ccdh_gp_rfc3526group05();
    static uint8_t secret[2][192];
    ccdh_full_ctx_decl_gp(gp, a);
    ccdh_full_ctx_decl_gp(gp, b);

    expect(declassified(ccdh_generate_key(gp, &tainted, a)) == 0 &&
               declassified(ccdh_generate_key(gp, &tainted, b)) == 0,
           "DH keys from tainted bytes");
    __msan_unpoison(ccdh_ctx_y(ccdh_ctx_public(a)), sizeof secret[0]);
    __msan_unpoison(ccdh_ctx_y(ccdh_ctx_public(b)), sizeof secret[0]);
    for (int i = 0; i < 2; i++) {
        size_t len = sizeof secret[0];

        expect(declassified(ccdh_compute_shared_secret(i ? b : a, ccdh_ctx_public(i ? a : b), &len,
                                                       secret[i], &tainted)) == 0,
               "DH with a tainted key");
        __msan_unpoison(&len, sizeof len);
        __msan_unpoison(secret[i], sizeof secret[i]);
        expect(len == sizeof secret[0], "DH secret length");
    }
    expect(memcmp(secret[0], secret[1], sizeof secret[0]) == 0, "DH secret");
}

int main(void)
{
    static const size_t bits[] = {192, 224, 256, 384, 521};

    test_des();
    test_rsa();
    test_rsa_decrypt();
    test_srp();
    for (int i = 0; i < 5; i++) {
        test_curve(bits[i]);
        test_ec_file(bits[i]);
    }
    test_h2c(&cch2c_p256_sha256_sswu_ro_info, 256);
    test_h2c(&cch2c_p384_sha384_sswu_ro_info, 384);
    test_h2c(&cch2c_p521_sha512_sswu_ro_info, 521);
    test_dh();
    test_rfc6637();
    test_rsa_decoders();
    test_rsa_long(0);
    test_rsa_long(4);
    printf("libcc_kext_msan: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
