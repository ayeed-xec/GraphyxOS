/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CommonCrypto compatibility entry points in Kernel/libcc_kext:
 * RFC 6070 (PBKDF2), NIST SP 800-108 fixed input (Apple's 50 published
 * CommonNISTKDF.c answers and an OpenSSL cross-check), RFC 4493 (CMAC),
 * RFC 8439 (ChaCha20-Poly1305), RFC 3394 (key wrap), RFC 5652 (PKCS #7),
 * IEEE 1619 (XTS) and RFC 6229 (RC4).
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha20poly1305_priv.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccnistkdf.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccpbkdf2.h>
#include <corecrypto/ccrc4.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/ccwrap_priv.h>
#include <corecrypto/ccxts.h>

#include <stdio.h>
#include <string.h>

#include "pad_vectors.h"

static int passed;
static int failed;

static void result(int ok, const char *name)
{
    if (ok != 0) {
        passed++;
        printf("ok   %s\n", name);
    }
    else {
        failed++;
        printf("FAIL %s\n", name);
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

static size_t from_hex(uint8_t *out, size_t cap, const char *hex)
{
    size_t len = strlen(hex);

    if (len % 2 != 0 || len / 2 > cap) {
        return (size_t)-1;
    }
    for (size_t i = 0; i < len / 2; i++) {
        int hi = nibble(hex[2 * i]);
        int lo = nibble(hex[2 * i + 1]);

        if (hi < 0 || lo < 0) {
            return (size_t)-1;
        }
        out[i] = (uint8_t)((unsigned)hi << 4 | (unsigned)lo);
    }
    return len / 2;
}

static int all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static void test_pbkdf2(void)
{
    uint8_t dk[20];
    uint8_t want[20];
    uint32_t be;

    from_hex(want, sizeof(want), "0c60c80f961f0e71f3a9b524af6012062fe037a6");
    memset(dk, 0, sizeof(dk));
    result(ccpbkdf2_hmac(ccsha1_di(), 8, "password", 4, "salt", 1, sizeof(dk), dk) == 0 &&
               memcmp(dk, want, sizeof(want)) == 0,
           "PBKDF2-HMAC-SHA1 RFC 6070 c=1");
    result(ccpbkdf2_hmac(ccsha1_di(), 8, "password", 4, "salt", 0, sizeof(dk), dk) != 0,
           "PBKDF2 rejects zero rounds");

    CC_LOAD32_BE(be, "\x12\x34\x56\x78");
    result(be == 0x12345678u, "CC_LOAD32_BE");
}

static void test_nistkdf_fixed(void)
{
    uint8_t key[32];
    uint8_t fixed[16];
    uint8_t out[32];
    uint8_t want[32];
    const uint8_t prf[32] = {
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
        0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b,
    };

    memset(key, 0, sizeof(key));
    for (size_t i = 0; i < sizeof(fixed); i++) {
        fixed[i] = (uint8_t)i;
    }
    /* HMAC-SHA-256(key, be32(1) || fixed), no length trailer (OpenSSL cross-check). */
    from_hex(want, sizeof(want),
             "ac53d1ea83dfe675107057fe82b9d642fc69b8ccbaac75bfc29d2178a7432282");
    result(ccnistkdf_ctr_hmac_fixed(ccsha256_di(), sizeof(prf), prf, sizeof(fixed), fixed,
                                    sizeof(out), key) == 0 &&
               memcmp(key, want, sizeof(want)) == 0,
           "SP 800-108 counter fixed-input SHA-256");
    result(ccnistkdf_ctr_hmac_fixed(ccsha256_di(), sizeof(prf), NULL, sizeof(fixed), fixed,
                                    sizeof(out), key) != 0,
           "SP 800-108 fixed rejects NULL key");
}

struct nistkdf_vector {
    int number;
    const char *key;
    const char *fixed;
    size_t out_len;
    const char *sha1;
    const char *sha224;
    const char *sha256;
    const char *sha384;
    const char *sha512;
};

/* The 50 published answers of Apple's CCRegression/CommonCrypto/CommonNISTKDF.c
 * (10 vectors x SHA-1/224/256/384/512), which use HMAC(K, be32(i) || fixed). */
static const struct nistkdf_vector nistkdf_vectors[] = {
    {
        1,
        "dd1d91b7d90b2bd3138533ce92b272fbf8a369316aefe242e659cc0ae238afe0",
        "01322b96b30acd197979444e468e1c5c6859bf1b1cf951b7e725303e237e46b864a145fab25e517b08f8683d03"
        "15bb2911d80a0e8aba17f3b413faac",
        16,
        "cb2f32a1708b762bddb4ce6ae3c99f72",
        "f4bbe37ff89bfba838fbde108c1298e5",
        "10621342bfb0fd40046c0e29f2cfdbf0",
        "b8ede53b06a02d734c8f52abaf67e5d9",
        "6056854e0cd0b03a9026c42c1cd17de4",
    },
    {
        2,
        "f5cb7cc6207f5920dd60155ddb68c3fbbdf5104365305d2c1abcd311",
        "4e5ac7539803da89581ee088c7d10235a10536360054b72b8e9f18f77c25af01019b290656b60428024ce01fcc"
        "f49022d831941407e6bd27ff9e2d28",
        16,
        "9a379dd1e18ecf2a00c1c9e4ca0f21e7",
        "0adbaab43edd532b560a322c84ac540e",
        "c571250d780cf51e6332713dfe84022b",
        "0d955e07d933eec54e8871c7fbceb2d3",
        "19c0c3c0c323efd19fa18f21830471e0",
    },
    {
        3,
        "f7591733c856593565130975351954d0155abf3c",
        "8e347ef55d5f5e99eab6de706b51de7ce004f3882889e259ff4e5cff102167a5a4bd711578d4ce17dd9abe56e5"
        "1c1f2df950e2fc812ec1b217ca08d6",
        16,
        "34fe44b0d8c41b93f5fa64fb96f00e5b",
        "6ea5f4643c111f2de3d7c4a4e9e23ae0",
        "2be4e09a1bd9c8c462205e3ecd9b9de2",
        "799b86a06a73ee08ba54151b219518a8",
        "f7d86befdde6d2353661995a6da53057",
    },
    {
        4,
        "216ed044769c4c3908188ece61601af8819c30f501d12995df608e06f5e0e607ab54f542ee2da41906dfdb4971"
        "f20f9d",
        "638e9506a2c7be69ea346b84629a010c0e225b7548f508162c89f29c1ddbfd70472c2b58e7dc8aa6a5b06602f1"
        "c8ed4948cda79c62708218e26ac0e2",
        16,
        "42f4c5206acb6fde73ee356a97069e10",
        "8a943715e5568f12b13430ee88d53e57",
        "155b48ca2900dc1043f3c973454d1097",
        "d4b144bb40c7cabed13963d7d4318e72",
        "8b32a1e63e3633032f2f9cc6159aea21",
    },
    {
        5,
        "dd5dbd45593ee2ac139748e7645b450f223d2ff297b73fd71cbcebe71d41653c950b88500de5322d99ef18dfdd"
        "30428294c4b3094f4c954334e593bd982ec614",
        "b50b0c963c6b3034b8cf19cd3f5c4ebe4f4985af0c03e575db62e6fdf1ecfe4f28b95d7ce16df85843246e1557"
        "ce95bb26cc9a21974bbd2eb69e8355",
        16,
        "a63a98af96ca265d7033963e9e6ed86d",
        "7eca8b022660a1161c441239b9e63f1f",
        "7d178ea8448edcad7e14aa32eb84f022",
        "a68e8d4b7102e6c75e77c072294f54c7",
        "e5993bf9bd2aa1c45746042e12598155",
    },
    {
        6,
        "eea784c3e3181af8348385456878a775c3a41708",
        "51d601ecb9cabb4c5cc6348983a1d24344831812f6d3559399396418ff8824b7eae36350bb40dd66ec0677f49b"
        "5f5ab9805cb272562ed5c7ce0b30c9",
        40,
        "2fd6dc21e31cee812ae3738cea9f7c2a121c0a0f4b985b1d506eff72fde7fb6f0948c92a86b4b525",
        "2bc034e19979a8589be6c2c3eb20fb1dadd394b4cea3ce8d9621d0ccd40c852858dbd2c1a7628290",
        "9550a2395ea822cc16f4f041d21ebf1cf62204656291284cdacfa3c6b0c255cd5e93944771aa5648",
        "110066b403b2ab67198a2ba3a57868f87e322c3aad7e42d444ecf14174fbee5049b25f9d5aadfd7f",
        "b54833fd62e5d03cd678471174c3efc9b0a26a023724ab318b34b767f987d172e1e0fab0e48b0f82",
    },
    {
        7,
        "6d4411ccfeca782ffc87ed9fc9163992d9e1cab24dea690b966b3231",
        "ee7967ddcaa6ddb242bbb2cee1fbf78632172d74f9bc0be645d52c19c7ee5b961ff6765432013372f693b7ca7f"
        "4489025fab6e599985c63e551e3733",
        40,
        "b3359f55651dd68ac85645b24908a15bdbb52be6d75673ecd5a4a14c4577c94e0c166e4cda7441f7",
        "221bb18f086c7396b73ecb68b20ce8ef61739a6db97b2ab8a3396722a93be1c759855a95de86d469",
        "438d0d10e935acc632168941eacd69d76bdf3f0270a49c793414f28c9cec29a081f2366b9e025987",
        "667d4d85cd8b08cf994296b1f5511c4c64da3f8e5c2daea23423d4750c99d2c39387c996f0b1c4cf",
        "3e3503794a770b9141c24e28ad52069cacf1cb9943b170999fab036674c6a56a1ec46bd621bb0191",
    },
    {
        8,
        "9a6e83b91bd999737e577e449142dae05968e774b223c1185dc574da785c93cc",
        "4b5845c6737202632b2946c3579d9d4582b475dfa373945b0abc68c8f0daa36520179439086c6809aa18209445"
        "3bc0bffef0dc2888b96295fcd6e442",
        40,
        "6245d8321bd5af6a96ace0f7367b3eb6de6e4cff1e83f58e33bc6f72ec6071fab0e5ea1b981e211e",
        "02daabf2c978cd4cec0a5730da4cffe505a7489c6c4b1f79b724d7b47429e8b5e09280c3aca62d70",
        "e90e3ed902a8eb1fc67823af534a2b48466bf2c5877dad0aadc7d6ff741d8f437b2e6d0031846960",
        "fe29134814802cf556b65b335a2350b58f634fe89bead19383670e55ec293e48f605895e51661947",
        "177fe6c90f460b18a62e3035c15bb35f7968ff6b2e431c56becbe3e83e7b3f1014d6154dbff103b5",
    },
    {
        9,
        "0c5620f34aa7029f655a9eb9b051f13251d65bdf99d390b8f67898eb2216ec10bacb29358b895529db64fbfc94"
        "2fd0ff",
        "6d8b8cdf7b699c0205c6feb4ac1839d3c436cf962f8575ee67ff20d69103c4aa93bb369d360980181e38c44215"
        "065c99a066946733ede23185183617",
        40,
        "8be493b61cfb17c9b07d946203ce6821e235b47e8929d06b666968f0660b3979b877dc9ccfbf5664",
        "0c82c5484d5ceddc3286a95849cd47d69d0d4ff5cdcf73f94c32c37d187ac33dbc0af3a4d34d67be",
        "f71a8f2ae10aebcffa80a43d113f05c8c5276a63ec6356b960ccb5cf8e2626bc2d540d04b8a6021c",
        "2857c7b4221a02b6717a1c67b1eeb64dcda8162284faae88466414b317e45457b5aaef5b5089722f",
        "83daadfab0823929bb358d1c650587e844a0bc9da9890da1694f14ce26c7eb8473d3ee07d0116561",
    },
    {
        10,
        "46a65f2e432fe2aab26de24d1b9d39b44da270230f17844d44e249565a125f87a070b4b2eeac0b3a6c54acfc49"
        "ddc6360f59fe0e330e0605c61e85c5c27fe756",
        "b06a23e05945f96a293de59dc3db5972ca1fa00b4647ac38f753790335d5daeb2ffe09cf8924ac4e80b275ea4d"
        "bec53b9e2aaf90df0e6fd82ad69f7c",
        40,
        "0252c5b6e21f4de10b5f59d13b241c435b2b96cea07b2c45e1ec55eeeb9920c28a8eb889b2febf00",
        "3b63de00aacc5530280a99e92013525b1ed216ec9bb732734f469611f1ec3e6b065758ad9674611a",
        "dc68d700c478e6a1cf5f92952711c72ef7b4cd2d637bc63fa6249187a1326fd46eaea99fa3b7776c",
        "51eb9fb2f19253b9e236205dcb1c62e897dd7af387d54a9f466e71c63d9ea70a93f30bbb5f12a6bf",
        "04bbc4f93fb5c3589690798bf793c10bb726f87a4a2de93b8fdf6be8015abe156577119c5637ae71",
    },
};

static void test_nistkdf_published(void)
{
    const struct ccdigest_info *(*const digests[5])(void) = {
        ccsha1_di, ccsha224_di, ccsha256_di, ccsha384_di, ccsha512_di,
    };
    static const char *const names[5] = {"SHA-1", "SHA-224", "SHA-256", "SHA-384", "SHA-512"};
    uint8_t key[128];
    uint8_t fixed[128];
    uint8_t out[64];
    uint8_t want[64];
    char label[80];

    for (size_t v = 0; v < sizeof(nistkdf_vectors) / sizeof(nistkdf_vectors[0]); v++) {
        const char *const answers[5] = {
            nistkdf_vectors[v].sha1,   nistkdf_vectors[v].sha224, nistkdf_vectors[v].sha256,
            nistkdf_vectors[v].sha384, nistkdf_vectors[v].sha512,
        };
        size_t key_len = from_hex(key, sizeof(key), nistkdf_vectors[v].key);
        size_t fixed_len = from_hex(fixed, sizeof(fixed), nistkdf_vectors[v].fixed);

        for (int a = 0; a < 5; a++) {
            size_t want_len = from_hex(want, sizeof(want), answers[a]);
            int ok = key_len != (size_t)-1 && fixed_len != (size_t)-1 &&
                     want_len == nistkdf_vectors[v].out_len &&
                     ccnistkdf_ctr_hmac_fixed(digests[a](), key_len, key, fixed_len, fixed,
                                              want_len, out) == 0 &&
                     memcmp(out, want, want_len) == 0;

            snprintf(label, sizeof(label), "NIST KDF CTR-HMAC-FIXED %s vector %d", names[a],
                     nistkdf_vectors[v].number);
            result(ok, label);
        }
    }
}

static void test_cmac(void)
{
    uint8_t key[16];
    uint8_t tag[16];
    uint8_t want[16];

    from_hex(key, sizeof(key), "2b7e151628aed2a6abf7158809cf4f3c");
    from_hex(want, sizeof(want), "bb1d6929e95937287fa37d129b756746");
    memset(tag, 0, sizeof(tag));
    result(cccmac_one_shot_generate(ccaes_cbc_encrypt_mode(), sizeof(key), key, 0, NULL,
                                    sizeof(tag), tag) == 0 &&
               memcmp(tag, want, sizeof(want)) == 0,
           "AES-CMAC RFC 4493 empty message");
    result(cccmac_one_shot_generate(ccaes_cbc_encrypt_mode(), sizeof(key), key, 0, NULL, 8, tag) !=
               0,
           "AES-CMAC rejects short tag length");
}

static void test_chachapoly(void)
{
    uint8_t key[32];
    uint8_t nonce[12];
    uint8_t aad[12];
    uint8_t pt[114];
    uint8_t ct[114];
    uint8_t want_ct[114];
    uint8_t tag[16];
    uint8_t want_tag[16];
    uint8_t out[114];
    uint8_t bad_tag[16];
    const struct ccchacha20poly1305_info *info = ccchacha20poly1305_info();
    const char *pt_hex =
        "4c616469657320616e642047656e746c656d656e206f662074686520636c617373206f66202739393a204966"
        "204920636f756c64206f6666657220796f75206f6e6c79206f6e652074697020666f722074686520667574"
        "7572652c2073756e73637265656e20776f756c642062652069742e";
    const char *ct_hex =
        "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb"
        "69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad6"
        "75945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116";

    from_hex(key, sizeof(key), "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    from_hex(nonce, sizeof(nonce), "070000004041424344454647");
    from_hex(aad, sizeof(aad), "50515253c0c1c2c3c4c5c6c7");
    from_hex(pt, sizeof(pt), pt_hex);
    from_hex(want_ct, sizeof(want_ct), ct_hex);
    from_hex(want_tag, sizeof(want_tag), "1ae10b594f09e26a7e902ecbd0600691");

    memset(ct, 0, sizeof(ct));
    memset(tag, 0, sizeof(tag));
    result(ccchacha20poly1305_encrypt_oneshot(info, key, nonce, sizeof(aad), aad, sizeof(pt), pt,
                                              ct, tag) == CCERR_OK &&
               memcmp(ct, want_ct, sizeof(ct)) == 0 && memcmp(tag, want_tag, sizeof(tag)) == 0,
           "ChaCha20-Poly1305 RFC 8439 encrypt");

    memset(out, 0, sizeof(out));
    result(ccchacha20poly1305_decrypt_oneshot(info, key, nonce, sizeof(aad), aad, sizeof(ct), ct,
                                              out, tag) == CCERR_OK &&
               memcmp(out, pt, sizeof(pt)) == 0,
           "ChaCha20-Poly1305 decrypt round trip");

    memcpy(bad_tag, tag, sizeof(tag));
    bad_tag[0] ^= 1;
    memset(out, 0xa5, sizeof(out));
    result(ccchacha20poly1305_decrypt_oneshot(info, key, nonce, sizeof(aad), aad, sizeof(ct), ct,
                                              out, bad_tag) == CCERR_INTEGRITY &&
               all_zero(out, sizeof(out)),
           "ChaCha20-Poly1305 bad tag is rejected and wiped");
    result(ccchacha20poly1305_encrypt_oneshot(info, NULL, nonce, 0, NULL, 0, NULL, out, tag) ==
               CCERR_PARAMETER,
           "ChaCha20-Poly1305 rejects NULL key");
}

static void test_wrap(void)
{
    const struct ccmode_ecb *enc = ccaes_ecb_encrypt_mode();
    const struct ccmode_ecb *dec = ccaes_ecb_decrypt_mode();
    ccmode_ecb_ctx_decl(ccmode_ecb_ctx_size(enc), ectx);
    ccmode_ecb_ctx_decl(ccmode_ecb_ctx_size(dec), dctx);
    uint8_t kek[16];
    uint8_t raw[16];
    uint8_t wrapped[24];
    uint8_t want[24];
    uint8_t out[16];
    uint8_t iv[8];
    uint8_t bad_iv[8];
    size_t wlen = sizeof(wrapped);
    size_t olen = sizeof(out);
    uint8_t scratch[32];

    from_hex(kek, sizeof(kek), "000102030405060708090a0b0c0d0e0f");
    from_hex(raw, sizeof(raw), "00112233445566778899aabbccddeeff");
    from_hex(want, sizeof(want), "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5");
    memset(iv, 0xa6, sizeof(iv));

    result(ccecb_init(enc, ectx, sizeof(kek), kek) == 0 &&
               ccecb_init(dec, dctx, sizeof(kek), kek) == 0,
           "key wrap AES-ECB contexts");
    memset(wrapped, 0, sizeof(wrapped));
    result(ccwrap_auth_encrypt_withiv(enc, ectx, sizeof(raw), raw, &wlen, wrapped, iv) ==
                   CCERR_OK &&
               wlen == sizeof(wrapped) && memcmp(wrapped, want, sizeof(want)) == 0,
           "key wrap RFC 3394 section 4.1 vector");

    olen = sizeof(out);
    memset(out, 0, sizeof(out));
    result(ccwrap_auth_decrypt_withiv(dec, dctx, sizeof(wrapped), wrapped, &olen, out, iv) ==
                   CCERR_OK &&
               olen == sizeof(raw) && memcmp(out, raw, sizeof(raw)) == 0,
           "key unwrap round trip");

    memcpy(bad_iv, iv, sizeof(iv));
    bad_iv[0] ^= 1;
    olen = sizeof(out);
    memset(out, 0xa5, sizeof(out));
    result(ccwrap_auth_decrypt_withiv(dec, dctx, sizeof(wrapped), wrapped, &olen, out, bad_iv) ==
                   CCERR_INTEGRITY &&
               all_zero(out, sizeof(out)),
           "key unwrap rejects bad IV and wipes output");

    wlen = 16;
    result(ccwrap_auth_encrypt_withiv(enc, ectx, sizeof(raw), raw, &wlen, wrapped, iv) ==
               CCERR_PARAMETER,
           "key wrap rejects undersized output");

    memcpy(scratch, raw, sizeof(raw));
    wlen = sizeof(scratch);
    memset(scratch + sizeof(raw), 0, sizeof(scratch) - sizeof(raw));
    result(ccwrap_auth_encrypt_withiv(enc, ectx, sizeof(raw), scratch, &wlen, scratch, iv) ==
                   CCERR_OK &&
               memcmp(scratch, want, sizeof(want)) == 0,
           "key wrap supports in-place buffers");
    olen = sizeof(raw);
    result(ccwrap_auth_decrypt_withiv(dec, dctx, wlen, scratch, &olen, scratch, iv) == CCERR_OK &&
               olen == sizeof(raw) && memcmp(scratch, raw, sizeof(raw)) == 0,
           "key unwrap supports in-place buffers");
}

static void test_padding(void)
{
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();
    ccmode_cbc_ctx_decl(ccmode_cbc_ctx_size(enc), ectx);
    ccmode_cbc_ctx_decl(ccmode_cbc_ctx_size(dec), dctx);
    const struct ccmode_ecb *eenc = ccaes_ecb_encrypt_mode();
    const struct ccmode_ecb *edec = ccaes_ecb_decrypt_mode();
    ccmode_ecb_ctx_decl(ccmode_ecb_ctx_size(eenc), ectx_ecb);
    ccmode_ecb_ctx_decl(ccmode_ecb_ctx_size(edec), dctx_ecb);
    uint8_t key[16];
    uint8_t iv[16];
    uint8_t iv_ref[16];
    uint8_t pt[5];
    uint8_t ct[32];
    uint8_t want[16];
    uint8_t out[32];
    uint8_t ecb_ct[32];
    uint8_t bad_pad[16];
    uint8_t raw_iv[16];
    uint8_t full[16];
    uint8_t buf[32];
    size_t len;

    from_hex(key, sizeof(key), "000102030405060708090a0b0c0d0e0f");
    from_hex(iv, sizeof(iv), "101112131415161718191a1b1c1d1e1f");
    memcpy(iv_ref, iv, sizeof(iv));
    memcpy(pt, "hello", sizeof(pt));
    from_hex(want, sizeof(want), "32f6d6ea1ec8872debccea8596d9c3c3");

    result(cccbc_init(enc, ectx, sizeof(key), key) == 0 &&
               cccbc_init(dec, dctx, sizeof(key), key) == 0,
           "PKCS7 AES-CBC contexts");
    memset(ct, 0xa5, sizeof(ct));
    ccpad_pkcs7_encrypt(enc, ectx, iv, sizeof(pt), pt, ct);
    result(memcmp(ct, want, sizeof(want)) == 0 && ct[16] == 0xa5 &&
               memcmp(iv, iv_ref, sizeof(iv)) == 0,
           "PKCS7 CBC encrypt adds one padded block to the 5-byte remainder");

    memcpy(buf, pt, sizeof(pt));
    memset(buf + sizeof(pt), 0xa5, sizeof(buf) - sizeof(pt));
    ccpad_pkcs7_encrypt(enc, ectx, iv, sizeof(pt), buf, buf);
    result(memcmp(buf, want, sizeof(want)) == 0 && buf[16] == 0xa5, "PKCS7 CBC encrypt in place");

    memset(out, 0, sizeof(out));
    len = ccpad_pkcs7_decrypt(dec, dctx, iv, sizeof(want), ct, out);
    result(len == sizeof(pt) && memcmp(out, pt, sizeof(pt)) == 0 &&
               memcmp(iv, iv_ref, sizeof(iv)) == 0,
           "PKCS7 CBC decrypt reports the plaintext length");

    memcpy(buf, ct, sizeof(want));
    memset(buf + sizeof(want), 0xa5, sizeof(buf) - sizeof(want));
    len = ccpad_pkcs7_decrypt(dec, dctx, iv, sizeof(want), buf, buf);
    result(len == sizeof(pt) && memcmp(buf, pt, sizeof(pt)) == 0, "PKCS7 CBC decrypt in place");

    memset(bad_pad, 'A', sizeof(bad_pad));
    bad_pad[15] = 0x02;
    memcpy(raw_iv, iv, sizeof(raw_iv));
    result(cccbc_update(enc, ectx, raw_iv, 1, bad_pad, ct) == 0,
           "PKCS7 CBC raw block with inconsistent padding");
    memset(out, 0xa5, sizeof(out));
    len = ccpad_pkcs7_decrypt(dec, dctx, iv, 16, ct, out);
    result(len == 0 && all_zero(out, 16), "PKCS7 CBC rejects inconsistent padding and wipes");

    result(ccecb_init(eenc, ectx_ecb, sizeof(key), key) == 0 &&
               ccecb_init(edec, dctx_ecb, sizeof(key), key) == 0,
           "PKCS7 AES-ECB contexts");
    memset(ecb_ct, 0xa5, sizeof(ecb_ct));
    ccpad_pkcs7_ecb_encrypt(eenc, ectx_ecb, sizeof(pt), pt, ecb_ct);
    memset(out, 0, sizeof(out));
    len = ccpad_pkcs7_ecb_decrypt(edec, dctx_ecb, 16, ecb_ct, out);
    result(ecb_ct[16] == 0xa5 && len == sizeof(pt) && memcmp(out, pt, sizeof(pt)) == 0,
           "PKCS7 ECB adds and removes padding");

    for (size_t i = 0; i < sizeof(full); i++) {
        full[i] = (uint8_t)('a' + i);
    }
    memset(ecb_ct, 0, sizeof(ecb_ct));
    ccpad_pkcs7_ecb_encrypt(eenc, ectx_ecb, sizeof(full), full, ecb_ct);
    len = ccpad_pkcs7_ecb_decrypt(edec, dctx_ecb, 32, ecb_ct, out);
    result(len == sizeof(full) && memcmp(out, full, sizeof(full)) == 0,
           "PKCS7 ECB decrypt returns nbytes - pad for a full pad block");
    result(ccpad_pkcs7_decrypt(NULL, dctx, iv, 16, ct, out) == 0 &&
               ccpad_pkcs7_decrypt(dec, dctx, NULL, 16, ct, out) == 0,
           "PKCS7 rejects NULL arguments");
}

static void pad_lengths_cbc(const struct ccmode_cbc *enc, const struct ccmode_cbc *dec,
                            size_t key_len, size_t bs, const char *name)
{
    unsigned char ectx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    unsigned char dctx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    uint8_t key[24];
    uint8_t iv[16];
    uint8_t iv_saved[16];
    uint8_t iv_use[16];
    uint8_t pt[48];
    uint8_t ct[64];
    uint8_t back[64];
    uint8_t buf[64];
    int ok;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)(0x11 * (i + 1));
    }
    for (size_t i = 0; i < sizeof(iv); i++) {
        iv[i] = (uint8_t)(0x80 + i);
    }
    for (size_t i = 0; i < sizeof(pt); i++) {
        pt[i] = (uint8_t)(7 * i + 3);
    }
    memcpy(iv_saved, iv, sizeof(iv));
    ok = cccbc_init(enc, ectx, key_len, key) == 0 && cccbc_init(dec, dctx, key_len, key) == 0;
    for (size_t len = 0; ok && len <= 3 * bs; len++) {
        size_t out_len = len + (bs - len % bs);

        memset(ct, 0xa5, sizeof(ct));
        memcpy(iv_use, iv, sizeof(iv_use));
        ccpad_pkcs7_encrypt(enc, ectx, iv_use, len, pt, ct);
        if (memcmp(iv_use, iv_saved, sizeof(iv_saved)) != 0) {
            ok = 0;
        }
        for (size_t i = out_len; i < sizeof(ct); i++) {
            if (ct[i] != 0xa5) {
                ok = 0;
            }
        }
        memset(back, 0, sizeof(back));
        if (ccpad_pkcs7_decrypt(dec, dctx, iv, out_len, ct, back) != len) {
            ok = 0;
        }
        if (len != 0 && memcmp(back, pt, len) != 0) {
            ok = 0;
        }
        memset(buf, 0xa5, sizeof(buf));
        memcpy(buf, pt, len);
        ccpad_pkcs7_encrypt(enc, ectx, iv, len, buf, buf);
        if (memcmp(buf, ct, out_len) != 0) {
            ok = 0;
        }
        if (ccpad_pkcs7_decrypt(dec, dctx, iv, out_len, buf, buf) != len) {
            ok = 0;
        }
        if (len != 0 && memcmp(buf, pt, len) != 0) {
            ok = 0;
        }
    }
    result(ok != 0, name);
}

static void pad_lengths_ecb(const struct ccmode_ecb *enc, const struct ccmode_ecb *dec,
                            size_t key_len, size_t bs, const char *name)
{
    unsigned char ectx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    unsigned char dctx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    uint8_t key[24];
    uint8_t pt[48];
    uint8_t ct[64];
    uint8_t back[64];
    uint8_t buf[64];
    int ok;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)(0x11 * (i + 1));
    }
    for (size_t i = 0; i < sizeof(pt); i++) {
        pt[i] = (uint8_t)(7 * i + 3);
    }
    ok = ccecb_init(enc, ectx, key_len, key) == 0 && ccecb_init(dec, dctx, key_len, key) == 0;
    for (size_t len = 0; ok && len <= 3 * bs; len++) {
        size_t out_len = len + (bs - len % bs);

        memset(ct, 0xa5, sizeof(ct));
        ccpad_pkcs7_ecb_encrypt(enc, ectx, len, pt, ct);
        for (size_t i = out_len; i < sizeof(ct); i++) {
            if (ct[i] != 0xa5) {
                ok = 0;
            }
        }
        memset(back, 0, sizeof(back));
        if (ccpad_pkcs7_ecb_decrypt(dec, dctx, out_len, ct, back) != len) {
            ok = 0;
        }
        if (len != 0 && memcmp(back, pt, len) != 0) {
            ok = 0;
        }
        memset(buf, 0xa5, sizeof(buf));
        memcpy(buf, pt, len);
        ccpad_pkcs7_ecb_encrypt(enc, ectx, len, buf, buf);
        if (memcmp(buf, ct, out_len) != 0) {
            ok = 0;
        }
        if (ccpad_pkcs7_ecb_decrypt(dec, dctx, out_len, buf, buf) != len) {
            ok = 0;
        }
        if (len != 0 && memcmp(buf, pt, len) != 0) {
            ok = 0;
        }
    }
    result(ok != 0, name);
}

static void test_padding_lengths(void)
{
    pad_lengths_cbc(ccaes_cbc_encrypt_mode(), ccaes_cbc_decrypt_mode(), CCAES_KEY_SIZE_128,
                    CCAES_BLOCK_SIZE, "PKCS7 AES-128-CBC lengths 0..3 blocks, both directions");
    pad_lengths_ecb(ccaes_ecb_encrypt_mode(), ccaes_ecb_decrypt_mode(), CCAES_KEY_SIZE_128,
                    CCAES_BLOCK_SIZE, "PKCS7 AES-128-ECB lengths 0..3 blocks, both directions");
    pad_lengths_cbc(ccdes_cbc_encrypt_mode(), ccdes_cbc_decrypt_mode(), CCDES_KEY_SIZE,
                    CCDES_BLOCK_SIZE, "PKCS7 DES-CBC lengths 0..3 blocks, both directions");
    pad_lengths_ecb(ccdes_ecb_encrypt_mode(), ccdes_ecb_decrypt_mode(), CCDES_KEY_SIZE,
                    CCDES_BLOCK_SIZE, "PKCS7 DES-ECB lengths 0..3 blocks, both directions");
    pad_lengths_cbc(cctdes_cbc_encrypt_mode(), cctdes_cbc_decrypt_mode(), CCDES3_KEY_SIZE,
                    CCDES_BLOCK_SIZE, "PKCS7 3DES-CBC lengths 0..3 blocks, both directions");
    pad_lengths_ecb(cctdes_ecb_encrypt_mode(), cctdes_ecb_decrypt_mode(), CCDES3_KEY_SIZE,
                    CCDES_BLOCK_SIZE, "PKCS7 3DES-ECB lengths 0..3 blocks, both directions");
}

/*
 * Fixed answers from OpenSSL 3.5.10 for the unpadded lengths 0..3 blocks the
 * corecryptoSymmetricBridge.c callbacks pass: out of place, in place, and the
 * decrypt back to the original bytes and length.
 */
static int pad_openssl_cbc(const struct ccmode_cbc *enc, const struct ccmode_cbc *dec,
                           size_t key_len, size_t bs, const uint8_t *key, const uint8_t *iv,
                           const char *const *ct_hex)
{
    unsigned char ectx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    unsigned char dctx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    uint8_t pt[48];
    uint8_t iv_use[16];
    uint8_t want[80];
    uint8_t ct[80];
    uint8_t back[80];
    uint8_t buf[80];
    int ok;

    for (size_t i = 0; i < sizeof(pt); i++) {
        pt[i] = (uint8_t)((i + 1) & 0xff);
    }
    ok = cccbc_init(enc, ectx, key_len, key) == 0 && cccbc_init(dec, dctx, key_len, key) == 0;
    for (size_t len = 0; ok && len <= 3 * bs; len++) {
        size_t out_len = len + (bs - len % bs);

        if (from_hex(want, sizeof(want), ct_hex[len]) != out_len) {
            ok = 0;
            break;
        }
        memset(ct, 0xa5, sizeof(ct));
        memcpy(iv_use, iv, bs);
        ccpad_pkcs7_encrypt(enc, ectx, iv_use, len, pt, ct);
        if (memcmp(iv_use, iv, bs) != 0 || memcmp(ct, want, out_len) != 0 || ct[out_len] != 0xa5) {
            ok = 0;
        }
        memset(back, 0, sizeof(back));
        if (ccpad_pkcs7_decrypt(dec, dctx, iv, out_len, ct, back) != len ||
            memcmp(back, pt, len) != 0) {
            ok = 0;
        }
        memset(buf, 0xa5, sizeof(buf));
        memcpy(buf, pt, len);
        memcpy(iv_use, iv, bs);
        ccpad_pkcs7_encrypt(enc, ectx, iv_use, len, buf, buf);
        if (memcmp(buf, want, out_len) != 0) {
            ok = 0;
        }
        if (ccpad_pkcs7_decrypt(dec, dctx, iv, out_len, buf, buf) != len ||
            memcmp(buf, pt, len) != 0) {
            ok = 0;
        }
    }
    return ok;
}

static int pad_openssl_ecb(const struct ccmode_ecb *enc, const struct ccmode_ecb *dec,
                           size_t key_len, size_t bs, const uint8_t *key, const char *const *ct_hex)
{
    unsigned char ectx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    unsigned char dctx[sizeof(struct ccdes_key)] CC_ALIGNED(8);
    uint8_t pt[48];
    uint8_t want[80];
    uint8_t ct[80];
    uint8_t back[80];
    uint8_t buf[80];
    int ok;

    for (size_t i = 0; i < sizeof(pt); i++) {
        pt[i] = (uint8_t)((i + 1) & 0xff);
    }
    ok = ccecb_init(enc, ectx, key_len, key) == 0 && ccecb_init(dec, dctx, key_len, key) == 0;
    for (size_t len = 0; ok && len <= 3 * bs; len++) {
        size_t out_len = len + (bs - len % bs);

        if (from_hex(want, sizeof(want), ct_hex[len]) != out_len) {
            ok = 0;
            break;
        }
        memset(ct, 0xa5, sizeof(ct));
        ccpad_pkcs7_ecb_encrypt(enc, ectx, len, pt, ct);
        if (memcmp(ct, want, out_len) != 0 || ct[out_len] != 0xa5) {
            ok = 0;
        }
        memset(back, 0, sizeof(back));
        if (ccpad_pkcs7_ecb_decrypt(dec, dctx, out_len, ct, back) != len ||
            memcmp(back, pt, len) != 0) {
            ok = 0;
        }
        memset(buf, 0xa5, sizeof(buf));
        memcpy(buf, pt, len);
        ccpad_pkcs7_ecb_encrypt(enc, ectx, len, buf, buf);
        if (memcmp(buf, want, out_len) != 0) {
            ok = 0;
        }
        if (ccpad_pkcs7_ecb_decrypt(dec, dctx, out_len, buf, buf) != len ||
            memcmp(buf, pt, len) != 0) {
            ok = 0;
        }
    }
    return ok;
}

static void test_padding_openssl(void)
{
    static const uint8_t aes_key[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    static const uint8_t aes_iv[16] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                                       0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f};
    static const uint8_t des_key[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const uint8_t des_iv[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    static const uint8_t tdes_key[24] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                         0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
                                         0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};

    result(pad_openssl_cbc(ccaes_cbc_encrypt_mode(), ccaes_cbc_decrypt_mode(), CCAES_KEY_SIZE_128,
                           CCAES_BLOCK_SIZE, aes_key, aes_iv, aes_cbc_ct) != 0,
           "PKCS7 AES-128-CBC OpenSSL answers, unpadded 0..3 blocks");
    result(pad_openssl_ecb(ccaes_ecb_encrypt_mode(), ccaes_ecb_decrypt_mode(), CCAES_KEY_SIZE_128,
                           CCAES_BLOCK_SIZE, aes_key, aes_ecb_ct) != 0,
           "PKCS7 AES-128-ECB OpenSSL answers, unpadded 0..3 blocks");
    result(pad_openssl_cbc(ccdes_cbc_encrypt_mode(), ccdes_cbc_decrypt_mode(), CCDES_KEY_SIZE,
                           CCDES_BLOCK_SIZE, des_key, des_iv, des_cbc_ct) != 0,
           "PKCS7 DES-CBC OpenSSL answers, unpadded 0..3 blocks");
    result(pad_openssl_ecb(ccdes_ecb_encrypt_mode(), ccdes_ecb_decrypt_mode(), CCDES_KEY_SIZE,
                           CCDES_BLOCK_SIZE, des_key, des_ecb_ct) != 0,
           "PKCS7 DES-ECB OpenSSL answers, unpadded 0..3 blocks");
    result(pad_openssl_cbc(cctdes_cbc_encrypt_mode(), cctdes_cbc_decrypt_mode(), CCDES3_KEY_SIZE,
                           CCDES_BLOCK_SIZE, tdes_key, des_iv, tdes_cbc_ct) != 0,
           "PKCS7 3DES-CBC OpenSSL answers, unpadded 0..3 blocks");
    result(pad_openssl_ecb(cctdes_ecb_encrypt_mode(), cctdes_ecb_decrypt_mode(), CCDES3_KEY_SIZE,
                           CCDES_BLOCK_SIZE, tdes_key, tdes_ecb_ct) != 0,
           "PKCS7 3DES-ECB OpenSSL answers, unpadded 0..3 blocks");
}

static void test_xts_and_rc4(void)
{
    const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
    ccxts_ctx_decl(ccxts_ctx_size(enc), xts);
    uint8_t key[32] = {0};
    uint8_t raw_tweak[16] = {0};
    uint8_t tweak[16];
    uint8_t pt[32] = {0};
    uint8_t want[32];
    uint8_t ct[32];
    ccrc4_ctx rctx;
    uint8_t rkey[5] = {1, 2, 3, 4, 5};
    uint8_t zeros[16] = {0};
    uint8_t rout[16];
    uint8_t rwant[16];

    from_hex(want, sizeof(want),
             "917cf69ebd68b2ec9b9fe9a3eadda692cd43d2f59598ed858c02c2652fbf922e");
    memset(tweak, 0, sizeof(tweak));
    memset(ct, 0, sizeof(ct));
    result(ccxts_init(enc, xts, 16, key, key + 16) == 0 &&
               ccxts_set_tweak(enc, tweak, raw_tweak) == 0,
           "XTS context and tweak");
    ccpad_xts_encrypt(enc, xts, tweak, sizeof(pt), pt, ct);
    result(memcmp(ct, want, sizeof(want)) == 0, "ccpad_xts_encrypt IEEE 1619 vector 1");

    from_hex(rwant, sizeof(rwant), "b2396305f03dc027ccc3524a0a1118a8");
    memset(rout, 0, sizeof(rout));
    result(ccrc4_eay.init(&rctx, sizeof(rkey), rkey) == 0, "ccrc4_eay init");
    ccrc4_eay.crypt(&rctx, sizeof(rout), zeros, rout);
    result(memcmp(rout, rwant, sizeof(rwant)) == 0, "ccrc4_eay RFC 6229 vector");
}

static int fail_ecb_cb(const void *ctx, size_t nblocks, const void *in, void *out)
{
    (void)ctx;
    (void)nblocks;
    (void)in;
    (void)out;
    return -1;
}

static int fail_cbc_cb(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                       size_t nblocks, const void *in, void *out)
{
    (void)mode;
    (void)ctx;
    (void)iv;
    (void)nblocks;
    (void)in;
    (void)out;
    return -1;
}

static void noop_xts_cb(const void *ctx, const void *tweak, size_t nblocks, const void *in,
                        void *out)
{
    (void)ctx;
    (void)tweak;
    (void)nblocks;
    (void)in;
    (void)out;
}

static int fail_setkey_cb(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t key_len,
                          const void *key)
{
    (void)mode;
    (void)ctx;
    (void)key_len;
    (void)key;
    return -1;
}

static void test_error_paths(void)
{
    struct ccmode_ecb ecb_fail;
    struct ccmode_ecb ecb_null;
    struct ccmode_ecb ecb_zero_block;
    struct ccmode_ecb ecb_big_block;
    struct ccmode_cbc cbc_fail;
    struct ccmode_cbc cbc_null_crypt;
    struct ccmode_cbc cbc_zero_block;
    struct ccmode_cbc cbc_big_block;
    struct ccmode_xts xts_null;
    struct ccmode_xts xts_noop;
    struct ccmode_chacha20poly1305 chacha_fail;
    struct ccchacha20poly1305_info chacha_info;
    struct ccchacha20poly1305_info chacha_fail_info;
    const struct ccchacha20poly1305_info *default_info = ccchacha20poly1305_info();
    uint8_t key[32] = {0};
    uint8_t iv[16] = {0};
    uint8_t raw[16] = {0};
    uint8_t wrapped[32];
    uint8_t out[64];
    uint8_t tag[16];
    uint8_t ctx[64] = {0};
    uint8_t tweak[16] = {0};
    size_t len;
    size_t wlen;
    size_t olen;
    ccrc4_ctx rctx;

    memset(&ecb_fail, 0, sizeof(ecb_fail));
    ecb_fail.block_size = 16;
    ecb_fail.ecb = fail_ecb_cb;
    memset(&ecb_null, 0, sizeof(ecb_null));
    ecb_null.block_size = 16;
    memset(&ecb_zero_block, 0, sizeof(ecb_zero_block));
    ecb_zero_block.ecb = fail_ecb_cb;
    memset(&ecb_big_block, 0, sizeof(ecb_big_block));
    ecb_big_block.block_size = 32;
    ecb_big_block.ecb = fail_ecb_cb;
    memset(&cbc_fail, 0, sizeof(cbc_fail));
    cbc_fail.block_size = 16;
    cbc_fail.crypt = fail_cbc_cb;
    memset(&cbc_null_crypt, 0, sizeof(cbc_null_crypt));
    cbc_null_crypt.block_size = 16;
    memset(&cbc_zero_block, 0, sizeof(cbc_zero_block));
    cbc_zero_block.crypt = fail_cbc_cb;
    memset(&cbc_big_block, 0, sizeof(cbc_big_block));
    cbc_big_block.block_size = 32;
    cbc_big_block.crypt = fail_cbc_cb;
    memset(&xts_null, 0, sizeof(xts_null));
    xts_null.block_size = 16;
    memset(&xts_noop, 0, sizeof(xts_noop));
    xts_noop.block_size = 16;
    xts_noop.xts = noop_xts_cb;
    memset(&chacha_fail, 0, sizeof(chacha_fail));
    chacha_fail.setkey = fail_setkey_cb;
    memset(&chacha_info, 0, sizeof(chacha_info));
    chacha_info.encrypt = ccchacha20poly1305_encrypt_mode();
    chacha_info.decrypt = ccchacha20poly1305_decrypt_mode();
    chacha_info.key_size = CCCHACHA20POLY1305_KEY_SIZE;
    chacha_info.nonce_size = CCCHACHA20POLY1305_NONCE_SIZE;
    chacha_info.tag_size = CCCHACHA20POLY1305_TAG_SIZE;
    memset(&chacha_fail_info, 0, sizeof(chacha_fail_info));
    chacha_fail_info.encrypt = &chacha_fail;
    chacha_fail_info.decrypt = &chacha_fail;

    result(ccnistkdf_ctr_hmac_fixed(NULL, 4, raw, 0, NULL, 32, out) == -1 &&
               ccnistkdf_ctr_hmac_fixed(ccsha256_di(), 4, NULL, 0, NULL, 32, out) == -1 &&
               ccnistkdf_ctr_hmac_fixed(ccsha256_di(), 4, raw, 4, NULL, 32, out) == -1 &&
               ccnistkdf_ctr_hmac_fixed(ccsha256_di(), 0, NULL, 0, NULL, 0, out) == 0 &&
               ccnistkdf_ctr_hmac_fixed(ccsha256_di(), 0, NULL, 0, NULL, 40, out) == 0,
           "NIST KDF rejects bad pointers and accepts an empty key");
    if (sizeof(size_t) > 4) {
        size_t huge = (size_t)((uint64_t)0xffffffffu * (uint64_t)32 + 1);
        result(ccnistkdf_ctr_hmac_fixed(ccsha256_di(), 4, raw, 0, NULL, huge, out) == -1,
               "NIST KDF rejects a key length past 2^32 - 1 blocks");
    }

    result(
        cccmac_one_shot_generate(NULL, 16, key, 0, NULL, 16, tag) != 0 &&
            cccmac_one_shot_generate(ccaes_cbc_encrypt_mode(), 16, NULL, 0, NULL, 16, tag) != 0 &&
            cccmac_one_shot_generate(ccaes_cbc_encrypt_mode(), 16, key, 0, NULL, 16, NULL) != 0 &&
            cccmac_one_shot_generate(ccaes_cbc_encrypt_mode(), 16, key, 0, NULL, 32, tag) != 0,
        "AES-CMAC rejects NULL arguments and wrong tag sizes");

    memset(tag, 0, sizeof(tag));
    memset(out, 0, sizeof(out));
    result(ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 0, NULL, 1, raw, out, tag) ==
                   CCERR_OK &&
               ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 0, NULL, 1, out, raw,
                                                  tag) == CCERR_OK,
           "ChaCha20-Poly1305 default info round trip");
    result(ccchacha20poly1305_encrypt_oneshot(NULL, key, iv, 0, NULL, 1, raw, out, tag) == CCERR_OK,
           "ChaCha20-Poly1305 treats NULL info as the default");
    memset(tag, 0, sizeof(tag));
    result(ccchacha20poly1305_encrypt_oneshot(&chacha_info, key, iv, 0, NULL, 1, raw, out, tag) ==
                   CCERR_OK &&
               ccchacha20poly1305_decrypt_oneshot(&chacha_info, key, iv, 0, NULL, 1, out, raw,
                                                  tag) == CCERR_OK,
           "ChaCha20-Poly1305 uses info->encrypt and info->decrypt when present");
    result(ccchacha20poly1305_encrypt_oneshot(&chacha_fail_info, key, iv, 0, NULL, 1, raw, out,
                                              tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_decrypt_oneshot(&chacha_fail_info, key, iv, 0, NULL, 1, raw, out,
                                                  tag) == CCERR_PARAMETER,
           "ChaCha20-Poly1305 reports a failing mode as a parameter error");
    result(ccchacha20poly1305_encrypt_oneshot(default_info, key, NULL, 0, NULL, 0, NULL, out,
                                              tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 0, NULL, 0, NULL, out,
                                                  NULL) == CCERR_PARAMETER &&
               ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 1, NULL, 0, NULL, out,
                                                  tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 0, NULL, 1, NULL, out,
                                                  tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 0, NULL, 1, raw, NULL,
                                                  tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_encrypt_oneshot(default_info, key, iv, 0, NULL, 0, NULL, NULL,
                                                  tag) == CCERR_OK,
           "ChaCha20-Poly1305 encrypt rejects NULL iv, aad, in, out and tag");
    result(ccchacha20poly1305_decrypt_oneshot(default_info, key, NULL, 0, NULL, 0, NULL, out,
                                              tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 0, NULL, 0, NULL, out,
                                                  NULL) == CCERR_PARAMETER &&
               ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 1, NULL, 0, NULL, out,
                                                  tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 0, NULL, 1, NULL, out,
                                                  tag) == CCERR_PARAMETER &&
               ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 0, NULL, 1, raw, NULL,
                                                  tag) == CCERR_PARAMETER,
           "ChaCha20-Poly1305 decrypt rejects NULL iv, aad, in, out and tag");
    memset(tag, 0x5a, sizeof(tag));
    result(ccchacha20poly1305_decrypt_oneshot(default_info, key, iv, 0, NULL, 0, NULL, NULL, tag) ==
               CCERR_INTEGRITY,
           "ChaCha20-Poly1305 bad tag with no ciphertext is rejected");

    memset(wrapped, 0, sizeof(wrapped));
    wlen = sizeof(wrapped);
    result(ccwrap_auth_encrypt_withiv(NULL, ctx, 16, raw, &wlen, wrapped, iv) == CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_null, ctx, 16, raw, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, NULL, 16, raw, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, NULL, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, raw, NULL, wrapped, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, raw, &wlen, NULL, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, raw, &wlen, wrapped, NULL) ==
                   CCERR_PARAMETER,
           "key wrap rejects NULL arguments");
    result(ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 8, raw, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 20, raw, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER,
           "key wrap rejects short and unaligned raw keys");
    wlen = 16;
    result(ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, raw, &wlen, wrapped, iv) ==
               CCERR_PARAMETER,
           "key wrap rejects an undersized output length");
    wlen = sizeof(wrapped);
    result(ccwrap_auth_encrypt_withiv(&ecb_fail, ctx, 16, raw, &wlen, wrapped, iv) ==
                   CCERR_PARAMETER &&
               wlen == 0 && all_zero(wrapped, sizeof(wrapped)),
           "key wrap wipes the output when the ECB callback fails");

    olen = sizeof(out);
    result(ccwrap_auth_decrypt_withiv(NULL, ctx, 24, wrapped, &olen, out, iv) == CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_null, ctx, 24, wrapped, &olen, out, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, NULL, 24, wrapped, &olen, out, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, NULL, &olen, out, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, wrapped, NULL, out, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, wrapped, &olen, NULL, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, wrapped, &olen, out, NULL) ==
                   CCERR_PARAMETER,
           "key unwrap rejects NULL arguments");
    result(ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 16, wrapped, &olen, out, iv) ==
                   CCERR_PARAMETER &&
               ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 25, wrapped, &olen, out, iv) ==
                   CCERR_PARAMETER,
           "key unwrap rejects short and unaligned inputs");
    olen = 8;
    result(ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, wrapped, &olen, out, iv) ==
               CCERR_PARAMETER,
           "key unwrap rejects an undersized output length");
    olen = sizeof(out);
    result(ccwrap_auth_decrypt_withiv(&ecb_fail, ctx, 24, wrapped, &olen, out, iv) ==
                   CCERR_PARAMETER &&
               olen == 0,
           "key unwrap reports a failing ECB callback");

    memset(out, 0x5a, sizeof(out));
    ccpad_pkcs7_encrypt(NULL, ctx, iv, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_null_crypt, ctx, iv, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_zero_block, ctx, iv, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_big_block, ctx, iv, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_fail, NULL, iv, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_fail, ctx, NULL, 16, raw, out);
    ccpad_pkcs7_encrypt(&cbc_fail, ctx, iv, 16, NULL, out);
    ccpad_pkcs7_encrypt(&cbc_fail, ctx, iv, 16, raw, NULL);
    ccpad_pkcs7_encrypt(&cbc_fail, ctx, iv, 32, raw, out);
    result(out[0] == 0x5a, "PKCS7 CBC encrypt ignores bad modes and arguments");
    len = ccpad_pkcs7_decrypt(NULL, ctx, iv, 16, raw, out);
    result(len == 0 && ccpad_pkcs7_decrypt(&cbc_null_crypt, ctx, iv, 16, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_zero_block, ctx, iv, 16, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_big_block, ctx, iv, 16, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, NULL, iv, 16, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, NULL, 16, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 16, NULL, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 16, raw, NULL) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 8, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 20, raw, out) == 0 &&
               ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 16, raw, out) == 0,
           "PKCS7 CBC decrypt rejects bad modes, arguments, lengths and callback failures");
    memset(out, 0x5a, sizeof(out));
    len = ccpad_pkcs7_decrypt(&cbc_fail, ctx, iv, 16, raw, out);
    result(len == 0 && all_zero(out, 16) && out[16] == 0x5a,
           "PKCS7 CBC decrypt wipes its output when the cipher fails");

    memset(out, 0x5a, sizeof(out));
    ccpad_pkcs7_ecb_encrypt(NULL, ctx, 16, raw, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_null, ctx, 16, raw, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_zero_block, ctx, 16, raw, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_big_block, ctx, 16, raw, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_fail, NULL, 16, raw, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_fail, ctx, 16, NULL, out);
    ccpad_pkcs7_ecb_encrypt(&ecb_fail, ctx, 16, raw, NULL);
    ccpad_pkcs7_ecb_encrypt(&ecb_fail, ctx, 32, raw, out);
    result(out[0] == 0x5a, "PKCS7 ECB encrypt ignores bad modes and arguments");
    len = ccpad_pkcs7_ecb_decrypt(NULL, ctx, 16, raw, out);
    result(len == 0 && ccpad_pkcs7_ecb_decrypt(&ecb_null, ctx, 16, raw, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_zero_block, ctx, 16, raw, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, NULL, 16, raw, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 16, NULL, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 16, raw, NULL) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 8, raw, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 20, raw, out) == 0 &&
               ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 16, raw, out) == 0,
           "PKCS7 ECB decrypt rejects bad modes, arguments, lengths and callback failures");
    memset(out, 0x5a, sizeof(out));
    len = ccpad_pkcs7_ecb_decrypt(&ecb_fail, ctx, 16, raw, out);
    result(len == 0 && all_zero(out, 16) && out[16] == 0x5a,
           "PKCS7 ECB decrypt wipes its output when the cipher fails");

    memset(out, 0x5a, sizeof(out));
    ccpad_xts_encrypt(NULL, ctx, tweak, 16, raw, out);
    ccpad_xts_encrypt(&xts_null, ctx, tweak, 16, raw, out);
    ccpad_xts_encrypt(&xts_noop, NULL, tweak, 16, raw, out);
    ccpad_xts_encrypt(&xts_noop, ctx, NULL, 16, raw, out);
    ccpad_xts_encrypt(&xts_noop, ctx, tweak, 16, NULL, out);
    ccpad_xts_encrypt(&xts_noop, ctx, tweak, 16, raw, NULL);
    ccpad_xts_encrypt(&xts_noop, ctx, tweak, 8, raw, out);
    result(out[0] == 0x5a, "PKCS7 XTS encrypt ignores bad modes and arguments");
    ccpad_xts_encrypt(&xts_noop, ctx, tweak, 16, raw, out);
    ccpad_xts_decrypt(NULL, ctx, tweak, 16, raw, out);
    ccpad_xts_decrypt(&xts_null, ctx, tweak, 16, raw, out);
    ccpad_xts_decrypt(&xts_noop, NULL, tweak, 16, raw, out);
    ccpad_xts_decrypt(&xts_noop, ctx, NULL, 16, raw, out);
    ccpad_xts_decrypt(&xts_noop, ctx, tweak, 16, NULL, out);
    ccpad_xts_decrypt(&xts_noop, ctx, tweak, 16, raw, NULL);
    ccpad_xts_decrypt(&xts_noop, ctx, tweak, 8, raw, out);
    ccpad_xts_decrypt(&xts_noop, ctx, tweak, 16, raw, out);
    result(1, "PKCS7 XTS decrypt ignores bad modes and arguments");

    memset(&rctx, 0, sizeof(rctx));
    result(ccrc4_eay.init(NULL, 16, key) == -1 && ccrc4_eay.init(&rctx, 16, NULL) == -1,
           "ccrc4_eay init rejects NULL ctx and key");
    memset(out, 0x5a, sizeof(out));
    ccrc4_eay.crypt(NULL, 16, raw, out);
    ccrc4_eay.crypt(&rctx, 16, NULL, out);
    ccrc4_eay.crypt(&rctx, 16, raw, NULL);
    ccrc4_eay.crypt(&rctx, 0, NULL, NULL);
    result(out[0] == 0x5a, "ccrc4_eay crypt ignores NULL arguments");
}

int main(void)
{
    test_pbkdf2();
    test_nistkdf_fixed();
    test_nistkdf_published();
    test_cmac();
    test_chachapoly();
    test_wrap();
    test_padding();
    test_padding_lengths();
    test_padding_openssl();
    test_xts_and_rc4();
    test_error_paths();

    printf("libcc_kext_commoncrypto_compat: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
