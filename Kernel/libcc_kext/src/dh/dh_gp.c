/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The prime of RFC 3526 section 2, 2^1536 - 2^1472 - 1 + 2^64 ([2^1406 pi] +
 * 741804), with the constants of its Montgomery arithmetic. The test
 * libcc_kext_dh_openssl works all of them out from OpenSSL's copy of the prime.
 */

#include <corecrypto/ccdh_gp.h>

#define N 24

/* A struct ccdh_gp with its numbers. */
static const struct {
    struct ccdh_gp gp;
    cc_unit p[N];
    cc_unit r2[N];
    cc_unit g[N]; /* 2 R */
} group05 = {
    .gp = {.exponent_bits = 256, .zp = {.n = N, .bitlen = 1536, .n0 = 1}},
    .p =
        {
            0xffffffffffffffff, 0xf1746c08ca237327, 0x670c354e4abc9804, 0x9ed529077096966d,
            0x1c62f356208552bb, 0x83655d23dca3ad96, 0x69163fa8fd24cf5f, 0x98da48361c55d39a,
            0xc2007cb8a163bf05, 0x49286651ece45b3d, 0xae9f24117c4b1fe6, 0xee386bfb5a899fa5,
            0x0bff5cb6f406b7ed, 0xf44c42e9a637ed6b, 0xe485b576625e7ec6, 0x4fe1356d6d51c245,
            0x302b0a6df25f1437, 0xef9519b3cd3a431b, 0x514a08798e3404dd, 0x020bbea63b139b22,
            0x29024e088a67cc74, 0xc4c6628b80dc1cd1, 0xc90fdaa22168c234, 0xffffffffffffffff,
        },
    .r2 =
        {
            0xf115d27d32c695e0, 0x8e0e3e2167478c73, 0xd0ab92e18397f245, 0xf466ee5fbcd49d68,
            0x8f2331b13b01e018, 0x7e8cd2ac98b5fb62, 0xb9052bb47a58f170, 0xb004a750db102d39,
            0x04a541ff93ae1ceb, 0x07cd0a628e434130, 0x1c729c7e04b9f796, 0xb8fe6121196b7e88,
            0x8e1abd780223b76b, 0x22c296e9d46fec23, 0xd62a0eeab270521b, 0xdc541a4ed4053f54,
            0xf8056564969b7f02, 0x0be49647a87c7b37, 0x57b5934867984460, 0x102630fa9a36a51f,
            0xe9c3fa02cc2456ef, 0xae5941047929a1c7, 0xee9c9a216cc1ebd2, 0xe3b33c7259541c01,
        },
    .g =
        {
            0x0000000000000002, 0x1d1727ee6bb919b0, 0x31e795636a86cff6, 0xc255adf11ed2d325,
            0xc73a1953bef55a88, 0xf93545b846b8a4d3, 0x2dd380ae05b66140, 0xce4b6f93c75458cb,
            0x7bff068ebd3881f4, 0x6daf335c26374984, 0xa2c1b7dd0769c033, 0x238f28094aecc0b4,
            0xe801469217f29024, 0x17677a2cb3902529, 0x36f495133b430272, 0x603d9525255c7b74,
            0x9fa9eb241b41d791, 0x20d5cc98658b79c9, 0x5d6bef0ce397f644, 0xfbe882b389d8c9bb,
            0xadfb63eeeb306717, 0x76733ae8fe47c65d, 0x6de04abbbd2e7b96, 0x0000000000000000,
        },
};

ccdh_const_gp_t ccdh_gp_rfc3526group05(void)
{
    return &group05.gp;
}
