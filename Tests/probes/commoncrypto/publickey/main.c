// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What CommonCrypto's numbers, DH, EC and RSA do where neither a standard nor one of
// its published tests says. The SDK has the names but not the headers, so they are
// declared here from the published ones. Keys are made for each run and none is
// printed: a line has lengths, counts and status codes, or a result of fixed input.
// A question that may crash is asked in a child, whose signal is the answer.
// Spec: Docs/spec/commoncrypto.md, "Answers only a Mac has".

#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/wait.h>

#include "../../probe.h"

typedef struct number *number_t;
typedef struct rsa *rsa_t;
typedef struct ec *ec_t;
typedef struct dh *dh_t;

number_t CCCreateBigNum(int32_t *status);
number_t CCBigNumFromHexString(int32_t *status, const char *in);
number_t CCBigNumFromDecimalString(int32_t *status, const char *in);
number_t CCBigNumFromData(int32_t *status, const void *in, size_t len);
number_t CCBigNumCreateRandom(int32_t *status, int bits, int top, int bottom);
char *CCBigNumToHexString(int32_t *status, number_t bn);
char *CCBigNumToDecimalString(int32_t *status, number_t bn);
int32_t CCBigNumDiv(number_t quotient, number_t remainder, number_t a, number_t b);
int32_t CCBigNumMod(number_t result, number_t a, number_t modulus);
int32_t CCBigNumModExp(number_t result, number_t a, number_t power, number_t modulus);
int32_t CCBigNumMulMod(number_t result, number_t a, number_t b, number_t modulus);
int32_t CCBigNumModI(uint32_t *result, number_t a, uint32_t modulus);
int32_t CCBigNumMul(number_t result, number_t a, number_t b);
int32_t CCBigNumSub(number_t result, number_t a, number_t b);
int32_t CCBigNumSubI(number_t result, number_t a, uint32_t b);
int32_t CCBigNumAddI(number_t result, number_t a, uint32_t b);
size_t CCBigNumToData(int32_t *status, number_t bn, void *to);
int32_t CCBigNumRightShift(number_t result, number_t a, uint32_t digits);
int CCBigNumCompare(number_t a, number_t b);
uint32_t CCBigNumBitCount(number_t bn);
void CCBigNumFree(number_t bn);

dh_t CCDHCreate(uint32_t group);
void CCDHRelease(dh_t ref);
int CCDHGenerateKey(dh_t ref, void *output, size_t *size);
int CCDHComputeKey(unsigned char *key, size_t *size, const void *peer, size_t peer_size, dh_t ref);

int32_t CCECCryptorGeneratePair(size_t bits, ec_t *pub, ec_t *priv);
int32_t CCECCryptorImportKey(uint32_t format, const void *in, size_t size, uint32_t type,
                             ec_t *key);
int32_t CCECCryptorExportKey(uint32_t format, void *out, size_t *size, uint32_t type, ec_t key);
int32_t CCECCryptorGetKeyComponents(ec_t key, size_t *bits, uint8_t *x, size_t *x_size, uint8_t *y,
                                    size_t *y_size, uint8_t *d, size_t *d_size);
void CCECCryptorRelease(ec_t key);

int32_t CCRSACryptorGeneratePair(size_t bits, uint32_t e, rsa_t *pub, rsa_t *priv);
int32_t CCRSACryptorImport(const void *in, size_t size, rsa_t *key);
int32_t CCRSACryptorExport(rsa_t key, void *out, size_t *size);
int32_t CCRSACryptorCrypt(rsa_t key, const void *in, size_t in_size, void *out, size_t *size);
int32_t CCRSACryptorDecrypt(rsa_t key, uint32_t padding, const void *in, size_t in_size, void *out,
                            size_t *size, const void *tag, size_t tag_size, uint32_t digest);
int32_t CCRSAGetKeyComponents(rsa_t key, uint8_t *n, size_t *n_size, uint8_t *e, size_t *e_size,
                              uint8_t *p, size_t *p_size, uint8_t *q, size_t *q_size);
int32_t CCRSACryptorCreateFromData(uint32_t type, const uint8_t *n, size_t n_size, const uint8_t *e,
                                   size_t e_size, const uint8_t *p, size_t p_size, const uint8_t *q,
                                   size_t q_size, rsa_t *key);
void CCRSACryptorRelease(rsa_t key);

uint32_t CCDesCBCCksum(void *in, void *out, size_t size, void *key, size_t key_size, void *iv);

enum { BINARY = 0, COMPACT = 2 };
enum { PUBLIC = 0, PRIVATE = 1 };

// One question in a child: what it prints, or the signal that ended it. A child that
// blocks has the alarm probe_enter() set for its parent.
static void ask(const char *check, void (*question)(const char *))
{
    int state = 0;
    pid_t child;

    fflush(stdout);
    child = fork();
    must(child >= 0, "fork");
    if (child == 0) {
        alarm(10);
        question(check);
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(child, &state, 0) == child, "waitpid");
    if (WIFSIGNALED(state))
        printf("%s signal=%d\n", check, WTERMSIG(state));
}

static void hex(const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++)
        printf("%02x", bytes[i]);
}

// ---- numbers

static number_t from_hex(const char *text)
{
    int32_t status = 0;
    number_t made = CCBigNumFromHexString(&status, text);

    must(made != NULL, "CCBigNumFromHexString");
    return made;
}

static void show(const char *check, const char *what, int32_t status, number_t bn)
{
    int32_t shown = 0;
    char *text = bn == NULL ? NULL : CCBigNumToHexString(&shown, bn);

    printf("%s %s status=%d hex=%s\n", check, what, status, text == NULL ? "(null)" : text);
    free(text);
}

static void divide_by_zero(const char *check)
{
    int32_t status = 0;
    number_t quotient = CCCreateBigNum(&status), rest = CCCreateBigNum(&status);

    status = CCBigNumDiv(quotient, rest, from_hex("1234"), from_hex("0"));
    show(check, "quotient", status, quotient);
    show(check, "remainder", status, rest);
}

static void modulo_zero(const char *check)
{
    int32_t status = 0;
    number_t rest = CCCreateBigNum(&status);

    status = CCBigNumMod(rest, from_hex("1234"), from_hex("0"));
    show(check, "remainder", status, rest);
}

static void power(const char *check, const char *base, const char *to, const char *modulus)
{
    int32_t status = 0;
    number_t result = CCCreateBigNum(&status);

    status = CCBigNumModExp(result, from_hex(base), from_hex(to), from_hex(modulus));
    show(check, modulus, status, result);
}

static void power_even(const char *check)
{
    power(check, "3", "5", "64");
    power(check, "3", "5", "10000000000000000");
}

static void power_zero(const char *check)
{
    power(check, "3", "5", "0");
}

static void power_one(const char *check)
{
    power(check, "3", "5", "1");
    power(check, "0", "0", "1");
}

static void number_text(const char *check)
{
    static const char *const texts[] = {"",    "-",  "-0",   "0",  "-1a", "+1a",
                                        " 1a", "1A", "0x1a", "1g", "001a"};

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        int32_t status = 0;
        number_t bn = CCBigNumFromHexString(&status, texts[i]);
        char *text;

        printf("%s-hex in=\"%s\" ", check, texts[i]);
        show("->", "number", status, bn);
        status = 0;
        bn = CCBigNumFromDecimalString(&status, texts[i]);
        text = bn == NULL ? NULL : CCBigNumToDecimalString(&status, bn);
        printf("%s-decimal in=\"%s\" status=%d out=%s\n", check, texts[i], status,
               text == NULL ? "(null)" : text);
    }
}

// The published loop for these bits may never end, so each request has a child and
// 256 numbers of it; an alarm is the answer then.
static const int random_asked[][3] = {{64, 0, 0}, {64, 64, 0}, {64, 1, 0}, {64, 0, 1},  {64, 32, 8},
                                      {8, 8, 8},  {8, 8, 9},   {8, 8, 32}, {64, 65, 0}, {0, 0, 0},
                                      {-1, 0, 0}, {64, -1, 0}, {64, 8, -1}};
static const int *random_now;

static void number_random(const char *check)
{
    const int *asked = random_now;
    uint32_t least = UINT32_MAX, most = 0;
    int32_t status = 0;
    int none = 0;

    printf("%s bits=%d top=%d bottom=%d ", check, asked[0], asked[1], asked[2]);
    fflush(stdout);
    for (int turn = 0; turn < 256; turn++) {
        number_t bn = CCBigNumCreateRandom(&status, asked[0], asked[1], asked[2]);

        if (bn == NULL) {
            none++;
            continue;
        }
        uint32_t bits = CCBigNumBitCount(bn);
        least = bits < least ? bits : least;
        most = bits > most ? bits : most;
        CCBigNumFree(bn);
    }
    printf("status=%d null=%d least=%d most=%u\n", status, none, (int)least, most);
}

// Is a result without an answer set to 0, or left as it was? It holds 77 before.
static void no_answer(const char *check)
{
    static const char *const moduli[] = {"0", "-7"};
    int32_t status = 0;

    for (size_t i = 0; i < 2; i++) {
        number_t quotient = from_hex("77"), rest = from_hex("77");
        uint32_t small = 0x77;

        printf("%s by=%s ", check, moduli[i]);
        status = CCBigNumDiv(quotient, rest, from_hex("1234"), from_hex(moduli[i]));
        show("divide", "quotient", status, quotient);
        show(check, "remainder", status, rest);
        rest = from_hex("77");
        status = CCBigNumMod(rest, from_hex("1234"), from_hex(moduli[i]));
        show(check, "modulo", status, rest);
        rest = from_hex("77");
        status = CCBigNumMulMod(rest, from_hex("12"), from_hex("34"), from_hex(moduli[i]));
        show(check, "multiply", status, rest);
        if (i == 0) {
            status = CCBigNumModI(&small, from_hex("1234"), 0);
            printf("%s small status=%d result=%x\n", check, status, small);
        }
    }
    number_t result = from_hex("77");
    status = CCBigNumModExp(result, from_hex("3"), from_hex("5"), from_hex("64"));
    show(check, "power-even", status, result);
}

// ---- DH and EC: are leading zero bytes kept?

static void dh_public(const char *check)
{
    size_t shortest = SIZE_MAX, longest = 0;
    int zero_first = 0;

    for (int turn = 0; turn < 1200; turn++) {
        uint8_t pub[256];
        size_t size = sizeof(pub);
        dh_t ref = CCDHCreate(1);

        must(ref != NULL && CCDHGenerateKey(ref, pub, &size) != -1, "CCDHGenerateKey");
        shortest = size < shortest ? size : shortest;
        longest = size > longest ? size : longest;
        zero_first += pub[0] == 0;
        CCDHRelease(ref);
    }
    printf("%s keys=1200 shortest=%zu longest=%zu first-byte-zero=%d\n", check, shortest, longest,
           zero_first);
}

static void dh_peer(const char *check, const char *what, uint8_t byte, size_t size)
{
    uint8_t pub[256], peer[256] = {0}, key[256];
    size_t pub_size = sizeof(pub), key_size = sizeof(key);
    dh_t ref = CCDHCreate(1);
    int rc;

    must(ref != NULL && CCDHGenerateKey(ref, pub, &pub_size) != -1, "CCDHGenerateKey");
    peer[size - 1] = byte;
    rc = CCDHComputeKey(key, &key_size, peer, size, ref);
    printf("%s peer=%s bytes=%zu ret=%d size=%zu\n", check, what, size, rc, key_size);
    CCDHRelease(ref);
}

static void dh_peers(const char *check)
{
    dh_peer(check, "0", 0, 192);
    dh_peer(check, "1", 1, 192);
    dh_peer(check, "2", 2, 192);
    dh_peer(check, "2", 2, 1);
    dh_peer(check, "2", 2, 200);
}

// The values around the prime of RFC 3526 group 5, which starts and ends in 64 ones.
static void dh_edge(const char *check)
{
    static const char prime[] = "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
                                "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
                                "4FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
                                "EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF05"
                                "98DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB"
                                "9ED529077096966D670C354E4ABC9804F1746C08CA237327FFFFFFFFFFFFFFFF";
    int32_t status = 0;

    for (int away = -2; away <= 1; away++) {
        uint8_t pub[256], peer[256] = {0}, key[256];
        size_t pub_size = sizeof(pub), key_size = sizeof(key);
        dh_t ref = CCDHCreate(1);
        number_t value = from_hex(prime);
        size_t size;
        int rc;

        must(ref != NULL && CCDHGenerateKey(ref, pub, &pub_size) != -1, "CCDHGenerateKey");
        must((away < 0 ? CCBigNumSubI(value, value, (uint32_t)-away)
                       : CCBigNumAddI(value, value, (uint32_t)away)) == 0,
             "CCBigNumAddI");
        size = CCBigNumToData(&status, value, peer);
        rc = CCDHComputeKey(key, &key_size, peer, size, ref);
        printf("%s peer=prime%+d bytes=%zu ret=%d room-kept=%d\n", check, away, size, rc,
               key_size == sizeof(key));
        CCDHRelease(ref);
    }
}

static void ec_components(const char *check)
{
    size_t shortest[3] = {99, 99, 99}, longest[3] = {0};

    for (int turn = 0; turn < 1500; turn++) {
        uint8_t part[3][66];
        size_t bits = 0, size[3] = {66, 66, 66};
        ec_t pub, priv;

        must(CCECCryptorGeneratePair(256, &pub, &priv) == 0, "CCECCryptorGeneratePair");
        must(CCECCryptorGetKeyComponents(priv, &bits, part[0], &size[0], part[1], &size[1], part[2],
                                         &size[2]) == 0,
             "CCECCryptorGetKeyComponents");
        for (int i = 0; i < 3; i++) {
            shortest[i] = size[i] < shortest[i] ? size[i] : shortest[i];
            longest[i] = size[i] > longest[i] ? size[i] : longest[i];
        }
        CCECCryptorRelease(pub);
        CCECCryptorRelease(priv);
    }
    printf("%s keys=1500 x=%zu..%zu y=%zu..%zu d=%zu..%zu\n", check, shortest[0], longest[0],
           shortest[1], longest[1], shortest[2], longest[2]);
}

static void ec_compact(const char *check)
{
    int refused = 0, taken = 0;
    int32_t status = 0, last = 0;
    size_t size = 0;

    for (int turn = 0; turn < 64; turn++) {
        uint8_t out[200];
        ec_t pub, priv, back = NULL;

        must(CCECCryptorGeneratePair(256, &pub, &priv) == 0, "CCECCryptorGeneratePair");
        size = sizeof(out);
        status = CCECCryptorExportKey(COMPACT, out, &size, PUBLIC, pub);
        if (status != 0) {
            refused++;
            last = status;
        }
        else if (CCECCryptorImportKey(COMPACT, out, size, PUBLIC, &back) == 0) {
            taken++;
            CCECCryptorRelease(back);
        }
        CCECCryptorRelease(pub);
        CCECCryptorRelease(priv);
    }
    printf("%s keys=64 refused=%d refused-status=%d size=%zu taken-back=%d\n", check, refused, last,
           size, taken);
}

// ---- RSA

struct parts {
    uint8_t n[600], e[600], p[300], q[300];
    size_t n_size, e_size, p_size, q_size;
};

static void rsa_parts(rsa_t key, struct parts *parts)
{
    parts->n_size = parts->e_size = sizeof(parts->n);
    parts->p_size = parts->q_size = sizeof(parts->p);
    must(CCRSAGetKeyComponents(key, parts->n, &parts->n_size, parts->e, &parts->e_size, parts->p,
                               &parts->p_size, parts->q, &parts->q_size) == 0,
         "CCRSAGetKeyComponents");
}

static void rsa_pair(size_t bits, rsa_t *pub, rsa_t *priv)
{
    must(CCRSACryptorGeneratePair(bits, 65537, pub, priv) == 0, "CCRSACryptorGeneratePair");
}

// d is below half of (p-1)(q-1) in every key when it is made modulo their lcm.
static void rsa_exponent(const char *check)
{
    int above = 0;

    for (int turn = 0; turn < 24; turn++) {
        struct parts parts;
        int32_t status = 0;
        number_t phi = CCCreateBigNum(&status), p, q, d;
        rsa_t pub, priv;

        rsa_pair(1024, &pub, &priv);
        rsa_parts(priv, &parts);
        p = CCBigNumFromData(&status, parts.p, parts.p_size);
        q = CCBigNumFromData(&status, parts.q, parts.q_size);
        d = CCBigNumFromData(&status, parts.e, parts.e_size);
        CCBigNumSubI(p, p, 1);
        CCBigNumSubI(q, q, 1);
        CCBigNumMul(phi, p, q);
        CCBigNumRightShift(phi, phi, 1);
        above += CCBigNumCompare(d, phi) > 0;
        CCBigNumFree(p);
        CCBigNumFree(q);
        CCBigNumFree(d);
        CCBigNumFree(phi);
        CCRSACryptorRelease(pub);
        CCRSACryptorRelease(priv);
    }
    printf("%s keys=24 above-half-of-phi=%d\n", check, above);
}

static void rsa_generate(const char *check)
{
    static const struct {
        size_t bits;
        uint32_t e;
    } asked[] = {{512, 65537}, {1023, 65537}, {1024, 0},     {1024, 1},     {1024, 2},
                 {1024, 3},    {1024, 65536}, {1025, 65537}, {8192, 65537}, {0, 65537}};

    // 8192 bits are refused or take minutes; the alarm of the child is the answer then.
    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        rsa_t pub = NULL, priv = NULL;
        int32_t status;

        printf("%s bits=%zu e=%u ", check, asked[i].bits, asked[i].e);
        fflush(stdout);
        status = CCRSACryptorGeneratePair(asked[i].bits, asked[i].e, &pub, &priv);
        printf("status=%d keys=%d%d\n", status, pub != NULL, priv != NULL);
    }
}

static void rsa_crypt(const char *check)
{
    uint8_t in[256] = {0}, out[512];
    static const size_t rooms[] = {255, 256, 257, 512};
    static const size_t inputs[] = {1, 255, 256};
    rsa_t pub, priv;

    rsa_pair(2048, &pub, &priv);
    in[0] = 2;
    for (size_t i = 0; i < 3; i++)
        for (size_t j = 0; j < 4; j++) {
            size_t size = rooms[j];
            const int32_t status = CCRSACryptorCrypt(pub, in, inputs[i], out, &size);

            printf("%s in=%zu room=%zu status=%d size=%zu\n", check, inputs[i], rooms[j], status,
                   size);
        }
}

static void rsa_decrypt_padding(const char *check)
{
    static const uint32_t paddings[] = {0, 1000, 1003, 1004, 1005, 1006, 9999};
    uint8_t in[128] = {0}, out[128];
    rsa_t pub, priv;

    rsa_pair(1024, &pub, &priv);
    in[127] = 9;
    for (size_t i = 0; i < sizeof(paddings) / sizeof(paddings[0]); i++) {
        size_t size = sizeof(out);
        int32_t status;

        memset(out, 0xa5, sizeof(out));
        status = CCRSACryptorDecrypt(priv, paddings[i], in, 128, out, &size, NULL, 0, 10);
        printf("%s padding=%u status=%d size=%zu out-written=%d\n", check, paddings[i], status,
               size, out[0] != 0xa5 || out[127] != 0xa5);
    }
}

// The tag and length of a DER value; gives the size of both.
static size_t der(uint8_t *out, uint8_t tag, size_t size)
{
    out[0] = tag;
    if (size < 128) {
        out[1] = (uint8_t)size;
        return 2;
    }
    if (size < 256) {
        out[1] = 0x81;
        out[2] = (uint8_t)size;
        return 3;
    }
    out[1] = 0x82;
    out[2] = (uint8_t)(size >> 8);
    out[3] = (uint8_t)size;
    return 4;
}

static void rsa_containers(const char *check)
{
    static const uint8_t algorithm[] = {0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
                                        0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00};
    uint8_t key[2400], body[2600], file[2700];
    size_t size = sizeof(key), used, front;
    rsa_t pub, priv, back;
    int32_t status;

    rsa_pair(1024, &pub, &priv);
    must(CCRSACryptorExport(pub, key, &size) == 0, "CCRSACryptorExport");
    printf("%s export=public size=%zu tag=%02x\n", check, size, key[0]);

    // SubjectPublicKeyInfo: { algorithm, BIT STRING { 0, key } }
    memcpy(body, algorithm, sizeof(algorithm));
    used = sizeof(algorithm);
    used += der(body + used, 0x03, size + 1);
    body[used++] = 0;
    memcpy(body + used, key, size);
    used += size;
    front = der(file, 0x30, used);
    memcpy(file + front, body, used);
    back = NULL;
    status = CCRSACryptorImport(file, front + used, &back);
    printf("%s import=spki status=%d key=%d\n", check, status, back != NULL);

    // PrivateKeyInfo: { 0, algorithm, OCTET STRING { key } }
    size = sizeof(key);
    must(CCRSACryptorExport(priv, key, &size) == 0, "CCRSACryptorExport");
    printf("%s export=private size=%zu tag=%02x\n", check, size, key[0]);
    memcpy(body, "\x02\x01\x00", 3);
    memcpy(body + 3, algorithm, sizeof(algorithm));
    used = 3 + sizeof(algorithm);
    used += der(body + used, 0x04, size);
    memcpy(body + used, key, size);
    used += size;
    front = der(file, 0x30, used);
    memcpy(file + front, body, used);
    back = NULL;
    status = CCRSACryptorImport(file, front + used, &back);
    printf("%s import=pkcs8 status=%d key=%d\n", check, status, back != NULL);
}

static void rsa_from_data(const char *check)
{
    static const uint8_t e[] = {1, 0, 1};
    struct parts a, b;
    rsa_t pub, priv, key;
    int32_t status;

    rsa_pair(1024, &pub, &priv);
    rsa_parts(priv, &a);
    rsa_pair(1024, &pub, &priv);
    rsa_parts(priv, &b);
    printf("%s sizes n=%zu d=%zu p=%zu q=%zu\n", check, a.n_size, a.e_size, a.p_size, a.q_size);
    key = NULL;
    status = CCRSACryptorCreateFromData(PRIVATE, a.n, a.n_size, e, 3, a.p, a.p_size, a.q, a.q_size,
                                        &key);
    printf("%s primes=right status=%d\n", check, status);
    status = CCRSACryptorCreateFromData(PRIVATE, a.n, a.n_size, e, 3, a.q, a.q_size, a.p, a.p_size,
                                        &key);
    printf("%s primes=exchanged status=%d\n", check, status);
    status = CCRSACryptorCreateFromData(PRIVATE, a.n, a.n_size, e, 3, a.p, a.p_size, b.q, b.q_size,
                                        &key);
    printf("%s primes=of-another-key status=%d\n", check, status);
    a.p[a.p_size - 1] ^= 2;
    status = CCRSACryptorCreateFromData(PRIVATE, a.n, a.n_size, e, 3, a.p, a.p_size, a.q, a.q_size,
                                        &key);
    printf("%s primes=one-bit-changed status=%d\n", check, status);
    status = CCRSACryptorCreateFromData(PUBLIC, a.n, 64, e, 3, NULL, 0, NULL, 0, &key);
    printf("%s modulus=512-bits status=%d\n", check, status);
}

// A public key whose modulus is odd, even or short: is it looked at?
static void rsa_modulus(const char *check)
{
    static const uint8_t e[] = {1, 0, 1};
    static const size_t sizes[] = {8, 16, 32, 64, 128};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        for (int odd = 0; odd < 2; odd++) {
            uint8_t n[128];
            rsa_t key = NULL;
            int32_t status;

            memset(n, 0xc5, sizeof(n));
            n[sizes[i] - 1] = (uint8_t)(0xc4 + odd);
            status = CCRSACryptorCreateFromData(PUBLIC, n, sizes[i], e, 3, NULL, 0, NULL, 0, &key);
            printf("%s bits=%zu odd=%d status=%d key=%d\n", check, sizes[i] * 8, odd, status,
                   key != NULL);
        }
    }
}

// Two odd numbers for the primes, the second shorter by so many bits, and one even. That
// they are prime is not looked at (R50), and CommonRSA.c has a pair 8 bits apart refused.
static void rsa_lengths(const char *check)
{
    static const uint8_t e[] = {1, 0, 1};
    static const int asked[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 64};

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        uint8_t p[64], q[64] = {0};
        rsa_t key = NULL;
        int32_t status;

        memset(p, 0xc5, sizeof(p));
        memset(q + asked[i] / 8, 0x99, sizeof(q) - (size_t)asked[i] / 8);
        q[asked[i] / 8] = (uint8_t)(0xff >> asked[i] % 8);
        status = CCRSACryptorCreateFromData(PRIVATE, NULL, 0, e, 3, p, 64, q, 64, &key);
        printf("%s shorter=%d status=%d key=%d\n", check, asked[i], status, key != NULL);
        if (i == 0) {
            key = NULL;
            q[63] ^= 1;
            status = CCRSACryptorCreateFromData(PRIVATE, NULL, 0, e, 3, p, 64, q, 64, &key);
            printf("%s even status=%d key=%d\n", check, status, key != NULL);
        }
    }
}

// The smallest key that is made. The size last begun is where an alarm came.
static void rsa_size(const char *check)
{
    static const size_t asked[] = {511, 510, 384, 256, 255, 192, 128, 64, 32, 16};

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        rsa_t pub = NULL, priv = NULL;
        int32_t status;

        printf("%s bits=%zu ", check, asked[i]);
        fflush(stdout);
        status = CCRSACryptorGeneratePair(asked[i], 65537, &pub, &priv);
        printf("status=%d keys=%d%d\n", status, pub != NULL, priv != NULL);
    }
}

// ---- the DES checksum

static void checksum(const char *check)
{
    static const size_t sizes[] = {0, 1, 7, 8, 9, 16};
    static const size_t keys[] = {0, 7, 8, 9, 16};
    uint8_t in[16], key[16], iv[8] = {0};

    for (size_t i = 0; i < 16; i++) {
        in[i] = (uint8_t)(i + 1);
        key[i] = (uint8_t)(i * 7 + 1);
    }
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        uint8_t out[8] = {0};
        const uint32_t sum = CCDesCBCCksum(in, out, sizes[i], key, 8, iv);

        printf("%s size=%zu key=8 ret=%08x out=", check, sizes[i], sum);
        hex(out, 8);
        printf("\n");
    }
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        uint8_t out[8] = {0};
        const uint32_t sum = CCDesCBCCksum(in, out, 8, key, keys[i], iv);

        printf("%s size=8 key=%zu ret=%08x out=", check, keys[i], sum);
        hex(out, 8);
        printf("\n");
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(240);
    printf("library-version current=%x\n", (unsigned)NSVersionOfRunTimeLibrary("commonCrypto"));
    ask("divide-by-zero", divide_by_zero);
    ask("modulo-zero", modulo_zero);
    ask("power-even", power_even);
    ask("power-zero", power_zero);
    ask("power-one", power_one);
    ask("number-text", number_text);
    for (size_t i = 0; i < sizeof(random_asked) / sizeof(random_asked[0]); i++) {
        random_now = random_asked[i];
        ask("number-random", number_random);
    }
    ask("no-answer", no_answer);
    ask("dh-public", dh_public);
    ask("dh-peer", dh_peers);
    ask("dh-edge", dh_edge);
    ask("ec-components", ec_components);
    ask("ec-compact", ec_compact);
    ask("rsa-exponent", rsa_exponent);
    ask("rsa-crypt", rsa_crypt);
    ask("rsa-decrypt-padding", rsa_decrypt_padding);
    ask("rsa-containers", rsa_containers);
    ask("rsa-from-data", rsa_from_data);
    ask("checksum", checksum);
    ask("rsa-generate", rsa_generate);
    ask("rsa-modulus", rsa_modulus);
    ask("rsa-lengths", rsa_lengths);
    ask("rsa-size", rsa_size);
    return 0;
}
