/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HKDF against RFC 5869 Appendix A: A.1 to A.3 are SHA-256, A.4 to A.7 are
 * SHA-1 (A.7 is the default salt of HashLen zero bytes). Each case checks the
 * PRK, the OKM from a known PRK and the one-shot call. Further checks pin the
 * 255*HashLen limit, the empty OKM and that expansion never writes past
 * `okm_len`.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

static int failed;
static int passed;

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

static void expect(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * 128 + 1];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static unsigned char nibble(char c)
{
    return (c <= '9') ? (unsigned char)(c - '0') : (unsigned char)(c - 'a' + 10);
}

static size_t unhex(const char *text, unsigned char *out)
{
    size_t len = strlen(text) / 2;

    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(nibble(text[2 * i]) << 4 | nibble(text[2 * i + 1]));
    }
    return len;
}

#define MAXBYTES 128
#define MAXOKM (255 * 64)

/* One RFC 5869 case: PRK, expansion from that PRK, and the one-shot call. */
static void test_case(const char *name, const struct ccdigest_info *di, const char *ikm_hex,
                      const char *salt_hex, const char *info_hex, size_t okm_len,
                      const char *prk_hex, const char *okm_hex)
{
    unsigned char ikm[MAXBYTES], salt[MAXBYTES], info[MAXBYTES];
    unsigned char prk[CCK_MAX_STATE], want_prk[CCK_MAX_STATE];
    unsigned char okm[MAXBYTES];
    size_t ikm_len = unhex(ikm_hex, ikm);
    size_t salt_len = (salt_hex == NULL) ? 0 : unhex(salt_hex, salt);
    size_t info_len = (info_hex == NULL) ? 0 : unhex(info_hex, info);
    size_t prk_len = unhex(prk_hex, want_prk);
    char what[96];

    snprintf(what, sizeof(what), "%s: extract", name);
    expect_true(what,
                cchkdf_extract(di, salt_len, salt_len == 0 ? NULL : salt, ikm_len, ikm, prk) == 0);
    expect(what, prk_hex, prk, prk_len);

    snprintf(what, sizeof(what), "%s: expand", name);
    expect_true(what, cchkdf_expand(di, di->output_size, want_prk, info_len,
                                    info_len == 0 ? NULL : info, okm_len, okm) == 0);
    expect(what, okm_hex, okm, okm_len);

    snprintf(what, sizeof(what), "%s: one-shot", name);
    expect_true(what, cchkdf(di, ikm_len, ikm, salt_len, salt_len == 0 ? NULL : salt, info_len,
                             info_len == 0 ? NULL : info, okm_len, okm) == 0);
    expect(what, okm_hex, okm, okm_len);
}

static const char *const a1_ikm = "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b";
static const char *const a1_salt = "000102030405060708090a0b0c";
static const char *const a1_info = "f0f1f2f3f4f5f6f7f8f9";
static const char *const a1_prk = "077709362c2e32df0ddc3f0dc47bba63"
                                  "90b6c73bb50f9c3122ec844ad7c2b3e5";
static const char *const a1_okm = "3cb25f25faacd57a90434f64d0362f2a"
                                  "2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
                                  "34007208d5b887185865";

/* The exact 255*HashLen boundary is accepted; the first block still matches. */
static void test_max_okm(void)
{
    unsigned char prk[CCK_MAX_STATE], info[MAXBYTES], big[MAXOKM + 8];
    size_t info_len = unhex(a1_info, info);

    unhex(a1_prk, prk);
    expect_true("max: 255*32 accepted",
                cchkdf_expand(ccsha256_di(), 32, prk, info_len, info, 255 * 32, big) == 0);
    expect("max: first block", a1_okm, big, 42);
}

/* One byte past the limit is refused, and `okm` is left alone. */
static void test_overlong(void)
{
    unsigned char prk[CCK_MAX_STATE], big[255 * 32 + 16];

    unhex(a1_prk, prk);
    memset(big, 0xaa, sizeof(big));
    expect_true("overlong: 255*32+1 refused",
                cchkdf_expand(ccsha256_di(), 32, prk, 0, NULL, 255 * 32 + 1, big) != 0);
    expect_true("overlong: SHA-256 okm untouched", big[0] == 0xaa && big[255 * 32] == 0xaa);

    unhex("9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243", prk);
    expect_true("overlong: SHA-1 255*20+1 refused",
                cchkdf_expand(ccsha1_di(), 20, prk, 0, NULL, 255 * 20 + 1, big) != 0);
    expect_true("overlong: SHA-1 okm untouched", big[0] == 0xaa && big[255 * 20] == 0xaa);
}

/* A zero-length OKM succeeds and writes nothing. */
static void test_empty_okm(void)
{
    unsigned char prk[CCK_MAX_STATE], buf[8];

    unhex(a1_prk, prk);
    memset(buf, 0xaa, sizeof(buf));
    expect_true("empty okm: accepted", cchkdf_expand(ccsha256_di(), 32, prk, 0, NULL, 0, buf) == 0);
    expect_true("empty okm: untouched", buf[0] == 0xaa && buf[7] == 0xaa);
}

/* A short OKM must not spill into the bytes after it. */
static void test_canary(void)
{
    unsigned char prk[CCK_MAX_STATE], buf[50];
    int clean = 1;

    unhex(a1_prk, prk);
    memset(buf, 0xaa, sizeof(buf));
    expect_true("canary: 42 bytes accepted",
                cchkdf_expand(ccsha256_di(), 32, prk, 10, a1_info, 42, buf) == 0);
    for (size_t i = 42; i < sizeof(buf); i++) {
        if (buf[i] != 0xaa) {
            clean = 0;
        }
    }
    expect_true("canary: bytes past okm_len untouched", clean);
}

int main(void)
{
    const struct ccdigest_info *sha256 = ccsha256_di();
    const struct ccdigest_info *sha1 = ccsha1_di();

    /* RFC 5869 Appendix A test cases. */
    test_case("A.1 SHA-256 basic", sha256, a1_ikm, a1_salt, a1_info, 42, a1_prk, a1_okm);
    test_case("A.2 SHA-256 long", sha256,
              "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
              "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
              "404142434445464748494a4b4c4d4e4f",
              "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
              "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
              "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
              "b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecf"
              "d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeef"
              "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
              82, "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244",
              "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c"
              "59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71"
              "cc30c58179ec3e87c14c01d5c1f3434f1d87");
    test_case("A.3 SHA-256 empty salt and info", sha256, a1_ikm, NULL, NULL, 42,
              "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04",
              "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d"
              "9d201395faa4b61a96c8");
    test_case("A.4 SHA-1 basic", sha1, "0b0b0b0b0b0b0b0b0b0b0b", "000102030405060708090a0b0c",
              "f0f1f2f3f4f5f6f7f8f9", 42, "9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243",
              "085a01ea1b10f36933068b56efa5ad81a4f14b822f5b091568a9cdd4f155fda2"
              "c22e422478d305f3f896");
    test_case("A.5 SHA-1 long", sha1,
              "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
              "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
              "404142434445464748494a4b4c4d4e4f",
              "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
              "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
              "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
              "b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecf"
              "d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeef"
              "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
              82, "8adae09a2a307059478d309b26c4115a224cfaf6",
              "0bd770a74d1160f7c9f12cd5912a06ebff6adcae899d92191fe4305673ba2ffe"
              "8fa3f1a4e5ad79f3f334b3b202b2173c486ea37ce3d397ed034c7f9dfeb15c5e"
              "927336d0441f4c4300e2cff0d0900b52d3b4");
    test_case("A.6 SHA-1 empty salt and info", sha1, a1_ikm, NULL, NULL, 42,
              "da8c8a73c7fa77288ec6f5e7c297786aa0d32d01",
              "0ac1af7002b3d761d1e55298da9d0506b9ae52057220a306e07b6b87e8df21d0"
              "ea00033de03984d34918");
    test_case("A.7 SHA-1 default salt", sha1, "0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c", NULL,
              NULL, 42, "2adccada18779e7c2077ad2eb19d3f3e731385dd",
              "2c91117204d745f3500d636a62f64f0ab3bae548aa53d423b0d1f27ebba6f5e5"
              "673a081d70cce7acfc48");

    test_max_okm();
    test_overlong();
    test_empty_okm();
    test_canary();

    if (passed + failed != 52) {
        fprintf(stderr, "  expected 52 checks, ran %d\n", passed + failed);
        failed++;
    }
    printf("libcc_kext_hkdf: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
