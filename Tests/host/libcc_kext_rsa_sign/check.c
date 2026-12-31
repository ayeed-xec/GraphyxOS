/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA signing tests for Kernel/libcc_kext: RSASSA-PKCS1-v1_5 and RSASSA-PSS
 * (MGF1, salt length = digest length) against OpenSSL.
 *
 * The 2048-bit key and its signature vectors were made once, outside the
 * tree, with:
 *   openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out key.pem
 *   printf 'GRAPHYX M7 RSA signing test vector, PKCS#1 v1.5 message one\n' > msg_pkcs1.bin
 *   printf 'GRAPHYX M7 RSA signing test vector, RSASSA-PSS message two\n' > msg_pss.bin
 *   openssl dgst -sha256 -sign key.pem -out sig_pkcs1.bin msg_pkcs1.bin
 *   openssl dgst -sha256 -sign key.pem \
 *       -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 \
 *       -sigopt rsa_mgf1_md:sha256 -out sig_pss.bin msg_pss.bin
 *   openssl dgst -sha256 -verify pub.pem -signature sig_pkcs1.bin msg_pkcs1.bin
 *   openssl pkeyutl -verify -pubin -inkey pub.pem -rawin -digest sha256 \
 *       -pkeyopt rsa_padding_mode:pss -pkeyopt rsa_pss_saltlen:32 \
 *       -pkeyopt rsa_mgf1_md:sha256 -in msg_pss.bin -sigfile sig_pss.bin
 *   openssl pkey -in key.pem -noout -text
 * The signature bytes, the private key magnitudes and the digests are below.
 * At run time the suite also hands its own signatures back to OpenSSL and
 * runs OpenSSL's signatures through this code.
 */

#include <corecrypto/ccmd5.h>
#include <corecrypto/ccsha.h>

#include "../libcc_kext_rsa/keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h> /* mkdtemp on macOS */

static int passed;
static int failed;

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  failed: %s\n", what);
        failed++;
    }
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static size_t parse_hex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;

    while (hex[0] != '\0' && hex[1] != '\0' && n < cap) {
        int hi = nibble(hex[0]);
        int lo = nibble(hex[1]);

        if (hi < 0 || lo < 0) {
            break;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

/* The `openssl pkey -text` values, DER INTEGER magnitudes without a leading
 * zero. e is 65537. */
static const char modulus_hex[] =
    "c30e99ba56d3a4d335da1e4628f0115690f01a1ab8d1ac1c1f5c6e45c5745753"
    "be544bd2b3fcbdb4850082765956bb484828aabb64f2aa0eddba2e9b18053717"
    "d4e94163b20ad0eed7f44a442c5e440c697217aed1bfff0c2bce6cbd37c11622"
    "e313aa94dcd27c92679cca00a5451f138c37a6c4ea934e7cd6360887f973e1af"
    "597ba6cbce23d5310987533d8105485c0c49e257f0856b1c6c53533c99a9e887"
    "1d7f845299ba9b627f1f3bafe4d623894c619f434a8b454a4a04d802ee6ce422"
    "e768508c4eac40ff2b1eee6c75b972779eaad253854f7f8b78f57e6b187a5259"
    "b8fba9204c544b2e02a5036910e3a65f4f2a46b1b7062f249d285f734861dbef";
static const char exponent_hex[] = "010001";
static const char d_hex[] = "340a582f63ecf183bc51665457a5bd2a785ee6c80c593c6f005afbbcb7b2937d"
                            "ef40b43e11f13377cf2854a658ad9027f7c089d497593acfde8e46d2f034abff"
                            "3ab9c4cd617a0b463ded9a46d8038a6a3953cc47c304537a9ed1632794917a63"
                            "726c13cdc5a08ec5ccc90307eb1026fb632491e4e5a4c982faefcd94e193ee39"
                            "10005071b1e1c69ab09ee705b75c73be083e9aa91871e5f21ee83d4df9ba49ca"
                            "288fed1467e125ec01d63be1ca9ab78ebab8651b1d50e16f9409e2d03152ea5b"
                            "a82bdbe004a6ed2e61c3e1c8589ea2724547a88937dbc453978ae21407421b8a"
                            "242d6c3b3e403e036e2804aaa45855d4cb6a731b02536ea9458515ede7cf9981";
static const char p_hex[] = "e5e6fa0f77bd3100bedb58709ec33bd39c98d2965e49398d4a103a99525c3f5f"
                            "5f3ab9b4281dbb165812940a40f4eba0b664debc27a2b669c42408a35787d1c0"
                            "69ffdba988457ab89f6b5bda923f9230bc5a8457fb43abed8cd0475a39e10b3c"
                            "dd022fc502789fec2657cd71f6be01ac4779ae652e9332489b98c82b5ffef641";
static const char q_hex[] = "d933030f4291e9d462d5eac61d2fa1006065a1c304e78c2c3877a79eae453fca"
                            "8c1f23c74b0a3bcd5d2c939e1b8501991c1ce091e073d3fdb5dd6e1c7cb703f8"
                            "3005ac196c2f06087b97a4d6b22a41b7063e797430e1ca0d0ceb7d9f6cd991e5"
                            "5be2bebb2a889b24666f1b8b01ae9bc42f9193cfe306feb920d7ffd550c5262f";
static const char dp_hex[] = "30db07d2d7a83dcca1c26d25e9a725848fa7ae40c4229d775800e0e30a2c8e4f"
                             "0f26a4a6134c5620a670b4430590c6aded74bc1c91f3b2fe00ef83626acc7317"
                             "87af16980d5c6e7ae36de62429a616c40292ddc2f0a36ddada6cbc6d0115c0d4"
                             "9b46c6ae001b7028b7f13ab8782de29f20c54bf9368f9344f8c3dbedd3c593c1";
static const char dq_hex[] = "6db1e8caad395a5a2cac934d097283a2d80c9c3d0d5e101a494e8d3684176f57"
                             "519b6c8b7ba7a87a58a369ce816194640aa1befd8dd991e862107a4b22e59fb8"
                             "9a305331e7c47c0c8eb710c669e71397672ce8543957df9ee5b68d9495f9f048"
                             "6136cc5364f0e741e4061b68022a787b05f7452aca233f44aa84ccada4845d7b";
static const char qinv_hex[] = "b661eae70dcee473c165a2d7ba3dbb155095ad9de3aead6e70d3c43ed31fa872"
                               "90ffc20de36ab99241408d592298ed5dccd809e0c96ba81ba43b08dfca2be31f"
                               "187441307e8403adbeaaf50728fee779aba46989c3e9e5ea9a9fc9502d690db4"
                               "3e40506fc570a3678b8d88a0b0880ebd46421327edbf9307cb63a6b3e49867d3";

static const char msg_pkcs1_hex[] =
    "726176796e4f53204d3720525341207369676e696e6720746573742076656374"
    "6f722c20504b435323312076312e35206d657373616765206f6e650a";
static const char msg_pss_hex[] = "726176796e4f53204d3720525341207369676e696e6720746573742076656374"
                                  "6f722c205253415353412d505353206d6573736167652074776f0a";
/* openssl dgst -sha256 of the two messages. */
static const char digest_pkcs1_hex[] =
    "36f4bf079ffbe7db89c8ac963ab7111b2ea65c7156e6280075c9076719edd64d";
static const char digest_pss_hex[] =
    "e095d6407b4c7b2cc1bbdf18827f459d9d8a5c9d68ed2e7d061693716bca04f2";
/* openssl dgst -sha256 -sign key.pem */
static const char sig_pkcs1_hex[] =
    "7fbdd68b7cf7831fd7a79a07762500d1456dba7c4b344a22e7098dfd483ef272"
    "c11825d213b90040d890c7dbb9f6aea5436623ebac6126bc6215aa117dabb538"
    "bec6faaa01f969c8a9234643b8ae295e1afb5ee98a74ee51e484bb81dbaf7c50"
    "657f78ef3edf1798962a146b65f2e6e5e4678fa1102ed8fff608841d27db4329"
    "b91d117b3605929f3ffcf7f83dedf7416a13382e23fdbaa667a5c72b6da1f8eb"
    "ed7d12a8a453fe0cde8d3b97a77d8360eae20db0e338d310939cf9066cc6e15b"
    "f7092300b8801cdb5091f132fc78785fec540cfca6180424e2ba406b89b67db7"
    "b99404c2dc5dcf9326532104a332c523864dcd11266833048eab80d5f7d3c04f";
/* openssl dgst -sha256 -sign with rsa_padding_mode:pss and salt length 32. */
static const char sig_pss_hex[] =
    "819238b90c927f62f2b89bdaf00822e0fa89fa4929a1d2cc29662535728977f1"
    "5b4c406f3c25f9b8987d90ff8f1e161cad66ac5726648724cb535578ae5f4237"
    "9231ce54ea78b141699dbcfc79d1e736fe3c6f34660cb4cf3a90d64fd3d4ae48"
    "ad0a299c9479f0765388041dd86b44212e0a51102d110d46e0b9fad1e454b9df"
    "e3bc38365fe091b75673136b84865462df60cc52488b8ee9b02059dc1c33a367"
    "0a72507576fa89520c1f5cd31266351cacde7b0c4a0eb5a76aeaa7aa52166326"
    "024facc628a8609875e4598d8ba9b94c7bffe24579bfb5f1f651c6a9fa08208b"
    "0bf1b07b524129ec500a051402c48e6a97def0bef7f9368a03574b7ed6fd0790";

/* The public half, so OpenSSL can check signatures made here. */
static const char public_pem[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAww6ZulbTpNM12h5GKPAR\n"
    "VpDwGhq40awcH1xuRcV0V1O+VEvSs/y9tIUAgnZZVrtISCiqu2Tyqg7dui6bGAU3\n"
    "F9TpQWOyCtDu1/RKRCxeRAxpcheu0b//DCvObL03wRYi4xOqlNzSfJJnnMoApUUf\n"
    "E4w3psTqk0581jYIh/lz4a9Ze6bLziPVMQmHUz2BBUhcDEniV/CFaxxsU1M8mano\n"
    "hx1/hFKZuptifx87r+TWI4lMYZ9DSotFSkoE2ALubOQi52hQjE6sQP8rHu5sdbly\n"
    "d56q0lOFT3+LePV+axh6Ulm4+6kgTFRLLgKlA2kQ46ZfTypGsbcGLySdKF9zSGHb\n"
    "7wIDAQAB\n"
    "-----END PUBLIC KEY-----\n";

static uint8_t modulus[CCRSA_MAX_MODULUS_BYTES];
static uint8_t exponent[8];
static uint8_t d[CCRSA_MAX_MODULUS_BYTES];
static uint8_t p[(CCRSA_MAX_MODULUS_BYTES / 2)];
static uint8_t q[(CCRSA_MAX_MODULUS_BYTES / 2)];
static uint8_t dp[(CCRSA_MAX_MODULUS_BYTES / 2)];
static uint8_t dq[(CCRSA_MAX_MODULUS_BYTES / 2)];
static uint8_t qinv[(CCRSA_MAX_MODULUS_BYTES / 2)];
static uint8_t msg_pkcs1[256];
static uint8_t msg_pss[256];
static uint8_t digest_pkcs1[64];
static uint8_t digest_pss[64];
static uint8_t sig_pkcs1[CCRSA_MAX_MODULUS_BYTES];
static uint8_t sig_pss[CCRSA_MAX_MODULUS_BYTES];
static size_t modulus_len;
static size_t exponent_len;
static size_t d_len;
static size_t p_len;
static size_t q_len;
static size_t dp_len;
static size_t dq_len;
static size_t qinv_len;
static size_t msg_pkcs1_len;
static size_t msg_pss_len;

static void fill_key(struct rsa_numbers *key, int crt)
{
    memset(key, 0, sizeof(*key));
    key->modulus = modulus;
    key->modulus_len = modulus_len;
    key->exponent = exponent;
    key->exponent_len = exponent_len;
    key->d = d;
    key->d_len = d_len;
    if (crt) {
        key->p = p;
        key->p_len = p_len;
        key->q = q;
        key->q_len = q_len;
    }
}

static int write_file(const char *dir, const char *name, const void *data, size_t len)
{
    char path[512];
    FILE *f;
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);

    if (n < 0 || (size_t)n >= sizeof(path)) {
        return -1;
    }
    f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    if (fwrite(data, 1, len, f) != len) {
        (void)fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int run_openssl(const char *cmd)
{
    return system(cmd) == 0 ? 0 : -1;
}

/* The binary the PSS cross checks call: `$OPENSSL` when the run set one. */
static const char *openssl_bin(void)
{
    const char *env = getenv("OPENSSL");

    return env != NULL && env[0] != '\0' ? env : "openssl";
}

/* `openssl pkeyutl -rawin` is OpenSSL 3; LibreSSL has no such option. */
static int openssl_has_rawin(void)
{
    const char *env = getenv("OPENSSL_RAWIN");

    return env != NULL && env[0] == '1';
}

/* Whether a number of the key, as long as its primes, is this one. */
static int is_number(struct rsa_private *key, const cc_unit *number, const uint8_t *want,
                     size_t len)
{
    const cc_size n = cczp_n(ccrsa_ctx_private_zp(rsa_private_key(key)));
    uint8_t have[CCRSA_MAX_MODULUS_BYTES];

    ccn_write_uint(n, number, len, have);
    return ccn_write_uint_size(n, number) <= len && memcmp(have, want, len) == 0;
}

int main(int argc, char **argv)
{
    static const uint8_t digest_info_sha256[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60,
                                                 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                                                 0x01, 0x05, 0x00, 0x04, 0x20};
    struct rsa_private ctx;
    struct rsa_private plain;
    struct rsa_private refused;
    struct rsa_public pub;
    struct rsa_numbers key;
    uint8_t oversized[CCRSA_MAX_MODULUS_BYTES + 1];
    uint8_t sig[CCRSA_MAX_MODULUS_BYTES];
    uint8_t sig_plain[CCRSA_MAX_MODULUS_BYTES];
    uint8_t salt[CCRSA_MAX_MODULUS_BYTES];
    uint8_t recovered[CCRSA_MAX_MODULUS_BYTES];
    uint8_t expected_em[CCRSA_MAX_MODULUS_BYTES];
    uint8_t our_digest[64];
    cc_unit block[ccn_nof(CCRSA_MAX_MODULUS_BITS)];
    cc_size units;
    size_t ps_len;
    char cmd[1024];
    char workdir[128];
    const char *dir;
    int files_ok = 0;

    if (argc > 2) {
        fprintf(stderr, "usage: %s [workdir]\n", argv[0]);
        return 2;
    }
    if (argc == 2) {
        dir = argv[1];
    }
    else {
        /* The coverage harness compiles check.c itself and runs it with no
         * arguments; give it a private directory for the OpenSSL files. */
        const char *tmp = getenv("TMPDIR");
        int path_len = snprintf(workdir, sizeof(workdir), "%s/libcc_kext_rsa_sign.XXXXXX",
                                tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");

        if (path_len < 0 || (size_t)path_len >= sizeof(workdir) || mkdtemp(workdir) == NULL) {
            fprintf(stderr, "cannot create a work directory\n");
            return 2;
        }
        dir = workdir;
    }

    modulus_len = parse_hex(modulus_hex, modulus, sizeof(modulus));
    exponent_len = parse_hex(exponent_hex, exponent, sizeof(exponent));
    d_len = parse_hex(d_hex, d, sizeof(d));
    p_len = parse_hex(p_hex, p, sizeof(p));
    q_len = parse_hex(q_hex, q, sizeof(q));
    dp_len = parse_hex(dp_hex, dp, sizeof(dp));
    dq_len = parse_hex(dq_hex, dq, sizeof(dq));
    qinv_len = parse_hex(qinv_hex, qinv, sizeof(qinv));
    msg_pkcs1_len = parse_hex(msg_pkcs1_hex, msg_pkcs1, sizeof(msg_pkcs1));
    msg_pss_len = parse_hex(msg_pss_hex, msg_pss, sizeof(msg_pss));
    (void)parse_hex(digest_pkcs1_hex, digest_pkcs1, sizeof(digest_pkcs1));
    (void)parse_hex(digest_pss_hex, digest_pss, sizeof(digest_pss));
    (void)parse_hex(sig_pkcs1_hex, sig_pkcs1, sizeof(sig_pkcs1));
    (void)parse_hex(sig_pss_hex, sig_pss, sizeof(sig_pss));

    ok("vector sizes", modulus_len == 256 && exponent_len == 3 && d_len == 256 && p_len == 128 &&
                           q_len == 128 && dp_len == 128 && dq_len == 128 && qinv_len == 128 &&
                           msg_pkcs1_len == 60 && msg_pss_len == 59);

    fill_key(&key, 1);
    ok("private context from the primes", rsa_private_init(&ctx, &key) == 0);
    ok("its CRT values are OpenSSL's",
       is_number(&ctx, ccrsa_ctx_private_dp(rsa_private_key(&ctx)), dp, dp_len) &&
           is_number(&ctx, ccrsa_ctx_private_dq(rsa_private_key(&ctx)), dq, dq_len) &&
           is_number(&ctx, ccrsa_ctx_private_qinv(rsa_private_key(&ctx)), qinv, qinv_len));
    fill_key(&key, 0);
    ok("private context from d", rsa_private_init(&plain, &key) == 0);

    ok("init rejects NULL ctx",
       ccrsa_make_priv(NULL, exponent_len, exponent, p_len, p, q_len, q) != 0 &&
           ccrsa_recover_priv(NULL, modulus_len, modulus, exponent_len, exponent, d_len, d, NULL) !=
               0);
    key.modulus_len = 0;
    ok("init rejects zero modulus bits", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 0);
    memset(oversized, 0x01, sizeof(oversized));
    key.modulus = oversized;
    key.modulus_len = sizeof(oversized);
    ok("init rejects oversized modulus", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 0);
    key.modulus_len = modulus_len - 1;
    ok("init rejects modulus length mismatch", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 0);
    key.d = NULL;
    ok("init rejects missing d", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 0);
    d[100] ^= 0x10;
    ok("init rejects a damaged d", rsa_private_init(&refused, &key) == -1);
    d[100] ^= 0x10;
    fill_key(&key, 1);
    key.exponent_len = 0;
    ok("init rejects empty exponent", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 1);
    key.q = NULL;
    ok("init rejects one prime", rsa_private_init(&refused, &key) == -1);
    fill_key(&key, 1);
    key.p = oversized;
    key.p_len = sizeof(oversized);
    ok("init rejects oversized prime", rsa_private_init(&refused, &key) == -1);

    /* PKCS#1 v1.5: the library hashes must match the OpenSSL digests. */
    ccdigest(ccsha256_di(), msg_pkcs1_len, msg_pkcs1, our_digest);
    ok("SHA-256 of the PKCS#1 message", memcmp(our_digest, digest_pkcs1, 32) == 0);
    ccdigest(ccsha256_di(), msg_pss_len, msg_pss, our_digest);
    ok("SHA-256 of the PSS message", memcmp(our_digest, digest_pss, 32) == 0);

    ok("PKCS#1 sign", rsa_sign_pkcs1(&ctx, ccsha256_di(), digest_pkcs1, modulus_len, sig) == 0);
    ok("PKCS#1 signature matches OpenSSL byte for byte", memcmp(sig, sig_pkcs1, modulus_len) == 0);
    ok("PKCS#1 sign without CRT matches",
       rsa_sign_pkcs1(&plain, ccsha256_di(), digest_pkcs1, modulus_len, sig_plain) == 0 &&
           memcmp(sig_plain, sig_pkcs1, modulus_len) == 0);

    /* RFC 8017 §9.2 EMSA-PKCS1-v1_5, recovered with the public exponent. */
    ok("public context", rsa_public_init(&pub, exponent_len, exponent, 256, modulus) == 0);
    units = ccrsa_ctx_n(rsa_public_key(&pub));
    (void)ccn_read_uint(units, block, modulus_len, sig);
    ok("public operation recovers the encoded message",
       ccrsa_pub_crypt(rsa_public_key(&pub), block, block) == 0);
    ccn_write_uint(units, block, modulus_len, recovered);
    ps_len = modulus_len - sizeof(digest_info_sha256) - 32 - 3;
    expected_em[0] = 0x00;
    expected_em[1] = 0x01;
    memset(expected_em + 2, 0xff, ps_len);
    expected_em[2 + ps_len] = 0x00;
    memcpy(expected_em + 3 + ps_len, digest_info_sha256, sizeof(digest_info_sha256));
    memcpy(expected_em + 3 + ps_len + sizeof(digest_info_sha256), digest_pkcs1, 32);
    ok("EMSA-PKCS1-v1_5 encoding is exactly 00 01 FF..FF 00 DigestInfo",
       memcmp(recovered, expected_em, modulus_len) == 0);
    ok("EMSA-PKCS1-v1_5 SHA-256 DigestInfo prefix is RFC 8017 3031300d...0420",
       memcmp(recovered + 3 + ps_len, digest_info_sha256, sizeof(digest_info_sha256)) == 0);

    ok("verify the OpenSSL PKCS#1 signature",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len, sig_pkcs1) == 0);
    ok("verify our PKCS#1 signature",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len, sig) == 0);
    memcpy(sig_plain, sig_pkcs1, modulus_len);
    sig_plain[71] ^= 0x40;
    ok("flipped PKCS#1 signature rejected",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len, sig_plain) == -1);
    memcpy(sig_plain, digest_pkcs1, 32);
    sig_plain[0] ^= 0x01;
    ok("wrong PKCS#1 digest rejected",
       rsa_verify_pkcs1(&pub, ccsha256_di(), sig_plain, modulus_len, sig_pkcs1) == -1);
    ok("PKCS#1 algorithm mismatch rejected",
       rsa_verify_pkcs1(&pub, ccsha1_di(), digest_pkcs1, modulus_len, sig_pkcs1) == -1);
    ok("PKCS#1 unsupported digest rejected",
       rsa_verify_pkcs1(&pub, ccsha384_di(), digest_pkcs1, modulus_len, sig_pkcs1) == -1);
    ok("PKCS#1 signature longer than the modulus rejected",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len + 1, sig_pkcs1) == -1);
    ok("PKCS#1 short signature rejected",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len - 1, sig_pkcs1) == -1);
    ok("verify rejects NULL context",
       rsa_verify_pkcs1(NULL, ccsha256_di(), digest_pkcs1, modulus_len, sig_pkcs1) == -1);
    ok("verify rejects NULL digest",
       rsa_verify_pkcs1(&pub, ccsha256_di(), NULL, modulus_len, sig_pkcs1) == -1);
    ok("verify rejects NULL signature",
       rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len, NULL) == -1);

    ok("sign rejects NULL context",
       rsa_sign_pkcs1(NULL, ccsha256_di(), digest_pkcs1, modulus_len, sig) == -1);
    ok("sign rejects NULL digest",
       rsa_sign_pkcs1(&ctx, ccsha256_di(), NULL, modulus_len, sig) == -1);
    ok("sign rejects NULL output",
       rsa_sign_pkcs1(&ctx, ccsha256_di(), digest_pkcs1, modulus_len, NULL) == -1);
    ok("sign rejects unsupported digest",
       rsa_sign_pkcs1(&ctx, ccmd5_di(), digest_pkcs1, modulus_len, sig) == -1);
    /* SHA-384 used to be one. digest_pkcs1 has room for it. */
    ok("a SHA-384 signature verifies as that and nothing else",
       rsa_sign_pkcs1(&ctx, ccsha384_di(), digest_pkcs1, modulus_len, sig) == 0 &&
           rsa_verify_pkcs1(&pub, ccsha384_di(), digest_pkcs1, modulus_len, sig) == 0 &&
           rsa_verify_pkcs1(&pub, ccsha256_di(), digest_pkcs1, modulus_len, sig) == -1);
    ok("sign rejects a signature length other than the modulus",
       rsa_sign_pkcs1(&ctx, ccsha256_di(), digest_pkcs1, modulus_len - 1, sig) == -1);

    /*
     * A CRT value with one wrong bit makes a signature that is right modulo one
     * prime only, which would give the other away: it may not come out.
     */
    for (size_t part = 0; part < 5; part++) {
        struct rsa_private damaged = ctx;
        const ccrsa_full_ctx_t fk = rsa_private_key(&damaged);
        cc_unit *const values[] = {cczp_prime_writable(ccrsa_ctx_private_zp(fk)),
                                   cczp_prime_writable(ccrsa_ctx_private_zq(fk)),
                                   ccrsa_ctx_private_dp(fk), ccrsa_ctx_private_dq(fk),
                                   ccrsa_ctx_private_qinv(fk)};
        static const char *const names[] = {"p", "q", "dp", "dq", "qinv"};
        char what[64];
        uint32_t left = 0;

        values[part][3] ^= 0x10;
        memset(sig_plain, 0xff, modulus_len);
        snprintf(what, sizeof(what), "a damaged %s makes no signature", names[part]);
        ok(what,
           rsa_sign_pkcs1(&damaged, ccsha256_di(), digest_pkcs1, modulus_len, sig_plain) == -1);
        for (size_t i = 0; i < modulus_len; i++) {
            left |= sig_plain[i];
        }
        snprintf(what, sizeof(what), "a damaged %s leaves nothing in the output", names[part]);
        ok(what, left == 0);
    }

    /* RSASSA-PSS with a pinned salt of 32 bytes. */
    for (size_t i = 0; i < 32; i++) {
        salt[i] = (uint8_t)(0xa0 + i);
    }
    ok("PSS sign", rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, 32, modulus_len, sig) == 0);
    ok("PSS signature verifies with our code",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, sig) == 0);
    ok("PSS sign without CRT matches",
       rsa_sign_pss(&plain, ccsha256_di(), digest_pss, salt, 32, modulus_len, sig_plain) == 0 &&
           memcmp(sig_plain, sig, modulus_len) == 0);
    ok("PSS signature differs from PKCS#1 v1.5", memcmp(sig, sig_pkcs1, modulus_len) != 0);

    ok("verify the OpenSSL PSS signature",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, sig_pss) == 0);
    memcpy(sig_plain, sig_pss, modulus_len);
    sig_plain[199] ^= 0x80;
    ok("flipped PSS signature rejected",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, sig_plain) == -1);
    memcpy(sig_plain, digest_pss, 32);
    sig_plain[0] ^= 0x01;
    ok("wrong PSS digest rejected",
       rsa_verify_pss(&pub, ccsha256_di(), sig_plain, 32, modulus_len, sig_pss) == -1);
    ok("PSS algorithm mismatch rejected",
       rsa_verify_pss(&pub, ccsha1_di(), digest_pss, 20, modulus_len, sig_pss) == -1);
    ok("PSS unsupported digest rejected",
       rsa_verify_pss(&pub, ccsha384_di(), digest_pss, 32, modulus_len, sig_pss) == -1);
    ok("PSS salt length mismatch rejected",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 31, modulus_len, sig_pss) == -1);
    ok("PSS signature longer than the modulus rejected",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len + 1, sig_pss) == -1);
    ok("PSS short signature rejected",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len - 1, sig_pss) == -1);
    ok("PSS verify rejects NULL context",
       rsa_verify_pss(NULL, ccsha256_di(), digest_pss, 32, modulus_len, sig_pss) == -1);
    ok("PSS verify rejects NULL digest",
       rsa_verify_pss(&pub, ccsha256_di(), NULL, 32, modulus_len, sig_pss) == -1);
    ok("PSS verify rejects NULL signature",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, NULL) == -1);
    /* The salt need not be as long as the digest, but it is as long as it is. */
    ok("PSS with a salt of 20 bytes",
       rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, 20, modulus_len, sig) == 0 &&
           rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 20, modulus_len, sig) == 0 &&
           rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, sig) == -1);
    memset(&pub, 0, sizeof(pub));
    ok("PSS verify rejects a zero modulus",
       rsa_verify_pss(&pub, ccsha256_di(), digest_pss, 32, modulus_len, sig_pss) == -1);

    ok("PSS sign rejects NULL salt",
       rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, NULL, 32, modulus_len, sig) == -1);
    ok("PSS sign rejects NULL output",
       rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, 32, modulus_len, NULL) == -1);
    ok("PSS sign rejects a salt that does not fit",
       rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, modulus_len - 33, modulus_len, sig) ==
           -1);
    ok("PSS sign rejects a signature length other than the modulus",
       rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, 32, modulus_len - 1, sig) == -1);

    /* Hand the files to OpenSSL and take OpenSSL's signatures back. */
    files_ok |= write_file(dir, "pub.pem", public_pem, sizeof(public_pem) - 1);
    files_ok |= write_file(dir, "msg_pkcs1.bin", msg_pkcs1, msg_pkcs1_len);
    files_ok |= write_file(dir, "msg_pss.bin", msg_pss, msg_pss_len);
    files_ok |= write_file(dir, "openssl_pkcs1.sig", sig_pkcs1, modulus_len);
    files_ok |= write_file(dir, "openssl_pss.sig", sig_pss, modulus_len);
    (void)rsa_sign_pkcs1(&ctx, ccsha256_di(), digest_pkcs1, modulus_len, sig);
    files_ok |= write_file(dir, "ours_pkcs1.sig", sig, modulus_len);
    for (size_t i = 0; i < 32; i++) {
        salt[i] = (uint8_t)(0xa0 + i);
    }
    (void)rsa_sign_pss(&ctx, ccsha256_di(), digest_pss, salt, 32, modulus_len, sig);
    files_ok |= write_file(dir, "ours_pss.sig", sig, modulus_len);
    ok("wrote the OpenSSL interop files", files_ok == 0);

    (void)snprintf(cmd, sizeof(cmd),
                   "%s dgst -sha256 -verify '%s/pub.pem' -signature '%s/ours_pkcs1.sig' "
                   "'%s/msg_pkcs1.bin' >/dev/null 2>&1",
                   openssl_bin(), dir, dir, dir);
    ok("OpenSSL verifies our PKCS#1 signature", run_openssl(cmd) == 0);

    (void)snprintf(cmd, sizeof(cmd),
                   "%s dgst -sha256 -verify '%s/pub.pem' -signature "
                   "'%s/openssl_pkcs1.sig' '%s/msg_pkcs1.bin' >/dev/null 2>&1",
                   openssl_bin(), dir, dir, dir);
    ok("OpenSSL verifies its own PKCS#1 vector", run_openssl(cmd) == 0);

    if (openssl_has_rawin()) {
        (void)snprintf(cmd, sizeof(cmd),
                       "%s pkeyutl -verify -pubin -inkey '%s/pub.pem' -rawin -digest sha256 "
                       "-pkeyopt rsa_padding_mode:pss -pkeyopt rsa_pss_saltlen:32 "
                       "-pkeyopt rsa_mgf1_md:sha256 -in '%s/msg_pss.bin' -sigfile "
                       "'%s/ours_pss.sig' >/dev/null 2>&1",
                       openssl_bin(), dir, dir, dir);
        ok("OpenSSL verifies our PSS signature", run_openssl(cmd) == 0);

        (void)snprintf(cmd, sizeof(cmd),
                       "%s pkeyutl -verify -pubin -inkey '%s/pub.pem' -rawin -digest sha256 "
                       "-pkeyopt rsa_padding_mode:pss -pkeyopt rsa_pss_saltlen:32 "
                       "-pkeyopt rsa_mgf1_md:sha256 -in '%s/msg_pss.bin' -sigfile "
                       "'%s/openssl_pss.sig' >/dev/null 2>&1",
                       openssl_bin(), dir, dir, dir);
        ok("OpenSSL verifies its own PSS vector", run_openssl(cmd) == 0);
    }
    else {
        printf("skip: OpenSSL verifies our PSS signature (needs OpenSSL 3)\n");
        printf("skip: OpenSSL verifies its own PSS vector (needs OpenSSL 3)\n");
    }

    printf("libcc_kext_rsa_sign: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
