/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The curves of FIPS 186-5 and SP 800-186 section 3.2.1, P-192 from FIPS 186-4.
 * b, G, Z and its root are in Montgomery form. The test libcc_kext_ec_openssl
 * works all of these numbers out again from OpenSSL's.
 */

#include "curve.h"

static const struct {
    struct cczp zp;
    cc_unit m[3];
    cc_unit r2[3];
} p192_p = {{.n = 3, .bitlen = 192, .n0 = 0x1},
            {0xffffffffffffffff, 0xfffffffffffffffe, 0xffffffffffffffff},
            {0x0000000000000001, 0x0000000000000002, 0x0000000000000001}},
  p192_q = {{.n = 3, .bitlen = 192, .n0 = 0x882672070ddbcf2f},
            {0x146bc9b1b4d22831, 0xffffffff99def836, 0xffffffffffffffff},
            {0xce66baccdeb35961, 0x4696ea5bbb3a6bee, 0x28be5677ea0581a2}};
static const struct ccec_cp p192 = {
    .bits = 192,
    .p = &p192_p.zp,
    .q = &p192_q.zp,
    .b = {0x62d9e406a6e33a98, 0x7281cdb219076ae2, 0x73c8eec557c0b131},
    .gx = {0x0d8cb30c332fa108, 0x8a4bd3f776d12909, 0x954cc8f9f3d218f7},
    .gy = {0x7b12a3371e422289, 0xde22b5248966f05e, 0x6a293d836aeda84d},
};

static const struct {
    struct cczp zp;
    cc_unit m[4];
    cc_unit r2[4];
} p224_p = {{.n = 4, .bitlen = 224, .n0 = 0xffffffffffffffff},
            {0x0000000000000001, 0xffffffff00000000, 0xffffffffffffffff, 0x00000000ffffffff},
            {0xffffffff00000001, 0xffffffff00000000, 0xfffffffe00000000, 0x00000000ffffffff}},
  p224_q = {{.n = 4, .bitlen = 224, .n0 = 0xd6e242706a1fc2eb},
            {0x13dd29455c5c2a3d, 0xffff16a2e0b8f03e, 0xffffffffffffffff, 0x00000000ffffffff},
            {0x29947a695f517d15, 0xabc8ff5931d63f4b, 0x6ad15f7cd9714856, 0x00000000b1e97961}};
static const struct ccec_cp p224 = {
    .bits = 224,
    .p = &p224_p.zp,
    .q = &p224_q.zp,
    .b = {0xe768cdf663c059cd, 0x107ac2f3ccf01310, 0x3dceba98c8528151, 0x000000007fc02f93},
    .gx = {0xbc9052266d0a4aea, 0x852597366018bfaa, 0x6dd3af9bf96bec05, 0x00000000a21b5e60},
    .gy = {0x2edca1e5eff3ede8, 0xf8cd672b05335a6b, 0xaea9c5ae03dfe878, 0x00000000614786f1},
};

static const struct {
    struct cczp zp;
    cc_unit m[4];
    cc_unit r2[4];
} p256_p = {{.n = 4, .bitlen = 256, .n0 = 0x1},
            {0xffffffffffffffff, 0x00000000ffffffff, 0x0000000000000000, 0xffffffff00000001},
            {0x0000000000000003, 0xfffffffbffffffff, 0xfffffffffffffffe, 0x00000004fffffffd}},
  p256_q = {{.n = 4, .bitlen = 256, .n0 = 0xccd1c8aaee00bc4f},
            {0xf3b9cac2fc632551, 0xbce6faada7179e84, 0xffffffffffffffff, 0xffffffff00000000},
            {0x83244c95be79eea2, 0x4699799c49bd6fa6, 0x2845b2392b6bec59, 0x66e12d94f3d95620}};
static const struct ccec_cp p256 = {
    .bits = 256,
    .p = &p256_p.zp,
    .q = &p256_q.zp,
    .fast = &ccp256_engine,
    .b = {0xd89cdf6229c4bddf, 0xacf005cd78843090, 0xe5a220abf7212ed6, 0xdc30061d04874834},
    .gx = {0x79e730d418a9143c, 0x75ba95fc5fedb601, 0x79fb732b77622510, 0x18905f76a53755c6},
    .gy = {0xddf25357ce95560a, 0x8b4ab8e4ba19e45c, 0xd2e88688dd21f325, 0x8571ff1825885d85},
    .z = {0xfffffffffffffff5, 0x0000000affffffff, 0x0000000000000000, 0xfffffff50000000b},
    .root = {0xa1fd38ee98a195fd, 0x78400ad7423dcf70, 0x6913c88f9ea8dfee, 0x9051d26e12a8f304},
};

static const struct {
    struct cczp zp;
    cc_unit m[6];
    cc_unit r2[6];
} p384_p = {{.n = 6, .bitlen = 384, .n0 = 0x100000001},
            {0x00000000ffffffff, 0xffffffff00000000, 0xfffffffffffffffe, 0xffffffffffffffff,
             0xffffffffffffffff, 0xffffffffffffffff},
            {0xfffffffe00000001, 0x0000000200000000, 0xfffffffe00000000, 0x0000000200000000,
             0x0000000000000001, 0x0000000000000000}},
  p384_q = {{.n = 6, .bitlen = 384, .n0 = 0x6ed46089e88fdc45},
            {0xecec196accc52973, 0x581a0db248b0a77a, 0xc7634d81f4372ddf, 0xffffffffffffffff,
             0xffffffffffffffff, 0xffffffffffffffff},
            {0x2d319b2419b409a9, 0xff3d81e5df1aa419, 0xbc3e483afcb82947, 0xd40d49174aab1cc5,
             0x3fb05b7a28266895, 0x0c84ee012b39bf21}};
static const struct ccec_cp p384 = {
    .bits = 384,
    .p = &p384_p.zp,
    .q = &p384_q.zp,
    .fast = &ccp384_engine,
    .b = {0x081188719d412dcc, 0xf729add87a4c32ec, 0x77f2209b1920022e, 0xe3374bee94938ae2,
          0xb62b21f41f022094, 0xcd08114b604fbff9},
    .gx = {0x3dd0756649c0b528, 0x20e378e2a0d6ce38, 0x879c3afc541b4d6e, 0x6454868459a30eff,
           0x812ff723614ede2b, 0x4d3aadc2299e1513},
    .gy = {0x23043dad4b03a4fe, 0xa1bfa8bf7bb4a9ac, 0x8bade7562e83b050, 0xc6c3521968f4ffd9,
           0xdd8002263969a840, 0x2b78abc25a15c5e9},
    .z = {0x0000000cfffffff3, 0xfffffff300000000, 0xfffffffffffffff2, 0xffffffffffffffff,
          0xffffffffffffffff, 0xffffffffffffffff},
    .root = {0x1cdf6f1cc0a3f1f8, 0xfdf2313b4c08f647, 0x89cb6776d4183d32, 0xacb3a761476b11b6,
             0xe428a383c093fcea, 0xd78fa36b3ae40b98},
};

static const struct {
    struct cczp zp;
    cc_unit m[9];
    cc_unit r2[9];
} p521_p = {{.n = 9, .bitlen = 521, .n0 = 0x1},
            {0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff,
             0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff,
             0x00000000000001ff},
            {0x0000000000000000, 0x0000400000000000, 0x0000000000000000, 0x0000000000000000,
             0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000,
             0x0000000000000000}},
  p521_q = {{.n = 9, .bitlen = 521, .n0 = 0x1d2f5ccd79a995c7},
            {0xbb6fb71e91386409, 0x3bb5c9b8899c47ae, 0x7fcc0148f709a5d0, 0x51868783bf2f966b,
             0xfffffffffffffffa, 0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff,
             0x00000000000001ff},
            {0x137cd04dcf15dd04, 0xf707badce5547ea3, 0x12a78d38794573ff, 0xd3721ef557f75e06,
             0xdd6e23d82e49c7db, 0xcff3d142b7756e3e, 0x5bcc6d61a8e567bc, 0x2d8e03d1492d0d45,
             0x000000000000003d}};
static const struct ccec_cp p521 = {
    .bits = 521,
    .p = &p521_p.zp,
    .q = &p521_q.zp,
    .fast = &ccp521_engine,
    .b = {0x8014654fae586387, 0x78f7a28fea35a81f, 0x839ab9efc41e961a, 0xbd8b29605e9dd8df,
          0xf0ab0c9ca8f63f49, 0xf9dc5a44c8c77884, 0x77516d392dccd98a, 0x0fc94d10d05b42a0,
          0x000000000000004d},
    .gx = {0xb331a16381adc101, 0x4dfcbf3f18e172de, 0x6f19a459e0c2b521, 0x947f0ee093d17fd4,
           0xdd50a5af3bf7f3ac, 0x90fc1457b035a69e, 0x214e32409c829fda, 0xe6cf1f65b311cada,
           0x0000000000000074},
    .gy = {0x28460e4a5a9e268e, 0x20445f4a3b4fe8b3, 0xb09a9e3843513961, 0x2062a85c809fd683,
           0x164bf7394caf7a13, 0x340bd7de8b939f33, 0xeccc7aa224abcda2, 0x022e452fda163e8d,
           0x00000000000001e0},
    .z = {0xfdffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff,
          0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff, 0xffffffffffffffff,
          0x00000000000001ff},
    .root = {0x0100000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000,
             0x0000000000000000, 0x0000000000000000, 0x0000000000000000, 0x0000000000000000,
             0x0000000000000000},
};

ccec_const_cp_t ccec_cp_192(void)
{
    return &p192;
}

ccec_const_cp_t ccec_cp_224(void)
{
    return &p224;
}

ccec_const_cp_t ccec_cp_256(void)
{
    return &p256;
}

ccec_const_cp_t ccec_cp_384(void)
{
    return &p384;
}

ccec_const_cp_t ccec_cp_521(void)
{
    return &p521;
}

ccec_const_cp_t ccec_get_cp(size_t nbits)
{
    switch (nbits) {
    case 192:
        return &p192;
    case 224:
        return &p224;
    case 256:
        return &p256;
    case 384:
        return &p384;
    case 521:
        return &p521;
    default:
        return NULL;
    }
}
