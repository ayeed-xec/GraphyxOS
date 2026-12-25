/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HPKE (RFC 9180) in Kernel/libcc_kext: DHKEM(X25519, HKDF-SHA256),
 * HKDF-SHA256 and AES-128-GCM, base and PSK mode.
 *
 * The expected values are RFC 9180's own: Appendix A.1.1 (base) and A.1.2
 * (PSK). Every stage is pinned rather than only the end result, so a wrong
 * key schedule cannot hide behind a matching ciphertext: the KEM
 * encapsulation and decapsulation, the key schedule context, secret, key,
 * base_nonce, and the first AEAD ciphertext with its tag.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/cccurve25519.h>
#include <corecrypto/cchpke.h>

#define EXPECTED_CHECKS 52

static int failed;
static int passed;

static void expect(int condition, const char *what)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: failed\n", what);
        failed++;
    }
}

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

/* Compare bytes against an RFC hex string, and say which way it differed. */
static int matches(const unsigned char *in, size_t len, const char *want)
{
    char h[2 * 256 + 1];

    if (len > 256 || strlen(want) != 2 * len) {
        return 0;
    }
    hex(in, len, h);
    return strcmp(h, want) == 0;
}

static int unhex(const char *in, unsigned char *out, size_t len)
{
    static const char digits[] = "0123456789abcdef";

    if (strlen(in) != 2 * len) {
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        const char *high = strchr(digits, in[2 * i]);
        const char *low = strchr(digits, in[2 * i + 1]);

        if (high == NULL || low == NULL) {
            return -1;
        }
        out[i] = (unsigned char)(((size_t)(high - digits) << 4) | (size_t)(low - digits));
    }
    return 0;
}

struct kat {
    const char *info;
    const char *skEm;
    const char *pkEm;
    const char *pkRm;
    const char *skRm;
    const char *psk;
    const char *psk_id;
    const char *enc;
    const char *shared_secret;
    const char *key_schedule_context;
    const char *secret;
    const char *key;
    const char *base_nonce;
    const char *pt;
    const char *aad;
    const char *ct;
    uint8_t mode;
};

static const struct kat kat_base = {
    .mode = CCHPKE_MODE_BASE,
    .info = "4f6465206f6e2061204772656369616e2055726e",
    .skEm = "52c4a758a802cd8b936eceea314432798d5baf2d7e9235dc084ab1b9cfa2f736",
    .pkEm = "37fda3567bdbd628e88668c3c8d7e97d1d1253b6d4ea6d44c150f741f1bf4431",
    .pkRm = "3948cfe0ad1ddb695d780e59077195da6c56506b027329794ab02bca80815c4d",
    .skRm = "4612c550263fc8ad58375df3f557aac531d26850903e55a9f23f21d8534e8ac8",
    .enc = "37fda3567bdbd628e88668c3c8d7e97d1d1253b6d4ea6d44c150f741f1bf4431",
    .shared_secret = "fe0e18c9f024ce43799ae393c7e8fe8fce9d218875e8227b0187c04e7d2ea1fc",
    .key_schedule_context = "00725611c9d98c07c03f60095cd32d400d8347d45ed67097bbad50fc56da742d"
                            "07cb6cffde367bb0565ba28bb02c90744a20f5ef37f30523526106f637abb054"
                            "49",
    .secret = "12fff91991e93b48de37e7daddb52981084bd8aa64289c3788471d9a9712f397",
    .key = "4531685d41d65f03dc48f6b8302c05b0",
    .base_nonce = "56d890e5accaaf011cff4b7d",
    .pt = "4265617574792069732074727574682c20747275746820626561757479",
    .aad = "436f756e742d30",
    .ct = "f938558b5d72f1a23810b4be2ab4f84331acc02fc97babc53a52ae8218a355a9"
          "6d8770ac83d07bea87e13c512a",
};

static const struct kat kat_psk = {
    .mode = CCHPKE_MODE_PSK,
    .info = "4f6465206f6e2061204772656369616e2055726e",
    .skEm = "463426a9ffb42bb17dbe6044b9abd1d4e4d95f9041cef0e99d7824eef2b6f588",
    .pkEm = "0ad0950d9fb9588e59690b74f1237ecdf1d775cd60be2eca57af5a4b0471c91b",
    .pkRm = "9fed7e8c17387560e92cc6462a68049657246a09bfa8ade7aefe589672016366",
    .skRm = "c5eb01eb457fe6c6f57577c5413b931550a162c71a03ac8d196babbd4e5ce0fd",
    .psk = "0247fd33b913760fa1fa51e1892d9f307fbe65eb171e8132c2af18555a738b82",
    .psk_id = "456e6e796e20447572696e206172616e204d6f726961",
    .enc = "0ad0950d9fb9588e59690b74f1237ecdf1d775cd60be2eca57af5a4b0471c91b",
    .shared_secret = "727699f009ffe3c076315019c69648366b69171439bd7dd0807743bde76986cd",
    .key_schedule_context = "01e78d5cf6190d275863411ff5edd0dece5d39fa48e04eec1ed9b71be34729d1"
                            "8ccb6cffde367bb0565ba28bb02c90744a20f5ef37f30523526106f637abb054"
                            "49",
    .secret = "3728ab0b024b383b0381e432b47cced1496d2516957a76e2a9f5c8cb947afca4",
    .key = "15026dba546e3ae05836fc7de5a7bb26",
    .base_nonce = "9518635eba129d5ce0914555",
    .pt = "4265617574792069732074727574682c20747275746820626561757479",
    .aad = "436f756e742d30",
    .ct = "e52c6fed7f758d0cf7145689f21bc1be6ec9ea097fef4e959440012f4feb73fb"
          "611b946199e681f4cfc34db8ea",
};

/* One RFC appendix: the whole chain from the sender's seed to the ciphertext. */
static void run_vector(const struct kat *k, const char *name)
{
    uint8_t info[64], psk[64], psk_id[64];
    uint8_t skEm[CCX25519_KEY_SIZE], pkEm[CCX25519_KEY_SIZE];
    uint8_t pkRm[CCX25519_KEY_SIZE];
    uint8_t skRm[CCX25519_KEY_SIZE];
    uint8_t enc[CCHPKE_NENC], enc_got[CCHPKE_NENC];
    uint8_t shared[CCHPKE_NSECRET], shared_got[CCHPKE_NSECRET];
    uint8_t context_got[CCHPKE_KEY_SCHEDULE_CONTEXT_SIZE];
    uint8_t secret[CCHPKE_NSECRET], key[CCHPKE_NK], base_nonce[CCHPKE_NN];
    uint8_t pt[64], aad[32], ct[64 + CCHPKE_NT], ct_got[64 + CCHPKE_NT];
    uint8_t opened[64];
    size_t info_len = strlen(k->info) / 2;
    size_t psk_len = k->psk == NULL ? 0 : strlen(k->psk) / 2;
    size_t psk_id_len = k->psk_id == NULL ? 0 : strlen(k->psk_id) / 2;
    size_t pt_len = strlen(k->pt) / 2;
    size_t aad_len = strlen(k->aad) / 2;
    char label[96];

    if (unhex(k->info, info, info_len) != 0 || unhex(k->skEm, skEm, sizeof(skEm)) != 0 ||
        unhex(k->pkEm, pkEm, sizeof(pkEm)) != 0 || unhex(k->pkRm, pkRm, sizeof(pkRm)) != 0 ||
        unhex(k->skRm, skRm, sizeof(skRm)) != 0 || unhex(k->enc, enc, sizeof(enc)) != 0 ||
        unhex(k->shared_secret, shared, sizeof(shared)) != 0 || unhex(k->pt, pt, pt_len) != 0 ||
        unhex(k->aad, aad, aad_len) != 0 || unhex(k->ct, ct, pt_len + CCHPKE_NT) != 0 ||
        (psk_len != 0 && unhex(k->psk, psk, psk_len) != 0) ||
        (psk_id_len != 0 && unhex(k->psk_id, psk_id, psk_id_len) != 0)) {
        fprintf(stderr, "  %s: malformed hex\n", name);
        failed++;
        return;
    }

    snprintf(label, sizeof(label), "%s: encap chooses the RFC ephemeral", name);
    expect(cchpke_dhkem_encap(enc_got, shared_got, pkRm, skEm) == 0 &&
               memcmp(enc_got, enc, sizeof(enc)) == 0 && memcmp(enc_got, pkEm, sizeof(pkEm)) == 0,
           label);
    snprintf(label, sizeof(label), "%s: encap derives the RFC shared secret", name);
    expect(matches(shared_got, sizeof(shared_got), k->shared_secret), label);

    snprintf(label, sizeof(label), "%s: decap derives the RFC shared secret", name);
    expect(cchpke_dhkem_decap(shared_got, enc, skRm) == 0 &&
               matches(shared_got, sizeof(shared_got), k->shared_secret),
           label);

    snprintf(label, sizeof(label), "%s: key schedule context matches the RFC", name);
    expect(cchpke_key_schedule_context(k->mode, psk_id_len ? psk_id : NULL, psk_id_len, info,
                                       info_len, context_got) == 0 &&
               matches(context_got, sizeof(context_got), k->key_schedule_context),
           label);

    snprintf(label, sizeof(label), "%s: secret matches the RFC", name);
    expect(cchpke_key_schedule(k->mode, shared, info, info_len, psk_len ? psk : NULL, psk_len,
                               psk_id_len ? psk_id : NULL, psk_id_len, secret, key,
                               base_nonce) == 0 &&
               matches(secret, sizeof(secret), k->secret),
           label);
    snprintf(label, sizeof(label), "%s: key matches the RFC", name);
    expect(matches(key, sizeof(key), k->key), label);
    snprintf(label, sizeof(label), "%s: base nonce matches the RFC", name);
    expect(matches(base_nonce, sizeof(base_nonce), k->base_nonce), label);

    if (k->mode == CCHPKE_MODE_BASE) {
        snprintf(label, sizeof(label), "%s: seal returns the RFC ciphertext", name);
        expect(cchpke_seal(enc_got, ct_got, pt_len, pkRm, skEm, info, info_len, aad, aad_len, pt) ==
                       0 &&
                   memcmp(enc_got, enc, sizeof(enc)) == 0 &&
                   matches(ct_got, pt_len + CCHPKE_NT, k->ct),
               label);
        snprintf(label, sizeof(label), "%s: open recovers the plaintext", name);
        expect(cchpke_open(opened, pt_len, enc, skRm, info, info_len, aad, aad_len, ct) == 0 &&
                   memcmp(opened, pt, pt_len) == 0,
               label);
    }
    else {
        snprintf(label, sizeof(label), "%s: seal returns the RFC ciphertext", name);
        expect(cchpke_seal_psk(enc_got, ct_got, pt_len, pkRm, skEm, info, info_len, aad, aad_len,
                               pt, psk, psk_len, psk_id, psk_id_len) == 0 &&
                   memcmp(enc_got, enc, sizeof(enc)) == 0 &&
                   matches(ct_got, pt_len + CCHPKE_NT, k->ct),
               label);
        snprintf(label, sizeof(label), "%s: open recovers the plaintext", name);
        expect(cchpke_open_psk(opened, pt_len, enc, skRm, info, info_len, aad, aad_len, ct, psk,
                               psk_len, psk_id, psk_id_len) == 0 &&
                   memcmp(opened, pt, pt_len) == 0,
               label);
    }
}

int main(void)
{
    uint8_t info[64], aad[32], skEm[CCX25519_KEY_SIZE], pkRm[CCX25519_KEY_SIZE];
    uint8_t skRm[CCX25519_KEY_SIZE], enc[CCHPKE_NENC], ct[64 + CCHPKE_NT];
    uint8_t ct_bad[64 + CCHPKE_NT], pt[64], opened[64];
    uint8_t shared[CCHPKE_NSECRET], secret[CCHPKE_NSECRET], key[CCHPKE_NK];
    uint8_t base_nonce[CCHPKE_NN], context[CCHPKE_KEY_SCHEDULE_CONTEXT_SIZE];
    size_t info_len = strlen(kat_base.info) / 2;
    size_t aad_len = strlen(kat_base.aad) / 2;
    size_t pt_len = strlen(kat_base.pt) / 2;

    run_vector(&kat_base, "base mode");
    run_vector(&kat_psk, "PSK mode");

    /* Material for the refusal checks, from the base-mode vector. */
    (void)unhex(kat_base.info, info, info_len);
    (void)unhex(kat_base.aad, aad, aad_len);
    (void)unhex(kat_base.pt, pt, pt_len);
    (void)unhex(kat_base.skEm, skEm, sizeof(skEm));
    (void)unhex(kat_base.pkRm, pkRm, sizeof(pkRm));
    (void)unhex(kat_base.skRm, skRm, sizeof(skRm));
    (void)unhex(kat_base.enc, enc, sizeof(enc));
    (void)unhex(kat_base.ct, ct, pt_len + CCHPKE_NT);
    (void)unhex(kat_base.shared_secret, shared, sizeof(shared));

    /* A corrupted tag is refused and the plaintext buffer is cleared. */
    memcpy(ct_bad, ct, pt_len + CCHPKE_NT);
    ct_bad[pt_len + CCHPKE_NT - 1] ^= 0x01;
    memset(opened, 0xaa, pt_len);
    expect(cchpke_open(opened, pt_len, enc, skRm, info, info_len, aad, aad_len, ct_bad) != 0 &&
               memcmp(opened, (uint8_t[64]){0}, pt_len) == 0,
           "open refuses a modified tag and clears the plaintext");

    /* A corrupted encapsulation is refused too. */
    memcpy(ct_bad, enc, sizeof(enc));
    ct_bad[0] ^= 0x01;
    expect(cchpke_open(opened, pt_len, ct_bad, skRm, info, info_len, aad, aad_len, ct) != 0,
           "open refuses a modified encapsulation");

    /* Mode rules of section 5.1. */
    expect(cchpke_key_schedule_context(CCHPKE_MODE_BASE, info, info_len, info, info_len, context) !=
               0,
           "base mode refuses a psk_id");
    expect(cchpke_key_schedule_context(CCHPKE_MODE_PSK, NULL, 0, info, info_len, context) != 0,
           "PSK mode requires a psk_id");
    expect(cchpke_key_schedule_context(7, NULL, 0, info, info_len, context) != 0,
           "an unknown mode is refused");
    expect(cchpke_key_schedule(CCHPKE_MODE_PSK, shared, info, info_len, NULL, 0, NULL, 0, secret,
                               key, base_nonce) != 0,
           "PSK mode requires a pre-shared key");

    /* Arguments. */
    expect(cchpke_seal(NULL, ct, pt_len, pkRm, skEm, info, info_len, aad, aad_len, pt) != 0,
           "seal refuses a NULL encapsulation");
    expect(cchpke_seal(enc, NULL, pt_len, pkRm, skEm, info, info_len, aad, aad_len, pt) != 0,
           "seal refuses a NULL ciphertext");
    expect(cchpke_seal(enc, ct, pt_len, pkRm, skEm, info, info_len, aad, aad_len, NULL) != 0,
           "seal refuses a NULL plaintext of non-zero length");
    expect(cchpke_open(opened, pt_len, enc, NULL, info, info_len, aad, aad_len, ct) != 0,
           "open refuses a NULL recipient key");
    expect(cchpke_dhkem_encap(enc, NULL, pkRm, skEm) != 0, "encap refuses a NULL secret");
    expect(cchpke_dhkem_decap(NULL, enc, skRm) != 0, "decap refuses a NULL secret");

    /* An empty plaintext still has to produce the tag-only ciphertext. */
    expect(cchpke_seal(enc, ct, 0, pkRm, skEm, info, info_len, aad, aad_len, NULL) == 0 &&
               cchpke_open(opened, 0, enc, skRm, info, info_len, aad, aad_len, ct) == 0,
           "an empty plaintext round-trips");

    /* Every remaining argument the header promises to refuse. */
    expect(cchpke_key_schedule_context(CCHPKE_MODE_BASE, NULL, 0, info, info_len, NULL) != 0,
           "the context refuses a NULL output");
    expect(cchpke_key_schedule_context(CCHPKE_MODE_BASE, NULL, 4, info, info_len, context) != 0,
           "the context refuses a NULL psk_id of non-zero length");
    expect(cchpke_key_schedule_context(CCHPKE_MODE_BASE, NULL, 0, NULL, 4, context) != 0,
           "the context refuses a NULL info of non-zero length");
    expect(cchpke_key_schedule(CCHPKE_MODE_BASE, NULL, info, info_len, NULL, 0, NULL, 0, secret,
                               key, base_nonce) != 0,
           "the key schedule refuses a NULL shared secret");
    expect(cchpke_key_schedule(CCHPKE_MODE_BASE, shared, info, info_len, NULL, 0, NULL, 0, NULL,
                               key, base_nonce) != 0,
           "the key schedule refuses a NULL secret");
    expect(cchpke_key_schedule(CCHPKE_MODE_BASE, shared, info, info_len, NULL, 0, NULL, 0, secret,
                               NULL, base_nonce) != 0,
           "the key schedule refuses a NULL key");
    expect(cchpke_key_schedule(CCHPKE_MODE_BASE, shared, info, info_len, NULL, 0, NULL, 0, secret,
                               key, NULL) != 0,
           "the key schedule refuses a NULL nonce");
    expect(cchpke_seal(enc, ct, pt_len, pkRm, NULL, info, info_len, aad, aad_len, pt) != 0,
           "seal refuses a NULL ephemeral secret");
    expect(cchpke_seal(enc, ct, pt_len, NULL, skEm, info, info_len, aad, aad_len, pt) != 0,
           "seal refuses a NULL recipient key");
    expect(cchpke_open(opened, pt_len, NULL, skRm, info, info_len, aad, aad_len, ct) != 0,
           "open refuses a NULL encapsulation");
    expect(cchpke_open(opened, pt_len, enc, skRm, info, info_len, aad, aad_len, NULL) != 0,
           "open refuses a NULL ciphertext");
    expect(cchpke_open(NULL, pt_len, enc, skRm, info, info_len, aad, aad_len, ct) != 0,
           "open refuses a NULL plaintext of non-zero length");
    expect(cchpke_dhkem_encap(NULL, shared, pkRm, skEm) != 0,
           "encap refuses a NULL encapsulation output");
    expect(cchpke_dhkem_encap(enc, shared, NULL, skEm) != 0, "encap refuses a NULL public key");
    expect(cchpke_dhkem_encap(enc, shared, pkRm, NULL) != 0, "encap refuses a NULL ephemeral");
    expect(cchpke_dhkem_decap(shared, NULL, skRm) != 0, "decap refuses a NULL encapsulation");
    expect(cchpke_dhkem_decap(shared, enc, NULL) != 0, "decap refuses a NULL recipient key");
    expect(cchpke_seal_psk(enc, ct, pt_len, pkRm, skEm, info, info_len, aad, aad_len, pt, NULL, 0,
                           NULL, 0) != 0,
           "PSK seal refuses an empty pre-shared key");
    expect(cchpke_open_psk(opened, pt_len, enc, skRm, info, info_len, aad, aad_len, ct, NULL, 0,
                           NULL, 0) != 0,
           "PSK open refuses an empty pre-shared key");

    /* Section 7.1.4: an all-zero X25519 public value is a low-order point. */
    memset(ct_bad, 0, sizeof(enc));
    expect(cchpke_dhkem_encap(enc, shared, ct_bad, skEm) != 0,
           "encap refuses a low-order public key");
    expect(cchpke_dhkem_decap(shared, ct_bad, skRm) != 0,
           "decap refuses a low-order encapsulation");

    printf("libcc_kext_hpke: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
