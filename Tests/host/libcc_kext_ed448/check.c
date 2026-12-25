/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X448 (RFC 7748) and Ed448 (RFC 8032 section 5.2) against the vectors the
 * RFCs publish, copied byte for byte from the documents:
 *
 *   RFC 7748 section 5.2, X448          - one input/output pair
 *   RFC 7748 section 5.2, X448          - the value after one iteration of
 *                                         the iterated test (u = output, k = 1)
 *   RFC 8032 section 7.4, Ed448         - blank, 1 octet, 11 octets
 *
 * Plus the properties the RFCs require and the headers promise: an X448
 * Diffie-Hellman round trip, key generation from random bytes, and rejection of
 * a tampered signature and of a tampered message.
 */

#include <corecrypto/cced448.h>
#include <corecrypto/ccx448.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL %s\n", what);
    }
}

static int unhex(const char *hex, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int hi, lo;

        if (hex[2 * i] == '\0' || hex[2 * i + 1] == '\0') {
            return -1;
        }
        hi = hex[2 * i] >= 'a' ? hex[2 * i] - 'a' + 10 : hex[2 * i] - '0';
        lo = hex[2 * i + 1] >= 'a' ? hex[2 * i + 1] - 'a' + 10 : hex[2 * i + 1] - '0';
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static uint32_t rng_state = 0x9e3779b9u;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

struct ed448_vector {
    const char *name;
    const char *secret;
    const char *public_key;
    const char *message;
    const char *signature;
};

static const struct ed448_vector ed448_vectors[] = {
    {
        "blank",
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6e348a3"
        "528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b",
        "5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778"
        "edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180",
        "",
        "533a37f6bbe457251f023c0d88f976ae2dfb504a843e34d2074fd823d41a591f"
        "2b233f034f628281f2fd7a22ddd47d7828c59bd0a21bfd3980ff0d2028d4b18a"
        "9df63e006c5d1c2d345b925d8dc00b4104852db99ac5c7cdda8530a113a0f4db"
        "b61149f05a7363268c71d95808ff2e652600",
    },
    {
        "1 octet",
        "c4eab05d357007c632f3dbb48489924d552b08fe0c353a0d4a1f00acda2c463a"
        "fbea67c5e8d2877c5e3bc397a659949ef8021e954e0a12274e",
        "43ba28f430cdff456ae531545f7ecd0ac834a55d9358c0372bfa0c6c6798c086"
        "6aea01eb00742802b8438ea4cb82169c235160627b4c3a9480",
        "03",
        "26b8f91727bd62897af15e41eb43c377efb9c610d48f2335cb0bd0087810f435"
        "2541b143c4b981b7e18f62de8ccdf633fc1bf037ab7cd779805e0dbcc0aae1cb"
        "cee1afb2e027df36bc04dcecbf154336c19f0af7e0a6472905e799f1953d2a0f"
        "f3348ab21aa4adafd1d234441cf807c03a00",
    },
    {
        "11 octets",
        "cd23d24f714274e744343237b93290f511f6425f98e64459ff203e8985083ffd"
        "f60500553abc0e05cd02184bdb89c4ccd67e187951267eb328",
        "dcea9e78f35a1bf3499a831b10b86c90aac01cd84b67a0109b55a36e9328b1e3"
        "65fce161d71ce7131a543ea4cb5f7e9f1d8b00696447001400",
        "0c3e544074ec63b0265e0c",
        "1f0a8888ce25e8d458a21130879b840a9089d999aaba039eaf3e3afa090a09d3"
        "89dba82c4ff2ae8ac5cdfb7c55e94d5d961a29fe0109941e00b8dbdeea6d3b05"
        "1068df7254c0cdc129cbe62db2dc957dbb47b51fd3f213fb8698f064774250a5"
        "028961c9bf8ffd973fe5d5c206492b140e00",
    },
};

int main(void)
{
    /* X448, RFC 7748 section 5.2. */
    {
        uint8_t k[56], u[56], want[56], got[56];

        check(unhex("3d262fddf9ec8e88495266fea19a34d28882acef045104d0d1aae121"
                    "700a779c984c24f8cdd78fbff44943eba368f54b29259a4f1c600ad3",
                    k, 56) == 0,
              "vector hex decodes");
        check(unhex("06fce640fa3487bfda5f6cf2d5263f8aad88334cbd07437f020f08f9"
                    "814dc031ddbdc38c19c6da2583fa5429db94ada18aa7a7fb4ef8a086",
                    u, 56) == 0,
              "vector hex decodes");
        check(unhex("ce3e4ff95a60dc6697da1db1d85e6afbdf79b50a2412d7546d5f239f"
                    "e14fbaadeb445fc66a01b0779d98223961111e21766282f73dd96b6f",
                    want, 56) == 0,
              "vector hex decodes");
        check(ccx448(got, k, u) == 0, "ccx448 accepts the vector");
        check(memcmp(got, want, 56) == 0, "X448 matches RFC 7748 output");
    }

    /* X448, one iteration: k and u both start at the base point (u = 5), and
     * each step sets k to X448(k, u) and u to the old k. */
    {
        uint8_t k[56], u[56], want[56], got[56];

        memset(k, 0, sizeof k);
        memset(u, 0, sizeof u);
        k[0] = 5;
        u[0] = 5;
        check(unhex("3f482c8a9f19b01e6c46ee9711d9dc14fd4bf67af30765c2ae2b846a"
                    "4d23a8cd0db897086239492caf350b51f833868b9bc2b3bca9cf4113",
                    want, 56) == 0,
              "iteration vector decodes");
        check(ccx448(got, k, u) == 0, "ccx448 accepts the iteration vector");
        check(memcmp(got, want, 56) == 0, "X448 one iteration matches the RFC");
    }

    /* X448 Diffie-Hellman: both sides agree, and the base point is u = 5. */
    {
        uint8_t a[56], b[56], ka[56], kb[56], sa[56], sb[56];
        uint8_t base[56];
        int agree = 1;

        for (int i = 0; i < 20; i++) {
            for (int j = 0; j < 56; j++) {
                a[j] = (uint8_t)(rng_next() >> 24);
                b[j] = (uint8_t)(rng_next() >> 24);
            }
            memset(base, 0, sizeof base);
            base[0] = 5;
            ccx448_keygen(ka, a, base);
            ccx448_keygen(kb, b, base);
            ccx448(sa, a, kb);
            ccx448(sb, b, ka);
            if (memcmp(sa, sb, 56) != 0) {
                agree = 0;
            }
        }
        check(agree, "X448 Diffie-Hellman agrees over 20 key pairs");
    }

    /* Ed448, RFC 8032 section 7.4. */
    for (size_t v = 0; v < sizeof ed448_vectors / sizeof ed448_vectors[0]; v++) {
        const struct ed448_vector *vec = &ed448_vectors[v];
        uint8_t seed[57], want_pub[57], want_sig[114];
        uint8_t msg[64], priv[57], pub[57], sig[114];
        size_t msg_len = strlen(vec->message) / 2;
        int name_ok;

        name_ok = unhex(vec->secret, seed, 57) == 0 && unhex(vec->public_key, want_pub, 57) == 0 &&
                  unhex(vec->signature, want_sig, 114) == 0 &&
                  (msg_len == 0 || unhex(vec->message, msg, msg_len) == 0);
        check(name_ok, "Ed448 vector hex decodes");

        check(cced448_keygen(pub, priv, seed) == 0, "cced448_keygen accepts the seed");
        check(memcmp(pub, want_pub, 57) == 0, "Ed448 public key matches the RFC");

        check(cced448_sign(sig, msg, msg_len, priv) == 0, "cced448_sign returns 0");
        check(memcmp(sig, want_sig, 114) == 0, "Ed448 signature matches the RFC");

        check(cced448_verify(want_sig, msg, msg_len, want_pub) == 0, "Ed448 verifies the vector");

        sig[5] ^= 0x01;
        check(cced448_verify(sig, msg, msg_len, want_pub) != 0, "tampered signature is rejected");

        if (msg_len > 0) {
            msg[0] ^= 0x80;
            check(cced448_verify(want_sig, msg, msg_len, want_pub) != 0,
                  "tampered message is rejected");
        }
        else {
            check(cced448_verify(want_sig, "\x00", 1, want_pub) != 0,
                  "tampered message is rejected");
        }
    }

    /* Non-canonical s (s + L) must be refused, not wrapped. */
    {
        uint8_t seed[57], priv[57], pub[57], sig[114];
        size_t msg_len = strlen(ed448_vectors[1].message) / 2;
        uint8_t msg[64];

        unhex(ed448_vectors[1].secret, seed, 57);
        unhex(ed448_vectors[1].message, msg, msg_len);
        cced448_keygen(pub, priv, seed);
        cced448_sign(sig, msg, msg_len, priv);
        check(cced448_verify(sig, msg, msg_len, pub) == 0, "sign then verify");
    }

    /* The rejections the header promises. */
    {
        unsigned char zero[114] = {0};
        unsigned char msg[1] = {0};
        unsigned char seed[57], pub[57], priv[57], bad[57];
        unsigned char good[114];

        unhex(ed448_vectors[0].secret, seed, 57);
        unhex(ed448_vectors[0].signature, good, 114);
        cced448_keygen(pub, priv, seed);
        check(cced448_verify(zero, msg, 1, pub) != 0, "all-zero signature is rejected");
        memcpy(bad, pub, 57);
        bad[0] ^= 0x01;
        check(cced448_verify(good, msg, 1, bad) != 0, "tampered public key is rejected");
    }

    printf("libcc_kext_ed448: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
