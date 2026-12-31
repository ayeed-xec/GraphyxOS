/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER OBJECT IDENTIFIER encode/decode and the digest OID table.
 *
 * The expected bytes below were derived with a short base-128 encoder over
 * Python integers: write each subidentifier seven bits at a time from the least
 * significant group, set 0x80 on every group but the last, and pack the first
 * two arcs as 40 * arc[0] + arc[1]. That gives
 *
 *   2.16.840.1.101.3.4.2.1 -> 06 09 60 86 48 01 65 03 04 02 01   (SHA-256)
 *   1.2.840.113549.2.7     -> 06 08 2a 86 48 86 f7 0d 02 07      (hmacWithSHA1)
 *
 * The first is also the exported CCASN1_OID_SHA256 constant. Half of these
 * checks decode and compare arcs, so the two directions constrain each other.
 */

#include <corecrypto/ccasn1.h>

#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        printf("FAIL %s\n", what);
        failed++;
    }
}

static int bytes_eq(const uint8_t *a, const uint8_t *b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

static int arcs_eq(const uint32_t *a, const uint32_t *b, size_t n)
{
    return memcmp(a, b, n * sizeof(uint32_t)) == 0;
}

int main(void)
{
    static const uint32_t sha256_arcs[] = {2, 16, 840, 1, 101, 3, 4, 2, 1};
    static const uint8_t sha256_der[] = {0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                         0x65, 0x03, 0x04, 0x02, 0x01};
    static const uint32_t hmac_sha1_arcs[] = {1, 2, 840, 113549, 2, 7};
    static const uint8_t hmac_sha1_der[] = {0x06, 0x08, 0x2a, 0x86, 0x48,
                                            0x86, 0xf7, 0x0d, 0x02, 0x07};
    static const uint32_t sha1_arcs[] = {1, 3, 14, 3, 2, 26};
    static const uint32_t sha384_arcs[] = {2, 16, 840, 1, 101, 3, 4, 2, 2};
    static const uint32_t sha512_arcs[] = {2, 16, 840, 1, 101, 3, 4, 2, 3};
    static const uint32_t wide_arcs[] = {2, 999, 4294967295u};
    static const uint8_t wide_der[] = {0x06, 0x07, 0x88, 0x37, 0x8f, 0xff, 0xff, 0xff, 0x7f};

    static const uint8_t bad_indefinite[] = {0x06, 0x80, 0x00, 0x00};
    static const uint8_t bad_truncated[] = {0x06, 0x02, 0x2a, 0x86};
    static const uint8_t bad_nonminimal_arc[] = {0x06, 0x02, 0x80, 0x00};
    static const uint8_t bad_tag[] = {0x05, 0x00};
    static const uint8_t bad_long_len[] = {0x06, 0x81, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a};
    static const uint8_t bad_trailing[] = {0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                           0x65, 0x03, 0x04, 0x02, 0x01, 0x00};

    uint8_t out[140];
    uint32_t arcs[200];
    size_t narcs;
    size_t len;

    len = ccasn1_oid_encode(sha256_arcs, 9, out, sizeof(out));
    ok(len == sizeof(sha256_der) && bytes_eq(out, sha256_der, len), "encode SHA-256 OID");
    len = ccasn1_oid_encode(hmac_sha1_arcs, 6, out, sizeof(out));
    ok(len == sizeof(hmac_sha1_der) && bytes_eq(out, hmac_sha1_der, len),
       "encode hmacWithSHA1 OID");
    len = ccasn1_oid_encode(sha1_arcs, 6, out, sizeof(out));
    ok(len == CCASN1_OID_SHA1_LEN && bytes_eq(out, (const uint8_t *)CCASN1_OID_SHA1, len),
       "encode SHA-1 OID");
    len = ccasn1_oid_encode(sha384_arcs, 9, out, sizeof(out));
    ok(len == CCASN1_OID_SHA384_LEN && bytes_eq(out, (const uint8_t *)CCASN1_OID_SHA384, len),
       "encode SHA-384 OID");
    len = ccasn1_oid_encode(sha512_arcs, 9, out, sizeof(out));
    ok(len == CCASN1_OID_SHA512_LEN && bytes_eq(out, (const uint8_t *)CCASN1_OID_SHA512, len),
       "encode SHA-512 OID");
    len = ccasn1_oid_encode(wide_arcs, 3, out, sizeof(out));
    ok(len == sizeof(wide_der) && bytes_eq(out, wide_der, len), "encode a 32-bit arc");

    narcs = 0;
    ok(ccasn1_oid_decode(sha256_der, sizeof(sha256_der), arcs, 200, &narcs) == 0, "decode SHA-256");
    ok(narcs == 9 && arcs_eq(arcs, sha256_arcs, 9), "decode SHA-256 arcs");
    narcs = 0;
    ok(ccasn1_oid_decode(hmac_sha1_der, sizeof(hmac_sha1_der), arcs, 200, &narcs) == 0,
       "decode hmacWithSHA1");
    ok(narcs == 6 && arcs_eq(arcs, hmac_sha1_arcs, 6), "decode hmacWithSHA1 arcs");
    narcs = 0;
    ok(ccasn1_oid_decode(wide_der, sizeof(wide_der), arcs, 200, &narcs) == 0,
       "decode a 32-bit arc");
    ok(narcs == 3 && arcs_eq(arcs, wide_arcs, 3), "decode a 32-bit arc value");

    ok(ccasn1_oid_decode(bad_indefinite, sizeof(bad_indefinite), arcs, 200, &narcs) == -1,
       "reject indefinite length");
    ok(ccasn1_oid_decode(bad_truncated, sizeof(bad_truncated), arcs, 200, &narcs) == -1,
       "reject a truncated subidentifier");
    ok(ccasn1_oid_decode(bad_nonminimal_arc, sizeof(bad_nonminimal_arc), arcs, 200, &narcs) == -1,
       "reject a non-minimal subidentifier");
    ok(ccasn1_oid_decode(bad_tag, sizeof(bad_tag), arcs, 200, &narcs) == -1, "reject a wrong tag");
    ok(ccasn1_oid_decode(bad_long_len, sizeof(bad_long_len), arcs, 200, &narcs) == -1,
       "reject a non-minimal length");
    ok(ccasn1_oid_decode(bad_trailing, sizeof(bad_trailing), arcs, 200, &narcs) == -1,
       "reject trailing bytes");
    ok(ccasn1_oid_decode(sha256_der, sizeof(sha256_der), arcs, 4, &narcs) == -1,
       "reject too little arc space");

    ok(ccasn1_oid_encode(sha256_arcs, 1, out, sizeof(out)) == 0, "reject a single arc");
    {
        static const uint32_t bad_first[] = {3, 0};

        ok(ccasn1_oid_encode(bad_first, 2, out, sizeof(out)) == 0, "reject a first arc above 2");
    }
    {
        static const uint32_t bad_second[] = {0, 40};

        ok(ccasn1_oid_encode(bad_second, 2, out, sizeof(out)) == 0, "reject arc two above 39");
    }
    ok(ccasn1_oid_encode(sha256_arcs, 9, out, 10) == 0, "reject a short buffer");
    ok(ccasn1_oid_encode(sha256_arcs, 9, NULL, sizeof(out)) == 0, "reject a NULL buffer");

    {
        uint32_t long_arcs[129];
        uint8_t long_der[140];
        size_t long_len;

        long_arcs[0] = 1;
        long_arcs[1] = 2;
        for (size_t i = 2; i < 129; i++) {
            long_arcs[i] = 1;
        }
        long_len = ccasn1_oid_encode(long_arcs, 129, long_der, sizeof(long_der));
        ok(long_len == 131 && long_der[1] == 0x81 && long_der[2] == 0x80,
           "encode uses the long length form");
        narcs = 0;
        ok(ccasn1_oid_decode(long_der, long_len, arcs, 200, &narcs) == 0, "decode long form");
        ok(narcs == 129 && arcs_eq(arcs, long_arcs, 129), "decode long form arcs");
    }

    ok(ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA1, CCASN1_OID_SHA1_LEN) == ccsha1_di(),
       "lookup SHA-1");
    ok(ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA224, CCASN1_OID_SHA224_LEN) ==
           ccsha224_di(),
       "lookup SHA-224");
    ok(ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA256, CCASN1_OID_SHA256_LEN) ==
           ccsha256_di(),
       "lookup SHA-256");
    ok(ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA384, CCASN1_OID_SHA384_LEN) ==
           ccsha384_di(),
       "lookup SHA-384");
    ok(ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA512, CCASN1_OID_SHA512_LEN) ==
           ccsha512_di(),
       "lookup SHA-512");
    len = ccasn1_oid_encode(sha256_arcs, 9, out, sizeof(out));
    ok(ccdigest_oid_lookup(out, len) == ccsha256_di(), "lookup an encoded OID");
    ok(ccdigest_oid_lookup(hmac_sha1_der, sizeof(hmac_sha1_der)) == NULL,
       "lookup hmacWithSHA1 is unknown");
    ok(ccdigest_oid_lookup(sha256_der, sizeof(sha256_der) - 1) == NULL, "lookup a truncated OID");
    ok(ccdigest_oid_lookup(NULL, 0) == NULL, "lookup NULL");

    printf("libcc_kext_asn1: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
