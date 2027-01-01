/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every cipher and mode of CommonCrypto's table, through the table itself:
 * `ccmodeList` for the accessor and the `cc2CCModeDescriptor` thunks for the
 * calls, as CommonCryptor.c makes them. Three kinds of answer:
 *
 *   vectors()  published examples, with their source;
 *   sweep()    messages of many lengths, whole, split and in place, against
 *              answers.h, which two other implementations wrote (answers.py);
 *   the rest   what the callers need besides the bytes: sizes, IVs, padding,
 *              refused keys, and an error for a message of the wrong length.
 *
 * SWEEP_SEED=n prints the digests of another set of messages, for comparison
 * with `answers.py --seed n`.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "corecryptoSymmetricBridge.h"

enum { ENCRYPT, DECRYPT };

struct answer {
    const char *cipher;
    const char *mode;
    size_t key_len;
    const char *sha256;
};

#include "answers.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_TEXT 4400
#define MAX_AAD 65536

static int passed;
static int failed;

static void check(int good, const char *what, const char *detail)
{
    if (good) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL %s: %s\n", what, detail);
    }
}

/* xorshift64, as in answers.py. */
struct generator {
    uint64_t state;
};

static void draw(struct generator *g, void *out, size_t len)
{
    uint8_t *p = (uint8_t *)out;

    for (size_t i = 0; i < len; i++) {
        g->state ^= g->state << 13;
        g->state ^= g->state >> 7;
        g->state ^= g->state << 17;
        p[i] = (uint8_t)(g->state >> 32);
    }
}

static size_t below(struct generator *g, size_t limit)
{
    uint8_t b[2];

    draw(g, b, sizeof(b));
    return ((size_t)b[0] << 8 | b[1]) % limit;
}

/* ------------------------------------------------------------ the table */

static const struct cipher {
    const char *name;
    size_t block;
} ciphers[CC_SUPPORTED_CIPHERS] = {
    {"AES", 16}, {"DES", 8}, {"3DES", 8}, {"CAST", 8}, {"RC4", 1}, {"RC2", 8}, {"BLOWFISH", 8},
};

static const struct mode {
    const char *name;
    const cc2CCModeDescriptor *thunks;
} modes[] = {
    {"ECB", &ccecb_mode},   {"CBC", &cccbc_mode}, {"CFB", &cccfb_mode},
    {"CFB8", &cccfb8_mode}, {"CTR", &ccctr_mode}, {"OFB", &ccofb_mode},
    {"XTS", &ccxts_mode},   {"GCM", &ccgcm_mode}, {"CCM", &ccccm_mode},
};

enum { ECB, CBC, CFB, CFB8, CTR, OFB, XTS, GCM, CCM, MODES };

static corecryptoMode lookup(size_t cipher, size_t mode, int direction)
{
    const modeList *list = &ccmodeList[cipher][direction];
    corecryptoMode found;

    switch (mode) {
    case ECB:
        found.ecb = list->ecb();
        break;
    case CBC:
        found.cbc = list->cbc();
        break;
    case CFB:
        found.cfb = list->cfb();
        break;
    case CFB8:
        found.cfb8 = list->cfb8();
        break;
    case CTR:
        found.ctr = list->ctr();
        break;
    case OFB:
        found.ofb = list->ofb();
        break;
    case XTS:
        found.xts = list->xts();
        break;
    case GCM:
        found.gcm = list->gcm();
        break;
    default:
        found.ccm = list->ccm();
        break;
    }
    return found;
}

static size_t cipher_named(const char *name)
{
    size_t i = 0;

    while (strcmp(ciphers[i].name, name) != 0) {
        i++;
    }
    return i;
}

static size_t mode_named(const char *name)
{
    size_t i = 0;

    while (strcmp(modes[i].name, name) != 0) {
        i++;
    }
    return i;
}

/* One direction of one cryptor, as CommonCryptor.c holds it. The context is
 * exactly the size the mode asked for, so a sanitizer sees a byte too many, and
 * starts out full of rubbish. */
struct cryptor {
    size_t mode;
    int direction;
    corecryptoMode object;
    const cc2CCModeDescriptor *thunks;
    modeCtx ctx;
    size_t size;
};

static int open_cryptor(struct cryptor *c, size_t cipher, size_t mode, int direction,
                        const void *key, size_t key_len, const void *iv, const void *tweak_key)
{
    c->mode = mode;
    c->direction = direction;
    c->object = lookup(cipher, mode, direction);
    c->thunks = modes[mode].thunks;
    c->size = c->thunks->mode_get_ctx_size(c->object);
    c->ctx.data = malloc(c->size);
    memset(c->ctx.data, 0xa5, c->size);
    return c->thunks->mode_setup(c->object, iv, key, key_len, tweak_key, 0, 0, c->ctx);
}

static void close_cryptor(struct cryptor *c)
{
    free(c->ctx.data);
}

static int step(struct cryptor *c, const void *in, void *out, size_t len)
{
    return (c->direction == ENCRYPT ? c->thunks->mode_encrypt
                                    : c->thunks->mode_decrypt)(c->object, in, out, len, c->ctx);
}

/* In pieces of random length, some of them empty; whole blocks for the modes
 * that take nothing else. */
static int steps(struct cryptor *c, struct generator *g, const uint8_t *in, uint8_t *out,
                 size_t len)
{
    const size_t unit = c->thunks->mode_get_block_size(c->object);
    int rc = 0;

    while (len > 0) {
        size_t take = below(g, below(g, 3) == 0 ? 600 : 40) * unit;

        take = take < len ? take : len;
        rc |= step(c, in, out, take);
        in += take;
        out += take;
        len -= take;
    }
    return rc;
}

/* ------------------------------------------------------- published answers */

static size_t unhex(const char *hex, uint8_t *out)
{
    size_t n = 0;

    for (; hex[0] != 0; hex += 2, n++) {
        const char pair[3] = {hex[0], hex[1], 0};

        out[n] = (uint8_t)strtoul(pair, NULL, 16);
    }
    return n;
}

#define SP38A_PT                                                                                   \
    "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"                             \
    "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710"
#define SP38A_PT8 "6bc1bee22e409f96e93d7e117393172aae2d"
#define KEY128 "2b7e151628aed2a6abf7158809cf4f3c"
#define KEY192 "8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b"
#define KEY256 "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4"
#define IV16 "000102030405060708090a0b0c0d0e0f"
#define CTR16 "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"
/* "Now is the time for all " */
#define NOW24 "4e6f77206973207468652074696d6520666f7220616c6c20"
/* "7654321 Now is the time for " and its zero byte */
#define NOW29 "37363534333231204e6f77206973207468652074696d6520666f722000"

static const struct vector {
    const char *source;
    const char *cipher;
    const char *mode;
    const char *key;
    const char *iv;
    const char *plain;
    const char *crypted;
} published[] = {
    {"SP 800-38A F.1.1", "AES", "ECB", KEY128, "", SP38A_PT,
     "3ad77bb40d7a3660a89ecaf32466ef97f5d3d58503b9699de785895a96fdbaaf"
     "43b1cd7f598ece23881b00e3ed0306887b0c785e27e8ad3f8223207104725dd4"},
    {"SP 800-38A F.1.3", "AES", "ECB", KEY192, "", SP38A_PT,
     "bd334f1d6e45f25ff712a214571fa5cc974104846d0ad3ad7734ecb3ecee4eef"
     "ef7afd2270e2e60adce0ba2face6444e9a4b41ba738d6c72fb16691603c18e0e"},
    {"SP 800-38A F.1.5", "AES", "ECB", KEY256, "", SP38A_PT,
     "f3eed1bdb5d2a03c064b5a7e3db181f8591ccb10d410ed26dc5ba74a31362870"
     "b6ed21b99ca6f4f9f153e7b1beafed1d23304b7a39f9f3ff067d8d8f9e24ecc7"},
    {"SP 800-38A F.2.1", "AES", "CBC", KEY128, IV16, SP38A_PT,
     "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
     "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7"},
    {"SP 800-38A F.2.3", "AES", "CBC", KEY192, IV16, SP38A_PT,
     "4f021db243bc633d7178183a9fa071e8b4d9ada9ad7dedf4e5e738763f69145a"
     "571b242012fb7ae07fa9baac3df102e008b0e27988598881d920a9e64f5615cd"},
    {"SP 800-38A F.2.5", "AES", "CBC", KEY256, IV16, SP38A_PT,
     "f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d"
     "39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b"},
    {"SP 800-38A F.3.7", "AES", "CFB8", KEY128, IV16, SP38A_PT8,
     "3b79424c9c0dd436bace9e0ed4586a4f32b9"},
    {"SP 800-38A F.3.9", "AES", "CFB8", KEY192, IV16, SP38A_PT8,
     "cda2521ef0a905ca44cd057cbf0d47a0678a"},
    {"SP 800-38A F.3.11", "AES", "CFB8", KEY256, IV16, SP38A_PT8,
     "dc1f1a8520a64db55fcc8ac554844e889700"},
    {"SP 800-38A F.3.13", "AES", "CFB", KEY128, IV16, SP38A_PT,
     "3b3fd92eb72dad20333449f8e83cfb4ac8a64537a0b3a93fcde3cdad9f1ce58b"
     "26751f67a3cbb140b1808cf187a4f4dfc04b05357c5d1c0eeac4c66f9ff7f2e6"},
    {"SP 800-38A F.3.15", "AES", "CFB", KEY192, IV16, SP38A_PT,
     "cdc80d6fddf18cab34c25909c99a417467ce7f7f81173621961a2b70171d3d7a"
     "2e1e8a1dd59b88b1c8e60fed1efac4c9c05f9f9ca9834fa042ae8fba584b09ff"},
    {"SP 800-38A F.3.17", "AES", "CFB", KEY256, IV16, SP38A_PT,
     "dc7e84bfda79164b7ecd8486985d386039ffed143b28b1c832113c6331e5407b"
     "df10132415e54b92a13ed0a8267ae2f975a385741ab9cef82031623d55b1e471"},
    {"SP 800-38A F.4.1", "AES", "OFB", KEY128, IV16, SP38A_PT,
     "3b3fd92eb72dad20333449f8e83cfb4a7789508d16918f03f53c52dac54ed825"
     "9740051e9c5fecf64344f7a82260edcc304c6528f659c77866a510d9c1d6ae5e"},
    {"SP 800-38A F.4.3", "AES", "OFB", KEY192, IV16, SP38A_PT,
     "cdc80d6fddf18cab34c25909c99a4174fcc28b8d4c63837c09e81700c1100401"
     "8d9a9aeac0f6596f559c6d4daf59a5f26d9f200857ca6c3e9cac524bd9acc92a"},
    {"SP 800-38A F.4.5", "AES", "OFB", KEY256, IV16, SP38A_PT,
     "dc7e84bfda79164b7ecd8486985d38604febdc6740d20b3ac88f6ad82a4fb08d"
     "71ab47a086e86eedf39d1c5bba97c4080126141d67f37be8538f5a8be740e484"},
    {"SP 800-38A F.5.1", "AES", "CTR", KEY128, CTR16, SP38A_PT,
     "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"
     "5ae4df3edbd5d35e5b4f09020db03eab1e031dda2fbe03d1792170a0f3009cee"},
    {"SP 800-38A F.5.3", "AES", "CTR", KEY192, CTR16, SP38A_PT,
     "1abc932417521ca24f2b0459fe7e6e0b090339ec0aa6faefd5ccc2c6f4ce8e94"
     "1e36b26bd1ebc670d1bd1d665620abf74f78a7f6d29809585a97daec58c6b050"},
    {"SP 800-38A F.5.5", "AES", "CTR", KEY256, CTR16, SP38A_PT,
     "601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c5"
     "2b0930daa23de94ce87017ba2d84988ddfc9c58db67aada613c2dd08457941a6"},
    {"RFC 3686 test vector 1", "AES", "CTR", "ae6852f8121067cc4bf7a5765577f39e",
     "00000030000000000000000000000001", "53696e676c6520626c6f636b206d7367",
     "e4095d4fb7a7b3792d6175a3261311b8"},
    {"RFC 3686 test vector 3", "AES", "CTR", "7691be035e5020a8ac6e618529f9a0dc",
     "00e0017b27777f3f4a1786f000000001",
     "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20212223",
     "c1cf48a89f2ffdd9cf4652e9efdb72d74540a42bde6d7836d59a5ceaaef3105325b2072f"},
    {"CCRegression CommonCryptoSymCTR.c, roll over", "AES", "CTR", IV16,
     "ffffffffffffffffffffffffffffffff",
     "0000000000000000000000000000000000000000000000000000000000000000",
     "3c441f32ce07822364d7a2990e50bb1325d4e948bd5e1296afc0bf87095a7248"},
    {"FIPS 81 table B1", "DES", "ECB", "0123456789abcdef", "", NOW24,
     "3fa40e8a984d48156a271787ab8883f9893d51ec4b563b53"},
    {"FIPS 81 table C1", "DES", "CBC", "0123456789abcdef", "1234567890abcdef", NOW24,
     "e5c7cdde872bf27c43e934008c389c0f683788499a7c05f6"},
    {"FIPS 81 table D3", "DES", "CFB", "0123456789abcdef", "1234567890abcdef", NOW24,
     "f3096249c7f46e51a69e839b1a92f78403467133898ea622"},
    {"FIPS 81 table D2", "DES", "CFB8", "0123456789abcdef", "1234567890abcdef",
     "4e6f77206973207468", "f31fda07011462ee18"},
    {"FIPS 81 table E1", "DES", "OFB", "0123456789abcdef", "1234567890abcdef", NOW24,
     "f3096249c7f46e5135f24a242eeb3d3f3d6d5be3255af8c3"},
    {"SP 800-67 B.1", "3DES", "ECB", "0123456789abcdef23456789abcdef01456789abcdef0123", "",
     "5468652071756663", "a826fd8ce53b855f"},
    {"RFC 2144 B.1", "CAST", "ECB", "0123456712345678234567893456789a", "", "0123456789abcdef",
     "238b4fe5847e44b2"},
    {"RFC 2144 B.1", "CAST", "ECB", "01234567123456782345", "", "0123456789abcdef",
     "eb6a711a2c02271b"},
    {"RFC 2144 B.1", "CAST", "ECB", "0123456712", "", "0123456789abcdef", "7ac816d16e9b302e"},
    {"RFC 2268 section 5", "RC2", "ECB", "ffffffffffffffff", "", "ffffffffffffffff",
     "278b27e42e2f0d49"},
    {"RFC 2268 section 5", "RC2", "ECB", "3000000000000000", "", "1000000000000001",
     "30649edf9be7d2c2"},
    {"RFC 2268 section 5", "RC2", "ECB", "88bca90e90875a7f0f79c384627bafb2", "", "0000000000000000",
     "2269552ab0f85ca6"},
    {"Schneier's Blowfish vectors", "BLOWFISH", "ECB", "0123456789abcdef", "", "1111111111111111",
     "61f9c3802281b096"},
    {"Schneier's Blowfish vectors", "BLOWFISH", "ECB", "fedcba9876543210", "", "0123456789abcdef",
     "0aceab0fc6a0a28d"},
    {"Schneier's Blowfish vectors", "BLOWFISH", "CFB", "0123456789abcdeff0e1d2c3b4a59687",
     "fedcba9876543210", NOW29, "e73214a2822139caf26ecf6d2eb9e76e3da3de04d1517200519d57a6c3"},
    {"Schneier's Blowfish vectors", "BLOWFISH", "OFB", "0123456789abcdeff0e1d2c3b4a59687",
     "fedcba9876543210", NOW29, "e73214a2822139ca62b343cc5b65587310dd908d0c241b2263c2cf80da"},
    {"RFC 6229, 40-bit key", "RC4", "OFB", "0102030405", "",
     "0000000000000000000000000000000000000000000000000000000000000000",
     "b2396305f03dc027ccc3524a0a1118a86982944f18fc82d589c403a47a0d0919"},
};

static void vectors(void)
{
    static const uint8_t zero[16];

    for (size_t i = 0; i < COUNT(published); i++) {
        const struct vector *v = &published[i];
        const size_t cipher = cipher_named(v->cipher);
        const size_t mode = mode_named(v->mode);
        uint8_t key[64], iv[16] = {0}, in[80], want[80], got[80];
        const size_t key_len = unhex(v->key, key);
        const size_t len = unhex(v->plain, in);
        char what[96];

        unhex(v->iv, iv);
        unhex(v->crypted, want);
        snprintf(what, sizeof(what), "%s %s-%s", v->source, v->cipher, v->mode);
        for (int direction = ENCRYPT; direction <= DECRYPT; direction++) {
            const uint8_t *from = direction == ENCRYPT ? in : want;
            const uint8_t *to = direction == ENCRYPT ? want : in;
            struct cryptor c;
            int rc = open_cryptor(&c, cipher, mode, direction, key, key_len,
                                  v->iv[0] != 0 ? iv : zero, NULL);

            memset(got, 0, sizeof(got));
            rc |= step(&c, from, got, len);
            check(rc == 0 && memcmp(got, to, len) == 0, what,
                  direction == ENCRYPT ? "encrypt" : "decrypt");
            close_cryptor(&c);
        }
    }
}

/* ------------------------------------------- the other implementations */

struct sums {
    const struct ccdigest_info *di;
    ccdigest_ctx_t ctx;
};

static uint8_t text[MAX_TEXT], crypted[MAX_TEXT], other[MAX_TEXT], aad[MAX_AAD];

/* One message of a mode without a tag: whole, in pieces, in place, and back. */
static int plain_message(size_t cipher, size_t mode, struct generator *pieces, const uint8_t *key,
                         size_t key_len, const uint8_t *iv, size_t len)
{
    struct cryptor c;
    int good;

    good = open_cryptor(&c, cipher, mode, ENCRYPT, key, key_len, iv, NULL) == 0;
    good &= step(&c, text, crypted, len) == 0;
    close_cryptor(&c);

    good &= open_cryptor(&c, cipher, mode, ENCRYPT, key, key_len, iv, NULL) == 0;
    memcpy(other, text, len);
    good &= steps(&c, pieces, other, other, len) == 0;
    good &= memcmp(other, crypted, len) == 0;
    close_cryptor(&c);

    good &= open_cryptor(&c, cipher, mode, DECRYPT, key, key_len, iv, NULL) == 0;
    good &= steps(&c, pieces, other, other, len) == 0;
    good &= memcmp(other, text, len) == 0;
    close_cryptor(&c);

    good &= open_cryptor(&c, cipher, mode, DECRYPT, key, key_len, iv, NULL) == 0;
    memset(other, 0, len);
    good &= step(&c, crypted, other, len) == 0;
    good &= memcmp(other, text, len) == 0;
    close_cryptor(&c);
    return good;
}

static int xts_message(const uint8_t *key, const uint8_t *tweak_key, size_t key_len,
                       const uint8_t *tweak, size_t len)
{
    struct cryptor e, d;
    int good;

    good = open_cryptor(&e, 0, XTS, ENCRYPT, key, key_len, NULL, tweak_key) == 0;
    good &= open_cryptor(&d, 0, XTS, DECRYPT, key, key_len, NULL, tweak_key) == 0;
    good &= e.thunks->mode_encrypt_tweaked(e.object, text, len, crypted, tweak, e.ctx) == 0;
    memcpy(other, text, len);
    good &= e.thunks->mode_encrypt_tweaked(e.object, other, len, other, tweak, e.ctx) == 0;
    good &= memcmp(other, crypted, len) == 0;
    good &= d.thunks->mode_decrypt_tweaked(d.object, other, len, other, tweak, d.ctx) == 0;
    good &= memcmp(other, text, len) == 0;
    close_cryptor(&e);
    close_cryptor(&d);
    return good;
}

/* GCM as CommonCryptorGCM.c drives it. On decryption `tag` is the received one.
 */
static int gcm_run(int direction, struct generator *pieces, const uint8_t *key, size_t key_len,
                   const uint8_t *iv, size_t iv_len, size_t aad_len, const uint8_t *in,
                   uint8_t *out, size_t len, uint8_t *tag, size_t tag_len)
{
    struct cryptor c;
    const size_t cut = pieces != NULL && aad_len != 0 ? below(pieces, aad_len) : aad_len;
    int rc = open_cryptor(&c, 0, GCM, direction, key, key_len, NULL, NULL);

    rc |= c.thunks->mode_setiv(c.object, iv, (uint32_t)iv_len, c.ctx);
    rc |= ccgcm_aad(c.object.gcm, c.ctx.gcm, cut, aad);
    rc |= ccgcm_aad(c.object.gcm, c.ctx.gcm, aad_len - cut, aad + cut);
    rc |= pieces != NULL ? steps(&c, pieces, in, out, len) : step(&c, in, out, len);
    if (rc == 0) {
        rc = ccgcm_finalize(c.object.gcm, c.ctx.gcm, tag_len, tag);
    }
    close_cryptor(&c);
    return rc;
}

/* CCM as CCCryptorAddParameter() and CCCryptorFinal() drive it. */
static int ccm_run(int direction, struct generator *pieces, const uint8_t *key, size_t key_len,
                   const uint8_t *iv, size_t iv_len, size_t aad_len, const uint8_t *in,
                   uint8_t *out, size_t len, uint8_t *tag, size_t tag_len)
{
    struct cryptor c;
    const size_t cut = pieces != NULL && aad_len != 0 ? below(pieces, aad_len) : aad_len;
    int rc = open_cryptor(&c, 0, CCM, direction, key, key_len, NULL, NULL);
    ccccm_nonce *nonce = (ccccm_nonce *)&c.ctx.ccm->nonce;

    rc |= ccccm_set_iv(c.object.ccm, &c.ctx.ccm->ccm, nonce, iv_len, iv, tag_len, aad_len, len);
    rc |= ccccm_cbcmac(c.object.ccm, &c.ctx.ccm->ccm, nonce, cut, aad);
    rc |= ccccm_cbcmac(c.object.ccm, &c.ctx.ccm->ccm, nonce, aad_len - cut, aad + cut);
    rc |= pieces != NULL ? steps(&c, pieces, in, out, len) : step(&c, in, out, len);
    rc |= c.thunks->mode_done(c.object, c.ctx);
    if (c.ctx.ccm->mac_size != tag_len) {
        rc = -1;
    }
    else {
        memcpy(tag, c.ctx.ccm->mac, tag_len);
    }
    close_cryptor(&c);
    return rc;
}

typedef int (*aead_run)(int, struct generator *, const uint8_t *, size_t, const uint8_t *, size_t,
                        size_t, const uint8_t *, uint8_t *, size_t, uint8_t *, size_t);

static int aead_message(aead_run run, struct generator *pieces, const uint8_t *key, size_t key_len,
                        const uint8_t *iv, size_t iv_len, size_t aad_len, size_t len, uint8_t *tag,
                        size_t tag_len)
{
    uint8_t again[16];
    int good;

    good = run(ENCRYPT, NULL, key, key_len, iv, iv_len, aad_len, text, crypted, len, tag,
               tag_len) == 0;
    memcpy(other, text, len);
    good &= run(ENCRYPT, pieces, key, key_len, iv, iv_len, aad_len, other, other, len, again,
                tag_len) == 0;
    good &= memcmp(other, crypted, len) == 0 && memcmp(again, tag, tag_len) == 0;
    good &= run(DECRYPT, pieces, key, key_len, iv, iv_len, aad_len, other, other, len, again,
                tag_len) == 0;
    good &= memcmp(other, text, len) == 0 && memcmp(again, tag, tag_len) == 0;
    return good;
}

static size_t stream_length(size_t i)
{
    static const size_t longer[] = {63, 64, 65, 127, 128, 129, 255, 256, 257, 1000, 4111};

    return i < 50 ? i : longer[i - 50];
}

static size_t block_count(size_t i)
{
    static const size_t longer[] = {31, 32, 33, 64, 65, 256};

    return i < 20 ? i : longer[i - 20];
}

static size_t xts_length(size_t i)
{
    static const size_t longer[] = {127, 128, 129, 143, 255, 256, 257, 511, 512, 4096, 4111};

    return i < 50 ? 16 + i : longer[i - 50];
}

/* The messages of one row of answers.h, in the order answers.py draws them. */
static int sweep_row(const struct answer *row, uint64_t seed, uint8_t sha256[32])
{
    const struct ccdigest_info *di = ccsha256_di();
    const size_t cipher = cipher_named(row->cipher);
    const size_t mode = mode_named(row->mode);
    const size_t block = ciphers[cipher].block;
    struct generator g = {seed * 0x9e3779b97f4a7c15ULL};
    struct generator pieces = {0x2545f4914f6cdd1dULL};
    size_t messages = 61;
    int good = 1;

    ccdigest_di_decl(di, sum);
    ccdigest_init(di, sum);
    if (mode == ECB || mode == CBC) {
        messages = 26;
    }
    for (size_t i = 0; i < messages; i++) {
        uint8_t key[512], tweak_key[32], iv[64] = {0}, tag[16];
        size_t len = stream_length(i);
        size_t iv_len = block;
        size_t aad_len = 0;
        size_t tag_len = 0;

        if (mode == ECB || mode == CBC) {
            len = block_count(i) * block;
        }
        else if (mode == XTS) {
            len = xts_length(i);
        }
        draw(&g, key, row->key_len);
        switch (mode) {
        case XTS:
            draw(&g, tweak_key, row->key_len);
            break;
        case GCM:
            iv_len = i % 2 == 0 ? 12 : 1 + below(&g, 64);
            tag_len = 16;
            break;
        case CCM:
            iv_len = 7 + i % 7;
            tag_len = 4 + 2 * (i / 7 % 7);
            break;
        default:
            break;
        }
        if (block > 1) {
            draw(&g, iv, iv_len);
        }
        if (mode == CTR && block >= 8 && i % 2 == 1) {
            memset(iv + block - 8, 0xff, 7);
        }
        if (tag_len != 0) {
            aad_len = mode == CCM && len == 1000 ? 65300 : below(&g, 70);
            draw(&g, aad, aad_len);
        }
        draw(&g, text, len);
        switch (mode) {
        case XTS:
            good &= xts_message(key, tweak_key, row->key_len, iv, len);
            break;
        case GCM:
        case CCM:
            good &= aead_message(mode == GCM ? gcm_run : ccm_run, &pieces, key, row->key_len, iv,
                                 iv_len, aad_len, len, tag, tag_len);
            break;
        default:
            good &= plain_message(cipher, mode, &pieces, key, row->key_len, iv, len);
            break;
        }
        ccdigest_update(di, sum, len, crypted);
        ccdigest_update(di, sum, tag_len, tag);
    }
    ccdigest_final(di, sum, sha256);
    return good;
}

static void sweep(void)
{
    const char *seed = getenv("SWEEP_SEED");
    unsigned char seen[CC_SUPPORTED_CIPHERS][MODES] = {{0}};

    for (size_t i = 0; i < COUNT(answers); i++) {
        const struct answer *row = &answers[i];
        uint8_t got[32];
        char hex[65], what[64];
        const int good = sweep_row(row, seed != NULL ? strtoull(seed, NULL, 10) : 1, got);

        for (size_t j = 0; j < sizeof(got); j++) {
            snprintf(hex + 2 * j, 3, "%02x", got[j]);
        }
        snprintf(what, sizeof(what), "%s-%s, %zu-byte keys", row->cipher, row->mode, row->key_len);
        check(good, what, "split, in place and decrypted");
        if (seed != NULL) {
            printf("    {\"%s\", \"%s\", %zu, \"%s\"},\n", row->cipher, row->mode, row->key_len,
                   hex);
        }
        else {
            check(strcmp(hex, row->sha256) == 0, what, "the other implementations' answer");
        }
        seen[cipher_named(row->cipher)][mode_named(row->mode)] = 1;
    }
    /* Nothing in the table that has a mode goes without an answer. */
    for (size_t cipher = 0; cipher < CC_SUPPORTED_CIPHERS; cipher++) {
        for (size_t mode = 0; mode < MODES; mode++) {
            for (int direction = ENCRYPT; direction <= DECRYPT; direction++) {
                const int there = lookup(cipher, mode, direction).ecb != NULL;

                check(there == seen[cipher][mode], ciphers[cipher].name, modes[mode].name);
            }
        }
    }
}

/* --------------------------------------------- what else the callers need */

/* CommonCryptor.c takes a block size of 1 to mean a stream, and refuses
 * CCCryptorGetIV() and pads nothing for it. */
static void sizes(void)
{
    for (size_t cipher = 0; cipher < CC_SUPPORTED_CIPHERS; cipher++) {
        for (size_t mode = 0; mode < MODES; mode++) {
            const corecryptoMode object = lookup(cipher, mode, ENCRYPT);
            const int whole = mode == ECB || mode == CBC || mode == XTS;

            if (object.ecb == NULL) {
                continue;
            }
            check(modes[mode].thunks->mode_get_block_size(object) ==
                      (whole ? ciphers[cipher].block : 1),
                  ciphers[cipher].name, "block size");
            if (mode == CTR) {
                check(object.ctr->ecb_block_size == ciphers[cipher].block, ciphers[cipher].name,
                      "CTR cipher block size");
            }
        }
    }
}

static void ivs(void)
{
    static const uint8_t key[24] = "0123456789abcdefghijklmn";
    static const size_t key_lens[CC_SUPPORTED_CIPHERS] = {16, 8, 24, 16, 16, 16, 16};
    struct generator g = {77};

    for (size_t cipher = 0; cipher < CC_SUPPORTED_CIPHERS; cipher++) {
        const size_t block = ciphers[cipher].block;
        uint8_t iv[16], got[16], first[48], second[48], data[48];
        uint32_t len = 3;
        struct cryptor c;
        int good;

        if (block == 1) {
            continue;
        }
        draw(&g, iv, sizeof(iv));
        draw(&g, data, sizeof(data));

        /* The CBC chain is the last ciphertext block, and can be set back. */
        good = open_cryptor(&c, cipher, CBC, ENCRYPT, key, key_lens[cipher], iv, NULL) == 0;
        good &= c.thunks->mode_getiv(c.object, got, &len, c.ctx) != 0 && len == block;
        good &=
            c.thunks->mode_getiv(c.object, got, &len, c.ctx) == 0 && memcmp(got, iv, block) == 0;
        good &= step(&c, data, first, sizeof(data)) == 0;
        good &= c.thunks->mode_getiv(c.object, got, &len, c.ctx) == 0 &&
                memcmp(got, first + sizeof(first) - block, block) == 0;
        good &= c.thunks->mode_setiv(c.object, iv, (uint32_t)block - 1, c.ctx) != 0;
        good &= c.thunks->mode_setiv(c.object, iv, (uint32_t)block, c.ctx) == 0;
        good &= step(&c, data, second, sizeof(data)) == 0;
        check(good && memcmp(first, second, sizeof(first)) == 0, ciphers[cipher].name,
              "CBC get and set IV");
        close_cryptor(&c);

        /* A new counter also drops what is left of the old keystream block. */
        good = open_cryptor(&c, cipher, CTR, ENCRYPT, key, key_lens[cipher], iv, NULL) == 0;
        good &= step(&c, data, first, 21) == 0;
        good &= c.thunks->mode_setiv(c.object, iv, (uint32_t)block + 1, c.ctx) != 0;
        good &= c.thunks->mode_setiv(c.object, iv, (uint32_t)block, c.ctx) == 0;
        good &= step(&c, data, second, 21) == 0;
        check(good && memcmp(first, second, 21) == 0, ciphers[cipher].name, "CTR set IV");
        close_cryptor(&c);
    }
}

/* A key of a length the cipher does not have is an error, not another cipher. */
static void key_lengths(void)
{
    static const struct {
        const char *cipher;
        size_t bad[4];
        size_t good[4];
    } cases[] = {
        {"AES", {0, 15, 17, 33}, {16, 24, 32, 16}},   {"DES", {0, 7, 9, 16}, {8, 8, 8, 8}},
        {"3DES", {0, 8, 16, 25}, {24, 24, 24, 24}},   {"CAST", {0, 4, 17, 32}, {5, 10, 11, 16}},
        {"RC2", {0, 129, 200, 256}, {1, 7, 64, 128}}, {"BLOWFISH", {0, 3, 57, 128}, {4, 8, 55, 56}},
    };
    static const uint8_t key[256], iv[16];

    for (size_t i = 0; i < COUNT(cases); i++) {
        const size_t cipher = cipher_named(cases[i].cipher);

        for (size_t mode = 0; mode < MODES; mode++) {
            int good = 1;

            if (lookup(cipher, mode, ENCRYPT).ecb == NULL) {
                continue;
            }
            for (int direction = ENCRYPT; direction <= DECRYPT; direction++) {
                for (size_t k = 0; k < 4; k++) {
                    /* Unequal, so that XTS has nothing else to report. */
                    static const uint8_t tweak_key[256] = {1};
                    struct cryptor c;

                    good &= open_cryptor(&c, cipher, mode, direction, key, cases[i].bad[k], iv,
                                         tweak_key) != 0;
                    close_cryptor(&c);
                    if (mode == XTS && cases[i].good[k] == 24) {
                        continue;
                    }
                    good &= open_cryptor(&c, cipher, mode, direction, key, cases[i].good[k], iv,
                                         tweak_key) == 0;
                    close_cryptor(&c);
                }
            }
            check(good, cases[i].cipher, modes[mode].name);
        }
    }
}

/* RFC 5652 section 6.3 through the padding descriptors, for each cipher. */
static void padding(void)
{
    static const uint8_t key[24] = "nmlkjihgfedcba9876543210";
    static const size_t key_lens[CC_SUPPORTED_CIPHERS] = {16, 8, 24, 16, 16, 16, 16};
    static const uint8_t iv[16] = "0123456789abcde";
    struct generator g = {99};

    for (size_t cipher = 0; cipher < CC_SUPPORTED_CIPHERS; cipher++) {
        const size_t block = ciphers[cipher].block;

        if (block == 1) {
            continue;
        }
        for (size_t mode = ECB; mode <= CBC; mode++) {
            const cc2CCPaddingDescriptor *pad = mode == CBC ? &ccpkcs7_pad : &ccpkcs7_ecb_pad;
            int good = 1;

            for (size_t len = 0; len < block; len++) {
                uint8_t data[16], sealed[16], opened[16];
                struct cryptor e, d;
                size_t moved = 0;

                draw(&g, data, sizeof(data));
                good &=
                    open_cryptor(&e, cipher, mode, ENCRYPT, key, key_lens[cipher], iv, NULL) == 0;
                good &=
                    open_cryptor(&d, cipher, mode, DECRYPT, key, key_lens[cipher], iv, NULL) == 0;
                good &=
                    pad->encrypt_pad(e.ctx, e.thunks, e.object, data, len, sealed, &moved) == 0 &&
                    moved == block;
                good &= step(&d, sealed, opened, block) == 0;
                good &= memcmp(opened, data, len) == 0;
                for (size_t i = len; i < block; i++) {
                    good &= opened[i] == block - len;
                }
                if (mode == CBC) {
                    good &= d.thunks->mode_setiv(d.object, iv, (uint32_t)block, d.ctx) == 0;
                }
                good &= pad->decrypt_pad(d.ctx, d.thunks, d.object, sealed, block, opened,
                                         &moved) == 0 &&
                        moved == len;
                good &= memcmp(opened, data, len) == 0;
                close_cryptor(&e);
                close_cryptor(&d);
            }
            check(good, ciphers[cipher].name, mode == CBC ? "CBC PKCS7" : "ECB PKCS7");
        }

        /* Ciphertext stealing over one to three blocks: CBC with the last two
         * blocks swapped and cut (RFC 3962 section 5), and the chain left at the
         * last whole ciphertext block. */
        {
            int good = 1;

            for (size_t len = block + 1; len <= 3 * block; len++) {
                const size_t tail = (len - 1) % block + 1;
                const size_t head = len - tail - block;
                uint8_t data[48] = {0}, want[48], sealed[48], opened[48], chain[16];
                uint8_t swapped[48];
                uint32_t chain_len = sizeof(chain);
                struct cryptor e, d, plain;
                size_t moved = 0;

                draw(&g, data, len);
                good &= open_cryptor(&plain, cipher, CBC, ENCRYPT, key, key_lens[cipher], iv,
                                     NULL) == 0;
                good &=
                    open_cryptor(&e, cipher, CBC, ENCRYPT, key, key_lens[cipher], iv, NULL) == 0;
                good &=
                    open_cryptor(&d, cipher, CBC, DECRYPT, key, key_lens[cipher], iv, NULL) == 0;
                good &= step(&plain, data, want, head + 2 * block) == 0;
                memcpy(swapped, want, head);
                memcpy(swapped + head, want + head + block, block);
                memcpy(swapped + head + block, want + head, tail);

                good &= cccts3_pad.encrypt_pad(e.ctx, e.thunks, e.object, data, len, sealed,
                                               &moved) == 0 &&
                        moved == len;
                good &= memcmp(sealed, swapped, len) == 0;
                good &= e.thunks->mode_getiv(e.object, chain, &chain_len, e.ctx) == 0 &&
                        memcmp(chain, want + head + block, block) == 0;
                memcpy(opened, sealed, len);
                good &= cccts3_pad.decrypt_pad(d.ctx, d.thunks, d.object, opened, len, opened,
                                               &moved) == 0 &&
                        moved == len;
                good &= memcmp(opened, data, len) == 0;
                good &= d.thunks->mode_getiv(d.object, chain, &chain_len, d.ctx) == 0 &&
                        memcmp(chain, want + head + block, block) == 0;
                close_cryptor(&plain);
                close_cryptor(&e);
                close_cryptor(&d);
            }
            check(good, ciphers[cipher].name, "CBC-CS3");
        }
    }
}

/* Two equal XTS keys are reported and work: IEEE 1619 vector 1 has them, and
 * CCCryptorCreate() goes on after the error. */
static void xts_equal_keys(void)
{
    static const uint8_t key[16], data[32], tweak[16];
    uint8_t want[32], got[32];
    struct cryptor c;

    unhex("917cf69ebd68b2ec9b9fe9a3eadda692cd43d2f59598ed858c02c2652fbf922e", want);
    check(open_cryptor(&c, 0, XTS, ENCRYPT, key, sizeof(key), NULL, key) != 0, "XTS",
          "equal keys are reported");
    check(c.thunks->mode_encrypt_tweaked(c.object, data, sizeof(data), got, tweak, c.ctx) == 0 &&
              memcmp(got, want, sizeof(want)) == 0,
          "XTS", "IEEE 1619-2007 vector 1");
    close_cryptor(&c);
}

/* A tag that does not match: an error, and the computed tag in its place. */
static void gcm_tags(void)
{
    static const uint8_t key[16], iv[12];
    uint8_t tag[16], bad[16];

    draw(&(struct generator){5}, text, 100);
    check(gcm_run(ENCRYPT, NULL, key, 16, iv, 12, 7, text, crypted, 100, tag, 16) == 0, "GCM",
          "encrypt");
    for (size_t len = 1; len <= 16; len++) {
        int good;

        memcpy(bad, tag, sizeof(bad));
        if (len < 8) {
            /* Under 64 bits nothing is compared: CCCryptorGCMFinalize() asks for
               8 bytes at least, and the mode holds the same line. */
            good = gcm_run(DECRYPT, NULL, key, 16, iv, 12, 7, crypted, other, 100, bad, len) ==
                   CCERR_PARAMETER;
            check(good, "GCM", "a tag under 64 bits is refused");
            continue;
        }
        good = gcm_run(DECRYPT, NULL, key, 16, iv, 12, 7, crypted, other, 100, bad, len) == 0;
        bad[len - 1] ^= 0x80;
        good &= gcm_run(DECRYPT, NULL, key, 16, iv, 12, 7, crypted, other, 100, bad, len) ==
                CCMODE_INTEGRITY_FAILURE;
        good &= memcmp(bad, tag, len) == 0;
        check(good, "GCM", "a truncated tag, right and wrong");
    }
    check(ccgcm_one_shot(ccaes_gcm_decrypt_mode(), 16, key, 12, iv, 7, aad, 100, crypted, other, 16,
                         memcpy(bad, iv, 12)) != 0,
          "GCM", "one shot refuses a wrong tag");
    for (size_t i = 0; i < 100; i++) {
        if (other[i] != 0) {
            check(0, "GCM", "plaintext left behind after a wrong tag");
            break;
        }
    }
    /* The legacy call takes no IV at all: H and the tag mask are both E(0). */
    check(gcm_run(ENCRYPT, NULL, key, 16, iv, 0, 0, text, crypted, 0, tag, 16) == 0 &&
              unhex("66e94bd4ef8a2c3b884cfa59ca342b2e", bad) == 16 && memcmp(tag, bad, 16) == 0,
          "GCM", "CCRegression CommonCryptoSymGCM.c, empty IV");
}

/* CCM binds the message to the lengths declared before it: anything else has to
 * end without a tag. */
static void ccm_lengths(void)
{
    static const uint8_t key[16], iv[13];
    static const struct {
        const char *what;
        size_t aad_len, data_len; /* declared */
        size_t aad_given, data_given;
    } cases[] = {
        {"too little associated data", 10, 20, 9, 20},
        {"too much associated data", 10, 20, 11, 20},
        {"no associated data where some was declared", 10, 0, 0, 0},
        {"too little text", 10, 20, 10, 19},
        {"too much text", 10, 20, 10, 21},
        {"text where none was declared", 0, 0, 0, 1},
    };

    for (size_t i = 0; i < COUNT(cases); i++) {
        struct cryptor c;
        ccccm_nonce *nonce;
        int rc = open_cryptor(&c, 0, CCM, ENCRYPT, key, 16, NULL, NULL);
        int refused = 0;

        nonce = (ccccm_nonce *)&c.ctx.ccm->nonce;
        rc |= ccccm_set_iv(c.object.ccm, &c.ctx.ccm->ccm, nonce, 13, iv, 8, cases[i].aad_len,
                           cases[i].data_len);
        refused |= ccccm_cbcmac(c.object.ccm, &c.ctx.ccm->ccm, nonce, cases[i].aad_given, aad);
        refused |= step(&c, text, other, cases[i].data_given);
        c.thunks->mode_done(c.object, c.ctx);
        check(rc == 0 && c.ctx.ccm->mac_size == 0, "CCM", cases[i].what);
        check(cases[i].data_given < cases[i].data_len || cases[i].aad_len == 10 || refused != 0,
              "CCM", "the call that broke the promise says so");

        /* The context itself is good for the next message. */
        rc = ccccm_set_iv(c.object.ccm, &c.ctx.ccm->ccm, nonce, 13, iv, 8, 0, 0);
        c.thunks->mode_done(c.object, c.ctx);
        check(rc == 0 && c.ctx.ccm->mac_size == 8, "CCM", "a message after a refused one");
        check(step(&c, text, other, 1) == CCMODE_INVALID_CALL_SEQUENCE, "CCM",
              "no text after the tag");
        close_cryptor(&c);
    }
    {
        static const struct {
            size_t nonce_len, tag_len, data_len;
        } bad[] = {{6, 8, 0},   {14, 8, 0}, {13, 2, 0},     {13, 5, 0},
                   {13, 18, 0}, {13, 0, 0}, {13, 8, 65536}, {12, 8, (size_t)1 << 24}};
        struct cryptor c;
        int good = open_cryptor(&c, 0, CCM, ENCRYPT, key, 16, NULL, NULL) == 0;
        ccccm_nonce *nonce = (ccccm_nonce *)&c.ctx.ccm->nonce;

        for (size_t i = 0; i < COUNT(bad); i++) {
            static const uint8_t long_iv[16];

            good &= ccccm_set_iv(c.object.ccm, &c.ctx.ccm->ccm, nonce, bad[i].nonce_len, long_iv,
                                 bad[i].tag_len, 0, bad[i].data_len) != 0;
        }
        check(good, "CCM", "nonce, tag and text lengths the standard does not have");
        close_cryptor(&c);
    }
}

int main(void)
{
    if (getenv("SWEEP_SEED") != NULL) {
        sweep();
        return failed != 0;
    }
    vectors();
    sweep();
    sizes();
    ivs();
    key_lengths();
    padding();
    xts_equal_keys();
    gcm_tags();
    ccm_lengths();
    printf("commoncrypto bridge: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
