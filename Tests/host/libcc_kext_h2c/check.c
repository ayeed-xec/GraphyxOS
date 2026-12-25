/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hash to curve on P-256 (Kernel/libcc_kext). Every expected value below is
 * a line of RFC 9380 Appendix J.1.1 (P256_XMD:SHA-256_SSWU_RO_) and J.1.2
 * (P256_XMD:SHA-256_SSWU_NU_), so the suite pins each stage the standard
 * prints: the field elements, the two mapped points, their sum.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cch2c.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 69

static int failed;
static int passed;

static void expect_hex(const char *what, const char *want, const unsigned char *got, size_t len)
{
    static const char digits[] = "0123456789abcdef";
    char text[2 * CCH2C_P256_POINT_NBYTES + 1];

    for (size_t i = 0; i < len; i++) {
        text[2 * i] = digits[got[i] >> 4];
        text[2 * i + 1] = digits[got[i] & 0xf];
    }
    text[2 * len] = 0;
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
        fprintf(stderr, "  %s\n", what);
        failed++;
    }
}

static const char v_ro_0_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
static const char v_ro_0_msg[] = "";
static const char v_ro_0_u0[] = "ad5342c66a6dd0ff080df1da0ea1c04b96e0330dd89406465eeba11582515009";
static const char v_ro_0_u1[] = "8c0f1d43204bd6f6ea70ae8013070a1518b43873bcd850aafa0a9e220e2eea5a";
static const char v_ro_0_q0[] = "04ab640a12220d3ff283510ff3f4b1953d09fad35795140b1c5d64f313967934d5"
                                "dccb558863804a881d4fff3455716c836cef230e5209594ddd33d85c565b19b1";
static const char v_ro_0_q1[] = "0451cce63c50d972a6e51c61334f0f4875c9ac1cd2d3238412f84e31da7d980ef5"
                                "b45d1a36d00ad90e5ec7840a60a4de411917fbe7c82c3949a6e699e5a1b66aac";
static const char v_ro_0_p[] = "042c15230b26dbc6fc9a37051158c95b79656e17a1a920b11394ca91c44247d3e48"
                               "a7a74985cc5c776cdfe4b1f19884970453912e9d31528c060be9ab5c43e8415";

static const char v_ro_1_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
static const char v_ro_1_msg[] = "abc";
static const char v_ro_1_u0[] = "afe47f2ea2b10465cc26ac403194dfb68b7f5ee865cda61e9f3e07a537220af1";
static const char v_ro_1_u1[] = "379a27833b0bfe6f7bdca08e1e83c760bf9a338ab335542704edcd69ce9e46e0";
static const char v_ro_1_q0[] = "045219ad0ddef3cc49b714145e91b2f7de6ce0a7a7dc7406c7726c7e373c58cb48"
                                "7950144e52d30acbec7b624c203b1996c99617d0b61c2442354301b191d93ecf";
static const char v_ro_1_q1[] = "04019b7cb4efcfeaf39f738fe638e31d375ad6837f58a852d032ff60c69ee3875f"
                                "589a62d2b22357fed5449bc38065b760095ebe6aeac84b01156ee4252715446e";
static const char v_ro_1_p[] = "040bb8b87485551aa43ed54f009230450b492fead5f1cc91658775dac4a3388a0f5"
                               "c41b3d0731a27a7b14bc0bf0ccded2d8751f83493404c84a88e71ffd424212e";

static const char v_ro_2_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
static const char v_ro_2_msg[] = "abcdef0123456789";
static const char v_ro_2_u0[] = "0fad9d125a9477d55cf9357105b0eb3a5c4259809bf87180aa01d651f53d312c";
static const char v_ro_2_u1[] = "b68597377392cd3419d8fcc7d7660948c8403b19ea78bbca4b133c9d2196c0fb";
static const char v_ro_2_q0[] = "04a17bdf2965eb88074bc01157e644ed409dac97cfcf0c61c998ed0fa45e79e4a2"
                                "4f1bc80c70d411a3cc1d67aeae6e726f0f311639fee560c7f5a664554e3c9c2e";
static const char v_ro_2_q1[] = "047da48bb67225c1a17d452c983798113f47e438e4202219dd0715f8419b274d66"
                                "b765696b2913e36db3016c47edb99e24b1da30e761a8a3215dc0ec4d8f96e6f9";
static const char v_ro_2_p[] = "0465038ac8f2b1def042a5df0b33b1f4eca6bff7cb0f9c6c1526811864e544ed80c"
                               "ad44d40a656e7aff4002a8de287abc8ae0482b5ae825822bb870d6df9b56ca3";

static const char v_ro_3_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
static const char v_ro_3_msg[] = "q128_"
                                 "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq"
                                 "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq";
static const char v_ro_3_u0[] = "3bbc30446f39a7befad080f4d5f32ed116b9534626993d2cc5033f6f8d805919";
static const char v_ro_3_u1[] = "76bb02db019ca9d3c1e02f0c17f8baf617bbdae5c393a81d9ce11e3be1bf1d33";
static const char v_ro_3_q0[] = "04c76aaa823aeadeb3f356909cb08f97eee46ecb157c1f56699b5efebddf0e6398"
                                "776a6f45f528a0e8d289a4be12c4fab80762386ec644abf2bffb9b627e4352b1";
static const char v_ro_3_q1[] = "04418ac3d85a5ccc4ea8dec14f750a3a9ec8b85176c95a7022f391826794eb5a75"
                                "fd6604f69e9d9d2b74b072d14ea13050db72c932815523305cb9e807cc900aff";
static const char v_ro_3_p[] = "044be61ee205094282ba8a2042bcb48d88dfbb609301c49aa8b078533dc65a0b5d9"
                               "8f8df449a072c4721d241a3b1236d3caccba603f916ca680f4539d2bfb3c29e";

static const char v_ro_4_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
static const char v_ro_4_msg[] =
    "a512_"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const char v_ro_4_u0[] = "4ebc95a6e839b1ae3c63b847798e85cb3c12d3817ec6ebc10af6ee51adb29fec";
static const char v_ro_4_u1[] = "4e21af88e22ea80156aff790750121035b3eefaa96b425a8716e0d20b4e269ee";
static const char v_ro_4_q0[] = "04d88b989ee9d1295df413d4456c5c850b8b2fb0f5402cc5c4c7e815412e926db8"
                                "bb4a1edeff506cf16def96afff41b16fc74f6dbd55c2210e5b8f011ba32f4f40";
static const char v_ro_4_q1[] = "04a281e34e628f3a4d2a53fa87ff973537d68ad4fbc28d3be5e8d9f6a2571c5a4b"
                                "f6ed88a7aab56a488100e6f1174fa9810b47db13e86be999644922961206e184";
static const char v_ro_4_p[] = "04457ae2981f70ca85d8e24c308b14db22f3e3862c5ea0f652ca38b5e49cd64bc5e"
                               "cb9f0eadc9aeed232dabc53235368c1394c78de05dd96893eefa62b0f4757dc";

static const char v_nu_0_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_NU_";
static const char v_nu_0_msg[] = "";
static const unsigned char v_nu_0_u0_bytes[CCH2C_P256_FIELD_NBYTES] = {
    0xb2, 0x2d, 0x48, 0x70, 0x45, 0xf8, 0x0e, 0x9e, 0xdc, 0xb0, 0xec, 0xc8, 0xd4, 0xbf, 0x77, 0x83,
    0x3e, 0x2b, 0xf1, 0xf3, 0xa5, 0x40, 0x04, 0xd7, 0xdf, 0x1d, 0x57, 0xf4, 0x80, 0x2d, 0x31, 0x1f};
static const char v_nu_0_q[] = "04f871caad25ea3b59c16cf87c1894902f7e7b2c822c3d3f73596c5ace8ddd14d18"
                               "7b9ae23335bee057b99bac1e68588b18b5691af476234b8971bc4f011ddc99b";
static const char v_nu_0_p[] = "04f871caad25ea3b59c16cf87c1894902f7e7b2c822c3d3f73596c5ace8ddd14d18"
                               "7b9ae23335bee057b99bac1e68588b18b5691af476234b8971bc4f011ddc99b";

static const char v_nu_1_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_NU_";
static const char v_nu_1_msg[] = "abc";
static const unsigned char v_nu_1_u0_bytes[CCH2C_P256_FIELD_NBYTES] = {
    0xc7, 0xf9, 0x6e, 0xad, 0xac, 0x76, 0x3e, 0x17, 0x66, 0x29, 0xb0, 0x9e, 0xd0, 0xc1, 0x19, 0x92,
    0x22, 0x5b, 0x3a, 0x5a, 0xe9, 0x94, 0x79, 0x76, 0x06, 0x01, 0xcb, 0xd6, 0x9c, 0x22, 0x1e, 0x58};
static const char v_nu_1_q[] = "04fc3f5d734e8dce41ddac49f47dd2b8a57257522a865c124ed02b92b5237befa4f"
                               "e4d197ecf5a62645b9690599e1d80e82c500b22ac705a0b421fac7b47157866";
static const char v_nu_1_p[] = "04fc3f5d734e8dce41ddac49f47dd2b8a57257522a865c124ed02b92b5237befa4f"
                               "e4d197ecf5a62645b9690599e1d80e82c500b22ac705a0b421fac7b47157866";

static const char v_nu_2_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_NU_";
static const char v_nu_2_msg[] = "abcdef0123456789";
static const unsigned char v_nu_2_u0_bytes[CCH2C_P256_FIELD_NBYTES] = {
    0x31, 0x4e, 0x85, 0x85, 0xfa, 0x92, 0x06, 0x8b, 0x3e, 0xa2, 0xc3, 0xba, 0xb4, 0x52, 0xd4, 0x25,
    0x7b, 0x38, 0xbe, 0x1c, 0x09, 0x7d, 0x58, 0xa2, 0x18, 0x90, 0x45, 0x6c, 0x29, 0x29, 0x61, 0x4d};
static const char v_nu_2_q[] = "04f164c6674a02207e414c257ce759d35eddc7f55be6d7f415e2cc177e5d8faa843"
                               "aa274881d30db70485368c0467e97da0e73c18c1d00f34775d012b6fcee7f97";
static const char v_nu_2_p[] = "04f164c6674a02207e414c257ce759d35eddc7f55be6d7f415e2cc177e5d8faa843"
                               "aa274881d30db70485368c0467e97da0e73c18c1d00f34775d012b6fcee7f97";

static const char v_nu_3_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_NU_";
static const char v_nu_3_msg[] = "q128_"
                                 "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq"
                                 "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq";
static const unsigned char v_nu_3_u0_bytes[CCH2C_P256_FIELD_NBYTES] = {
    0x75, 0x2d, 0x8e, 0xaa, 0x38, 0xcd, 0x78, 0x5a, 0x79, 0x9a, 0x31, 0xd6, 0x3d, 0x99, 0xc2, 0xae,
    0x42, 0x61, 0x82, 0x3b, 0x4a, 0x36, 0x7b, 0x13, 0x3b, 0x2c, 0x66, 0x27, 0xf4, 0x88, 0x58, 0xab};
static const char v_nu_3_q[] = "04324532006312be4f162614076460315f7a54a6f85544da773dc659aca03118538"
                               "d8197374bcd52de2acfefc8a54fe2c8d8bebd2a39f16be9b710e4b1af6ef883";
static const char v_nu_3_p[] = "04324532006312be4f162614076460315f7a54a6f85544da773dc659aca03118538"
                               "d8197374bcd52de2acfefc8a54fe2c8d8bebd2a39f16be9b710e4b1af6ef883";

static const char v_nu_4_dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_NU_";
static const char v_nu_4_msg[] =
    "a512_"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const unsigned char v_nu_4_u0_bytes[CCH2C_P256_FIELD_NBYTES] = {
    0x0e, 0x15, 0x27, 0x84, 0x0b, 0x9d, 0xf2, 0xdf, 0xbe, 0xf9, 0x66, 0x67, 0x8f, 0xf1, 0x67, 0x14,
    0x0f, 0x2b, 0x27, 0xc4, 0xdc, 0xcd, 0x88, 0x4c, 0x25, 0x01, 0x4d, 0xce, 0x0e, 0x41, 0xdf, 0xa3};
static const char v_nu_4_q[] = "045c4bad52f81f39c8e8de1260e9a06d72b8b00a0829a8ea004a610b0691bea5d9c"
                               "801e7c0782af1f74f24fc385a8555da0582032a3ce038de637ccdcb16f7ef7b";
static const char v_nu_4_p[] = "045c4bad52f81f39c8e8de1260e9a06d72b8b00a0829a8ea004a610b0691bea5d9c"
                               "801e7c0782af1f74f24fc385a8555da0582032a3ce038de637ccdcb16f7ef7b";

int main(void)
{
    unsigned char u0[CCH2C_P256_FIELD_NBYTES], u1[CCH2C_P256_FIELD_NBYTES];
    unsigned char point[CCH2C_P256_POINT_NBYTES];
    char what[128];
    unsigned char long_dst[256];

    memset(long_dst, 0x41, sizeof(long_dst));

    {
        size_t dst_len = sizeof(v_ro_0_dst) - 1;
        size_t msg_len = sizeof(v_ro_0_msg) - 1;
        int rc = 0;

        rc = cch2c_p256_hash_to_field(v_ro_0_dst, dst_len, v_ro_0_msg, msg_len, u0, u1);
        snprintf(what, sizeof(what), "v_ro_0: hash_to_field");
        expect_true(what, rc == 0);
        snprintf(what, sizeof(what), "v_ro_0: u[0]");
        expect_hex(what, v_ro_0_u0, u0, sizeof(u0));
        snprintf(what, sizeof(what), "v_ro_0: u[1]");
        expect_hex(what, v_ro_0_u1, u1, sizeof(u1));
        snprintf(what, sizeof(what), "v_ro_0: Q0");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_ro_0_q0, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_0: Q1");
        expect_true(what, cch2c_p256_map_to_curve(u1, point) == 0);
        expect_hex(what, v_ro_0_q1, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_0: P");
        expect_true(what,
                    cch2c_p256_hash_to_curve(v_ro_0_dst, dst_len, v_ro_0_msg, msg_len, point) == 0);
        expect_hex(what, v_ro_0_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_ro_1_dst) - 1;
        size_t msg_len = sizeof(v_ro_1_msg) - 1;
        int rc = 0;

        rc = cch2c_p256_hash_to_field(v_ro_1_dst, dst_len, v_ro_1_msg, msg_len, u0, u1);
        snprintf(what, sizeof(what), "v_ro_1: hash_to_field");
        expect_true(what, rc == 0);
        snprintf(what, sizeof(what), "v_ro_1: u[0]");
        expect_hex(what, v_ro_1_u0, u0, sizeof(u0));
        snprintf(what, sizeof(what), "v_ro_1: u[1]");
        expect_hex(what, v_ro_1_u1, u1, sizeof(u1));
        snprintf(what, sizeof(what), "v_ro_1: Q0");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_ro_1_q0, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_1: Q1");
        expect_true(what, cch2c_p256_map_to_curve(u1, point) == 0);
        expect_hex(what, v_ro_1_q1, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_1: P");
        expect_true(what,
                    cch2c_p256_hash_to_curve(v_ro_1_dst, dst_len, v_ro_1_msg, msg_len, point) == 0);
        expect_hex(what, v_ro_1_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_ro_2_dst) - 1;
        size_t msg_len = sizeof(v_ro_2_msg) - 1;
        int rc = 0;

        rc = cch2c_p256_hash_to_field(v_ro_2_dst, dst_len, v_ro_2_msg, msg_len, u0, u1);
        snprintf(what, sizeof(what), "v_ro_2: hash_to_field");
        expect_true(what, rc == 0);
        snprintf(what, sizeof(what), "v_ro_2: u[0]");
        expect_hex(what, v_ro_2_u0, u0, sizeof(u0));
        snprintf(what, sizeof(what), "v_ro_2: u[1]");
        expect_hex(what, v_ro_2_u1, u1, sizeof(u1));
        snprintf(what, sizeof(what), "v_ro_2: Q0");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_ro_2_q0, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_2: Q1");
        expect_true(what, cch2c_p256_map_to_curve(u1, point) == 0);
        expect_hex(what, v_ro_2_q1, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_2: P");
        expect_true(what,
                    cch2c_p256_hash_to_curve(v_ro_2_dst, dst_len, v_ro_2_msg, msg_len, point) == 0);
        expect_hex(what, v_ro_2_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_ro_3_dst) - 1;
        size_t msg_len = sizeof(v_ro_3_msg) - 1;
        int rc = 0;

        rc = cch2c_p256_hash_to_field(v_ro_3_dst, dst_len, v_ro_3_msg, msg_len, u0, u1);
        snprintf(what, sizeof(what), "v_ro_3: hash_to_field");
        expect_true(what, rc == 0);
        snprintf(what, sizeof(what), "v_ro_3: u[0]");
        expect_hex(what, v_ro_3_u0, u0, sizeof(u0));
        snprintf(what, sizeof(what), "v_ro_3: u[1]");
        expect_hex(what, v_ro_3_u1, u1, sizeof(u1));
        snprintf(what, sizeof(what), "v_ro_3: Q0");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_ro_3_q0, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_3: Q1");
        expect_true(what, cch2c_p256_map_to_curve(u1, point) == 0);
        expect_hex(what, v_ro_3_q1, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_3: P");
        expect_true(what,
                    cch2c_p256_hash_to_curve(v_ro_3_dst, dst_len, v_ro_3_msg, msg_len, point) == 0);
        expect_hex(what, v_ro_3_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_ro_4_dst) - 1;
        size_t msg_len = sizeof(v_ro_4_msg) - 1;
        int rc = 0;

        rc = cch2c_p256_hash_to_field(v_ro_4_dst, dst_len, v_ro_4_msg, msg_len, u0, u1);
        snprintf(what, sizeof(what), "v_ro_4: hash_to_field");
        expect_true(what, rc == 0);
        snprintf(what, sizeof(what), "v_ro_4: u[0]");
        expect_hex(what, v_ro_4_u0, u0, sizeof(u0));
        snprintf(what, sizeof(what), "v_ro_4: u[1]");
        expect_hex(what, v_ro_4_u1, u1, sizeof(u1));
        snprintf(what, sizeof(what), "v_ro_4: Q0");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_ro_4_q0, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_4: Q1");
        expect_true(what, cch2c_p256_map_to_curve(u1, point) == 0);
        expect_hex(what, v_ro_4_q1, point, sizeof(point));
        snprintf(what, sizeof(what), "v_ro_4: P");
        expect_true(what,
                    cch2c_p256_hash_to_curve(v_ro_4_dst, dst_len, v_ro_4_msg, msg_len, point) == 0);
        expect_hex(what, v_ro_4_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_nu_0_dst) - 1;
        size_t msg_len = sizeof(v_nu_0_msg) - 1;
        int rc = 0;

        (void)rc;
        (void)u1;
        memcpy(u0, v_nu_0_u0_bytes, sizeof(u0));
        snprintf(what, sizeof(what), "v_nu_0: Q");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_nu_0_q, point, sizeof(point));
        snprintf(what, sizeof(what), "v_nu_0: P");
        expect_true(
            what, cch2c_p256_encode_to_curve(v_nu_0_dst, dst_len, v_nu_0_msg, msg_len, point) == 0);
        expect_hex(what, v_nu_0_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_nu_1_dst) - 1;
        size_t msg_len = sizeof(v_nu_1_msg) - 1;
        int rc = 0;

        (void)rc;
        (void)u1;
        memcpy(u0, v_nu_1_u0_bytes, sizeof(u0));
        snprintf(what, sizeof(what), "v_nu_1: Q");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_nu_1_q, point, sizeof(point));
        snprintf(what, sizeof(what), "v_nu_1: P");
        expect_true(
            what, cch2c_p256_encode_to_curve(v_nu_1_dst, dst_len, v_nu_1_msg, msg_len, point) == 0);
        expect_hex(what, v_nu_1_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_nu_2_dst) - 1;
        size_t msg_len = sizeof(v_nu_2_msg) - 1;
        int rc = 0;

        (void)rc;
        (void)u1;
        memcpy(u0, v_nu_2_u0_bytes, sizeof(u0));
        snprintf(what, sizeof(what), "v_nu_2: Q");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_nu_2_q, point, sizeof(point));
        snprintf(what, sizeof(what), "v_nu_2: P");
        expect_true(
            what, cch2c_p256_encode_to_curve(v_nu_2_dst, dst_len, v_nu_2_msg, msg_len, point) == 0);
        expect_hex(what, v_nu_2_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_nu_3_dst) - 1;
        size_t msg_len = sizeof(v_nu_3_msg) - 1;
        int rc = 0;

        (void)rc;
        (void)u1;
        memcpy(u0, v_nu_3_u0_bytes, sizeof(u0));
        snprintf(what, sizeof(what), "v_nu_3: Q");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_nu_3_q, point, sizeof(point));
        snprintf(what, sizeof(what), "v_nu_3: P");
        expect_true(
            what, cch2c_p256_encode_to_curve(v_nu_3_dst, dst_len, v_nu_3_msg, msg_len, point) == 0);
        expect_hex(what, v_nu_3_p, point, sizeof(point));
    }

    {
        size_t dst_len = sizeof(v_nu_4_dst) - 1;
        size_t msg_len = sizeof(v_nu_4_msg) - 1;
        int rc = 0;

        (void)rc;
        (void)u1;
        memcpy(u0, v_nu_4_u0_bytes, sizeof(u0));
        snprintf(what, sizeof(what), "v_nu_4: Q");
        expect_true(what, cch2c_p256_map_to_curve(u0, point) == 0);
        expect_hex(what, v_nu_4_q, point, sizeof(point));
        snprintf(what, sizeof(what), "v_nu_4: P");
        expect_true(
            what, cch2c_p256_encode_to_curve(v_nu_4_dst, dst_len, v_nu_4_msg, msg_len, point) == 0);
        expect_hex(what, v_nu_4_p, point, sizeof(point));
    }

    expect_true("a 256-byte domain separation tag is refused",
                cch2c_p256_hash_to_field(long_dst, sizeof(long_dst), "m", 1, u0, u1) == -1);
    expect_true("a null field output is refused",
                cch2c_p256_hash_to_field("d", 1, "m", 1, NULL, u1) == -1);
    expect_true("a null point output is refused",
                cch2c_p256_hash_to_curve("d", 1, "m", 1, NULL) == -1);
    expect_true("a 255-byte domain separation tag is accepted",
                cch2c_p256_hash_to_curve(long_dst, 255, "m", 1, point) == 0);

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed = 1;
    }
    printf("libcc_kext_h2c: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
