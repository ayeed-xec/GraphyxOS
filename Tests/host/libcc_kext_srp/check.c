/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SRP-6a (RFC 5054) in Kernel/libcc_kext.
 *
 * The expected values are RFC 5054 Appendix B, which works the 1024-bit group
 * of Appendix A all the way through: k, x, v, A, B, u and the premaster
 * secret. Its k is H(N || PAD(g)), so a wrong padding shows up at the first
 * check rather than at the last. K is SHA-1 of the RFC's premaster secret,
 * computed with python3's hashlib, and the round trip at the end uses scalars
 * the RFC does not fix, so agreement is not a table lookup.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsrp.h>

#define EXPECTED_CHECKS 53

#define N_LEN 128
#define K_BYTES 20 /* SHA-1 */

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

/* 2*256 + 1 is enough for any value this file compares (32 bytes). */
static int matches(const unsigned char *in, size_t len, const char *want)
{
    char h[2 * N_LEN + 1];

    if (strlen(want) != 2 * len) {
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

/* RFC 5054 Appendix B. */
static const char *const rfc_s = "beb25379d1a8581eb5a727673a2441ee";
static const char *const rfc_k = "7556aa045aef2cdd07abaf0f665c3e818913186f";
static const char *const rfc_x = "94b7555aabe9127cc58ccf4993db6cf84d16c124";
static const char *const rfc_v = "7e273de8696ffc4f4e337d05b4b375beb0dde1569e8fa00a9886d8129bada1f18"
                                 "22223ca1a605b530e379ba4729fdc59f"
                                 "105b4787e5186f5c671085a1447b52a48cf1970b4fb6f8400bbf4cebfbb168152"
                                 "e08ab5ea53d15c1aff87b2b9da6e04e"
                                 "058ad51cc72bfc9033b564e26480d78e955a5e29e7ab245db2be315e2099afb";
static const char *const rfc_a = "60975527035cf2ad1989806f0407210bc81edc04e2762a56afd529ddda2d4393";
static const char *const rfc_b = "e487cb59d31ac550471e81f00f6928e01dda08e974a004f49e61f5d105284d20";
static const char *const rfc_A = "61d5e490f6f1b79547b0704c436f523dd0e560f0c64115bb72557ec44352e8903"
                                 "211c04692272d8b2d1a5358a2cf1b6e"
                                 "0bfcf99f921530ec8e39356179eae45e42ba92aeaced825171e1e8b9af6d9c03e"
                                 "1327f44be087ef06530e69f66615261"
                                 "eef54073ca11cf5858f0edfdfe15efeab349ef5d76988a3672fac47b0769447b";
static const char *const rfc_B = "bd0c61512c692c0cb6d041fa01bb152d4916a1e77af46ae105393011baf38964d"
                                 "c46a0670dd125b95a981652236f99d9"
                                 "b681cbf87837ec996c6da04453728610d0c6ddb58b318885d7d82c7f8deb75ce7"
                                 "bd4fbaa37089e6f9c6059f388838e7a"
                                 "00030b331eb76840910440b1b27aaeaeeb4012b7d7665238a8e3fb004b117b58";
static const char *const rfc_u = "ce38b9593487da98554ed47d70a7ae5f462ef019";
static const char *const rfc_S = "b0dc82babcf30674ae450c0287745e7990a3381f63b387aaf271a10d233861e35"
                                 "9b48220f7c4693c9ae12b0a6f67809f"
                                 "0876e2d013800d6c41bb59b6d5979b5c00a172b4a2a5903a0bdcaf8a709585eb2"
                                 "afafa8f3499b200210dcc1f10eb3394"
                                 "3cd67fc88a2f39a4be5bec4ec0a3212dc346d7e474b29ede8a469ffeca686e5a";
static const char *const rfc_K = "017eefa1cefc5c2e626e21598987f31e0f1b11bb";

int main(void)
{
    const struct ccdigest_info *di = &ccsha1_ltc_di;
    const struct ccsrp_group *gp = &ccsrp_group_1024;
    unsigned char salt[16], k[K_BYTES], x[K_BYTES], v[N_LEN], A[N_LEN], B[N_LEN], u[K_BYTES];
    unsigned char a[32], b[32], S[N_LEN], S2[N_LEN], K[K_BYTES], K2[K_BYTES];
    unsigned char u_bad[K_BYTES], B_bad[N_LEN];
    struct ccsrp_group even = *gp;
    static const unsigned char even_n[8] = {0, 0, 0, 0, 0, 0, 0, 2};
    struct ccsrp_group tiny = *gp;

    expect(gp != NULL && gp->n_len == N_LEN, "the 1024-bit group is the RFC's width");

    if (unhex(rfc_s, salt, sizeof(salt)) != 0 || unhex(rfc_a, a, sizeof(a)) != 0 ||
        unhex(rfc_b, b, sizeof(b)) != 0) {
        fprintf(stderr, "malformed vector\n");
        return 1;
    }

    expect(ccsrp_k(di, gp, k) == 0 && matches(k, sizeof(k), rfc_k), "k = H(N || PAD(g))");
    expect(ccsrp_x(di, salt, sizeof(salt), "alice", 5, "password123", 11, x) == 0 &&
               matches(x, sizeof(x), rfc_x),
           "x = H(s || H(I:P))");
    expect(ccsrp_verifier(gp, x, sizeof(x), v) == 0 && matches(v, sizeof(v), rfc_v),
           "v = g^x mod N");
    expect(ccsrp_client_public(gp, a, sizeof(a), A) == 0 && matches(A, sizeof(A), rfc_A),
           "A = g^a mod N");
    expect(ccsrp_server_public(gp, k, sizeof(k), v, b, sizeof(b), B) == 0 &&
               matches(B, sizeof(B), rfc_B),
           "B = k*v + g^b mod N");
    expect(ccsrp_u(di, A, B, sizeof(A), u) == 0 && matches(u, sizeof(u), rfc_u),
           "u = H(PAD(A) || PAD(B))");
    expect(ccsrp_client_secret(gp, B, k, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u), S) ==
                   0 &&
               matches(S, sizeof(S), rfc_S),
           "the client's premaster secret is the RFC's");
    expect(ccsrp_server_secret(gp, A, v, u, sizeof(u), b, sizeof(b), S2) == 0 &&
               memcmp(S, S2, sizeof(S)) == 0,
           "the server's premaster secret is the same");
    expect(ccsrp_session_key(di, S, sizeof(S), K) == 0 && matches(K, sizeof(K), rfc_K), "K = H(S)");

    /* A full handshake with scalars the RFC does not fix. */
    {
        static const unsigned char a2[32] = {0x11, 0x22, 0x33, 0x44, 0x55};
        static const unsigned char b2[32] = {0x66, 0x77, 0x88, 0x99, 0xaa};
        unsigned char A2[N_LEN], B2[N_LEN], u2[K_BYTES];

        (void)ccsrp_client_public(gp, a2, sizeof(a2), A2);
        (void)ccsrp_server_public(gp, k, sizeof(k), v, b2, sizeof(b2), B2);
        (void)ccsrp_u(di, A2, B2, sizeof(A2), u2);
        expect(ccsrp_client_secret(gp, B2, k, sizeof(k), x, sizeof(x), a2, sizeof(a2), u2,
                                   sizeof(u2), S) == 0 &&
                   ccsrp_server_secret(gp, A2, v, u2, sizeof(u2), b2, sizeof(b2), S2) == 0 &&
                   memcmp(S, S2, sizeof(S)) == 0,
               "a fresh handshake agrees on the secret");
        expect(ccsrp_session_key(di, S, sizeof(S), K) == 0 &&
                   ccsrp_session_key(di, S2, sizeof(S2), K2) == 0 && memcmp(K, K2, sizeof(K)) == 0,
               "a fresh handshake agrees on the session key");

        /* A server that used a different u must not reach the same secret. */
        memcpy(u_bad, u2, sizeof(u_bad));
        u_bad[K_BYTES - 1] ^= 0x01;
        (void)ccsrp_server_secret(gp, A2, v, u_bad, sizeof(u_bad), b2, sizeof(b2), S2);
        expect(memcmp(S, S2, sizeof(S)) != 0, "a different u gives a different secret");
    }

    /* Refusals: a public value at or above N, a zero value, NULL arguments. */
    memcpy(B_bad, B, sizeof(B_bad));
    memset(B_bad, 0xff, sizeof(B_bad));
    expect(ccsrp_client_secret(gp, B_bad, k, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u),
                               S) != 0,
           "a B at or above N is refused");
    memset(S2, 0, sizeof(S2));
    expect(memcmp(S, S2, sizeof(S)) == 0, "a refused B leaves no secret in the output");
    memset(A, 0, sizeof(A));
    expect(ccsrp_server_secret(gp, A, v, u, sizeof(u), b, sizeof(b), S) != 0,
           "an A of zero is refused");
    expect(ccsrp_k(di, NULL, k) != 0, "k refuses a NULL group");
    expect(ccsrp_u(di, NULL, B, sizeof(B), u) != 0, "u refuses a NULL A");
    expect(ccsrp_verifier(gp, NULL, 0, v) != 0, "the verifier refuses a NULL exponent");
    expect(ccsrp_x(di, NULL, 0, "alice", 5, "password123", 11, x) != 0, "x refuses a NULL salt");

    /* Groups this arithmetic cannot take. */
    even.n = even_n;
    even.n_len = sizeof(even_n);
    expect(ccsrp_k(di, &even, k) != 0, "an even modulus is refused");
    tiny.n_len = N_LEN - 1;
    expect(ccsrp_k(di, &tiny, k) != 0,
           "a group width that is not a whole number of words is refused");

    /*
     * Every entry point refuses the arguments the header promises to: NULL
     * buffers, a NULL group, a zero width. These are branches too, and a
     * caller that gets -1 learns nothing about the group.
     */
    expect(ccsrp_k(NULL, gp, k) != 0, "k refuses a NULL digest");
    expect(ccsrp_k(di, gp, NULL) != 0, "k refuses a NULL output");
    expect(ccsrp_k(di, &even, NULL) != 0, "k refuses a NULL output before it looks at the group");
    expect(ccsrp_x(NULL, salt, sizeof(salt), "alice", 5, "password123", 11, x) != 0,
           "x refuses a NULL digest");
    expect(ccsrp_x(di, salt, sizeof(salt), "alice", 5, "password123", 11, NULL) != 0,
           "x refuses a NULL output");
    expect(ccsrp_x(di, salt, sizeof(salt), NULL, 5, "password123", 11, x) != 0,
           "x refuses a NULL username of non-zero length");
    expect(ccsrp_x(di, salt, sizeof(salt), "alice", 5, NULL, 11, x) != 0,
           "x refuses a NULL password of non-zero length");
    expect(ccsrp_verifier(gp, x, sizeof(x), NULL) != 0, "the verifier refuses a NULL output");
    expect(ccsrp_client_public(gp, a, sizeof(a), NULL) != 0,
           "the client public value refuses NULL");
    expect(ccsrp_client_public(NULL, a, sizeof(a), A) != 0,
           "the client public value needs a group");
    expect(ccsrp_server_public(gp, NULL, sizeof(k), v, b, sizeof(b), B) != 0,
           "the server public value refuses a NULL k");
    expect(ccsrp_server_public(gp, k, sizeof(k), NULL, b, sizeof(b), B) != 0,
           "the server public value refuses a NULL verifier");
    expect(ccsrp_server_public(gp, k, sizeof(k), v, b, sizeof(b), NULL) != 0,
           "the server public value refuses a NULL output");
    expect(ccsrp_server_public(gp, k, sizeof(k), v, NULL, sizeof(b), B) != 0,
           "the server public value refuses a NULL b");
    expect(ccsrp_verifier(gp, x, sizeof(x), v) == 0, "the verifier still works after the refusals");
    expect(ccsrp_u(di, A, NULL, sizeof(A), u) != 0, "u refuses a NULL B");
    expect(ccsrp_u(di, A, B, 0, u) != 0, "u refuses a zero width");
    expect(ccsrp_u(NULL, A, B, sizeof(A), u) != 0, "u refuses a NULL digest");
    expect(ccsrp_client_secret(gp, NULL, k, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u),
                               S) != 0,
           "the client secret refuses a NULL B");
    expect(ccsrp_client_secret(gp, B, NULL, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u),
                               S) != 0,
           "the client secret refuses a NULL k");
    expect(ccsrp_client_secret(gp, B, k, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u),
                               NULL) != 0,
           "the client secret refuses a NULL output");
    expect(ccsrp_client_secret(gp, B, k, sizeof(k), NULL, 0, a, sizeof(a), u, sizeof(u), S) != 0,
           "the client secret refuses a NULL x");
    expect(ccsrp_client_secret(NULL, B, k, sizeof(k), x, sizeof(x), a, sizeof(a), u, sizeof(u),
                               S) != 0,
           "the client secret needs a group");
    expect(ccsrp_server_secret(gp, NULL, v, u, sizeof(u), b, sizeof(b), S) != 0,
           "the server secret refuses a NULL A");
    expect(ccsrp_server_secret(gp, A, NULL, u, sizeof(u), b, sizeof(b), S) != 0,
           "the server secret refuses a NULL verifier");
    expect(ccsrp_server_secret(gp, A, v, u, sizeof(u), b, sizeof(b), NULL) != 0,
           "the server secret refuses a NULL output");
    expect(ccsrp_server_secret(gp, A, v, NULL, sizeof(u), b, sizeof(b), S) != 0,
           "the server secret refuses a NULL u");
    expect(ccsrp_server_secret(gp, A, v, u, sizeof(u), NULL, sizeof(b), S) != 0,
           "the server secret refuses a NULL b");
    expect(ccsrp_session_key(NULL, S, sizeof(S), K) != 0, "the session key refuses a NULL digest");
    expect(ccsrp_session_key(di, S, 0, K) != 0, "the session key refuses a zero length");
    expect(ccsrp_session_key(di, S, sizeof(S), NULL) != 0, "the session key refuses a NULL output");

    printf("libcc_kext_srp: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
