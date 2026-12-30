/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * PKCS #7 ciphertexts made with OpenSSL 3.5.10 (`openssl enc -aes-128-cbc` etc.,
 * default padding). Plaintext byte i is (i + 1) & 0xff; entry[len] is the
 * ciphertext of the first len plaintext bytes, padded to the next whole block.
 */
#ifndef LIBCC_KEXT_COMMONCRYPTO_COMPAT_PAD_VECTORS_H
#define LIBCC_KEXT_COMMONCRYPTO_COMPAT_PAD_VECTORS_H

/* aes_cbc: aes-128-cbc, OpenSSL 3.5.10 */
static const char *const aes_cbc_ct[49] = {
    "0a940bb5416ef045f1c39458c653ea5a",                                 /* 0 -> 16 */
    "73d8e3816fb297cf4ab315e2382df264",                                 /* 1 -> 16 */
    "c11858acb366fe578a2e4b789be25a0c",                                 /* 2 -> 16 */
    "8cb887b461459c1bccc2d79b8d0ecca4",                                 /* 3 -> 16 */
    "2ff57f1d974a4b40b1a392f789ac321b",                                 /* 4 -> 16 */
    "37b68ccb00c56f42e324b5d8925571d8",                                 /* 5 -> 16 */
    "df8d09135d56f296d7a9dd9bc5a49ca3",                                 /* 6 -> 16 */
    "8777b8e784daaf750c8270c0221a9844",                                 /* 7 -> 16 */
    "2feb1f77b8c7014d92545c16f5836eda",                                 /* 8 -> 16 */
    "71904a67dcacadee15699fc06f8526a4",                                 /* 9 -> 16 */
    "3e6a71dbf41286990744a32fa3814a7a",                                 /* 10 -> 16 */
    "c8952cfbf61138b5139aa06f9437c31a",                                 /* 11 -> 16 */
    "5564e675e6205baaea665821aee88d99",                                 /* 12 -> 16 */
    "55640470cf8611cbef709c2827a6892b",                                 /* 13 -> 16 */
    "4eb96a42c9759085a88a897f03e918dc",                                 /* 14 -> 16 */
    "08d41533ff4c4d61a8f025ee332c379c",                                 /* 15 -> 16 */
    "c954e31034ca62251b8ceee58968211c56617582f11e17a7d1e19abe720d7fc7", /* 16 -> 32 */
    "c954e31034ca62251b8ceee58968211c7a5e30d76f36c3859fc18fa4deb6d9cb", /* 17 -> 32 */
    "c954e31034ca62251b8ceee58968211cfaf71195e6d395830259d30d5c5a238f", /* 18 -> 32 */
    "c954e31034ca62251b8ceee58968211cf44c2dbfc5db13d2435f7c1eaefc96eb", /* 19 -> 32 */
    "c954e31034ca62251b8ceee58968211cb962e33063ce78b6b8bde083b4fb985f", /* 20 -> 32 */
    "c954e31034ca62251b8ceee58968211c24b861cfc18c65a356c2911fdaee03b8", /* 21 -> 32 */
    "c954e31034ca62251b8ceee58968211c826b83ff28ff8f2fbc436496424e036e", /* 22 -> 32 */
    "c954e31034ca62251b8ceee58968211c9849bc16083ac7b9cdf43c9bf9410d2f", /* 23 -> 32 */
    "c954e31034ca62251b8ceee58968211c7c5911fb1d6fca22692c04163ce5dc12", /* 24 -> 32 */
    "c954e31034ca62251b8ceee58968211ca11bd98af59ab13773ba3da31438b821", /* 25 -> 32 */
    "c954e31034ca62251b8ceee58968211c8fdbc61920c682e3ff8542847c78bb82", /* 26 -> 32 */
    "c954e31034ca62251b8ceee58968211c027de9a524410056e00e65e92c64e520", /* 27 -> 32 */
    "c954e31034ca62251b8ceee58968211cbb273635bd62e1a49e99c22c0a677a8d", /* 28 -> 32 */
    "c954e31034ca62251b8ceee58968211c05149f802438301ffa76cfbd57145882", /* 29 -> 32 */
    "c954e31034ca62251b8ceee58968211ce8d799dd439166af09777f5bd032ef70", /* 30 -> 32 */
    "c954e31034ca62251b8ceee58968211c434a2057e88e70f93a10ea0258a6150a", /* 31 -> 32 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc86f5d6de221c659e39accf307bf8c1"
    "84", /* 32 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc434a60512bf96b1df89fd5f608d217"
    "7a", /* 33 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bcd94a49d7ffc4757d9fbb207a46ca4d"
    "ef", /* 34 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bcac8000ef19ecd451dc1a63c19290de"
    "67", /* 35 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc3c5e6193d849575c87155d7e779508"
    "f1", /* 36 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc4c50811ef4a084cfba7d64e4150ede"
    "e7", /* 37 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc411fd2cecb2547a307b3cfe6430885"
    "d7", /* 38 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc9fe536fe71f2042a14c72a4a66b2b0"
    "51", /* 39 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc06fc5e31b73db3d3aeac4d6434d38e"
    "a1", /* 40 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc18e3b937e9655881acebb7b31c226d"
    "3e", /* 41 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bcd653a773840f465df486fa27b34f6c"
    "54", /* 42 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc874bd478020abace7def7d28d47470"
    "cb", /* 43 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bcee7a18f621311628fbe71831853530"
    "b2", /* 44 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc25729368734a93c7c4fb6c9af9565c"
    "b4", /* 45 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bceca0cd3299aeba9b8c5eda2e7313cf"
    "ed", /* 46 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc3517bd5fd61098d16c5e3209c72ce4"
    "0f", /* 47 -> 48 */
    "c954e31034ca62251b8ceee58968211cf91260f125cbde619bcfdbfacfba91bc6230d7a0e5fc7ba86ce2029dce8f9c"
    "d175bea82f195c02a0f3f936b7ff6cdc3c", /* 48 -> 64 */
};
/* aes_ecb: aes-128-ecb, OpenSSL 3.5.10 */
static const char *const aes_ecb_ct[49] = {
    "954f64f2e4e86e9eee82d20216684899",                                 /* 0 -> 16 */
    "f8e37368d05f601e18ec295fb3c4392c",                                 /* 1 -> 16 */
    "fbcf0ba53827f68fe902bac5a2b993ba",                                 /* 2 -> 16 */
    "d5e2ff666fdc11326e47729358fae840",                                 /* 3 -> 16 */
    "102bfc2e292ff9c2799b25c04f101b6d",                                 /* 4 -> 16 */
    "47b6b76d59a92e8d3ab9abd0e287571d",                                 /* 5 -> 16 */
    "fc480106c439b1e7615896242a9e7285",                                 /* 6 -> 16 */
    "3781fb3a5ebdb20e9452789e359db4c5",                                 /* 7 -> 16 */
    "07f52205486e0c6c968c1cb7c005d966",                                 /* 8 -> 16 */
    "89f8b434b5f9656bcea36e0826a609b9",                                 /* 9 -> 16 */
    "dd991594c3d927ab732935d764c23568",                                 /* 10 -> 16 */
    "451795ff4e2fc3b23711cf93ad7ad392",                                 /* 11 -> 16 */
    "1086bb9d81d9116d050c41ebe94bfa2f",                                 /* 12 -> 16 */
    "2f3576c404ce50ca47344ffb05ea5f42",                                 /* 13 -> 16 */
    "e658b6281a5ad4b582c5a1d39cdafc93",                                 /* 14 -> 16 */
    "c49fb9e83c46087a555183a9dc511ee9",                                 /* 15 -> 16 */
    "0892085605be8f349f584af993df11f8954f64f2e4e86e9eee82d20216684899", /* 16 -> 32 */
    "0892085605be8f349f584af993df11f84bd8392f17bd51cc6e93b416db5cf732", /* 17 -> 32 */
    "0892085605be8f349f584af993df11f809dd9ea0dd428653d161afb1a1dc8dde", /* 18 -> 32 */
    "0892085605be8f349f584af993df11f8367a6f229cdcc8db5a0158fa8c053a1a", /* 19 -> 32 */
    "0892085605be8f349f584af993df11f84e59117504d172984267e383c8065035", /* 20 -> 32 */
    "0892085605be8f349f584af993df11f801d3017f7002486f34cfb3331cc485e1", /* 21 -> 32 */
    "0892085605be8f349f584af993df11f8ae33adedc5ae7bf20b09d52badf3f6c4", /* 22 -> 32 */
    "0892085605be8f349f584af993df11f8eceb0dbf7ae2550cae1f9f2d25ecc7a3", /* 23 -> 32 */
    "0892085605be8f349f584af993df11f86c0be94c0caf4092a987b88e6b77fd51", /* 24 -> 32 */
    "0892085605be8f349f584af993df11f8fe54671cea19988aa82431509a787a07", /* 25 -> 32 */
    "0892085605be8f349f584af993df11f82226780bad7b93bb50ba15f80ed348d4", /* 26 -> 32 */
    "0892085605be8f349f584af993df11f8a1c34b9b9e309b53d70034c419077ae4", /* 27 -> 32 */
    "0892085605be8f349f584af993df11f8d184df837d04ca672250b84103d00974", /* 28 -> 32 */
    "0892085605be8f349f584af993df11f8193f6129c6252c8b73b8daa940bcb7fd", /* 29 -> 32 */
    "0892085605be8f349f584af993df11f82220035028b6214c5af2803af1d4715c", /* 30 -> 32 */
    "0892085605be8f349f584af993df11f8f2ab3676010859369189cea5e872005f", /* 31 -> 32 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42954f64f2e4e86e9eee82d202166848"
    "99", /* 32 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42ec19c77a6de4cfedcef118e23f0be2"
    "7e", /* 33 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42ab2609d5d36b33c2fc406014a48800"
    "3a", /* 34 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f428e2196cc38565f2aa645834a35928d"
    "82", /* 35 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4282b66bc2eb48a02b72ba02ea7a9576"
    "76", /* 36 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f428754e08377f6c9f211144f8ec97b03"
    "5e", /* 37 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f422fcffe79a7089d6a6533b3da3d19c2"
    "11", /* 38 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42e9f4756c655770fb572ec4155fe79e"
    "04", /* 39 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42e26728cf243099bf650b7023258fdc"
    "c2", /* 40 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4205bbcc718b0dadfbc71c207b07b733"
    "19", /* 41 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4275cf5eb5d0d95c218061fb1a1ea62a"
    "e1", /* 42 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f426c95df546b3d14d1014f22d0a457c2"
    "ac", /* 43 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4294c7ddba6b5b5c88c8260225de7dad"
    "f1", /* 44 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42ae936be167cbdea8a253cc92103963"
    "e8", /* 45 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4244b016dc346e5b5a38fde008e90c09"
    "15", /* 46 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f4266a25b3aa4c8b483c1deddf8fde67f"
    "6a", /* 47 -> 48 */
    "0892085605be8f349f584af993df11f81814c5d95bb42f2278c1dd6b74837f42e307d06b2dd1f1d6b76cc3978a9266"
    "23954f64f2e4e86e9eee82d20216684899", /* 48 -> 64 */
};
/* des_cbc: des-cbc, OpenSSL 3.5.10 */
static const char *const des_cbc_ct[25] = {
    "d6b48063c1ad030b",                                                 /* 0 -> 8 */
    "cb21bc4f9e81c83c",                                                 /* 1 -> 8 */
    "b43d4a737afe9312",                                                 /* 2 -> 8 */
    "3d76f02e16d18dfb",                                                 /* 3 -> 8 */
    "0946541d9852c612",                                                 /* 4 -> 8 */
    "62e5b1ad6d7d2362",                                                 /* 5 -> 8 */
    "60e0e56f47491fd8",                                                 /* 6 -> 8 */
    "be5ab0eeaa9eefef",                                                 /* 7 -> 8 */
    "d5d44ff720683d0dd41177bb2aa9742f",                                 /* 8 -> 16 */
    "d5d44ff720683d0d485063b353cf2fb5",                                 /* 9 -> 16 */
    "d5d44ff720683d0d5b52728a3e028ba8",                                 /* 10 -> 16 */
    "d5d44ff720683d0de8cd2bdce5fb865e",                                 /* 11 -> 16 */
    "d5d44ff720683d0dd312cdfcd38a9c55",                                 /* 12 -> 16 */
    "d5d44ff720683d0dfa63b78e7215c6ee",                                 /* 13 -> 16 */
    "d5d44ff720683d0de6bca89ac2a037c8",                                 /* 14 -> 16 */
    "d5d44ff720683d0db8a817461950cb54",                                 /* 15 -> 16 */
    "d5d44ff720683d0def8683af7615a865da3f88c557ba60b8",                 /* 16 -> 24 */
    "d5d44ff720683d0def8683af7615a865a7741081d9d0a650",                 /* 17 -> 24 */
    "d5d44ff720683d0def8683af7615a865699aafc69fee4173",                 /* 18 -> 24 */
    "d5d44ff720683d0def8683af7615a865116e43a8d6198550",                 /* 19 -> 24 */
    "d5d44ff720683d0def8683af7615a86592edc097ecd7854e",                 /* 20 -> 24 */
    "d5d44ff720683d0def8683af7615a865ba708380e75abdbd",                 /* 21 -> 24 */
    "d5d44ff720683d0def8683af7615a86579f298e0d5817b0e",                 /* 22 -> 24 */
    "d5d44ff720683d0def8683af7615a8656d417cb6ebd8b66a",                 /* 23 -> 24 */
    "d5d44ff720683d0def8683af7615a8659f8a2d9bec7ceb0c3eb46083a0e7332d", /* 24 -> 32 */
};
/* des_ecb: des-ecb, OpenSSL 3.5.10 */
static const char *const des_ecb_ct[25] = {
    "086f9a1d74c94d4e",                                                 /* 0 -> 8 */
    "f2ab1c9e707dcc92",                                                 /* 1 -> 8 */
    "473fdede878c9542",                                                 /* 2 -> 8 */
    "98c640c8aadf724e",                                                 /* 3 -> 8 */
    "efbaad6414727499",                                                 /* 4 -> 8 */
    "a5480dde17504ca1",                                                 /* 5 -> 8 */
    "2e43c041bd6550b6",                                                 /* 6 -> 8 */
    "df2458c7395177e0",                                                 /* 7 -> 8 */
    "e68f791bab16d4e6086f9a1d74c94d4e",                                 /* 8 -> 16 */
    "e68f791bab16d4e638840d69ff82a8c2",                                 /* 9 -> 16 */
    "e68f791bab16d4e622bc7964cfa9b99f",                                 /* 10 -> 16 */
    "e68f791bab16d4e673b8286c47f08df1",                                 /* 11 -> 16 */
    "e68f791bab16d4e618b903c08722cffe",                                 /* 12 -> 16 */
    "e68f791bab16d4e68cf3f0c0cbb0c0be",                                 /* 13 -> 16 */
    "e68f791bab16d4e6cf2014eaf06a5ab6",                                 /* 14 -> 16 */
    "e68f791bab16d4e616c987b36f07060a",                                 /* 15 -> 16 */
    "e68f791bab16d4e620feba82e964a93f086f9a1d74c94d4e",                 /* 16 -> 24 */
    "e68f791bab16d4e620feba82e964a93ffe4c392c32d7eb50",                 /* 17 -> 24 */
    "e68f791bab16d4e620feba82e964a93f28e89ab09c83d3a0",                 /* 18 -> 24 */
    "e68f791bab16d4e620feba82e964a93fd2bacc53d1763401",                 /* 19 -> 24 */
    "e68f791bab16d4e620feba82e964a93f47bd90abeb66f832",                 /* 20 -> 24 */
    "e68f791bab16d4e620feba82e964a93fa2ce5b8b7fc945de",                 /* 21 -> 24 */
    "e68f791bab16d4e620feba82e964a93f9ef069f069a42192",                 /* 22 -> 24 */
    "e68f791bab16d4e620feba82e964a93f91d96d02f7d80f74",                 /* 23 -> 24 */
    "e68f791bab16d4e620feba82e964a93f1051582c4b0e590a086f9a1d74c94d4e", /* 24 -> 32 */
};
/* tdes_cbc: des-ede3-cbc, OpenSSL 3.5.10 */
static const char *const tdes_cbc_ct[25] = {
    "58a1796ca5f8b71e",                                                 /* 0 -> 8 */
    "d12af926264991ca",                                                 /* 1 -> 8 */
    "0e9e299f4244b5e7",                                                 /* 2 -> 8 */
    "ea45959b057e17fa",                                                 /* 3 -> 8 */
    "8e8db0dba67aae91",                                                 /* 4 -> 8 */
    "c3a82c01bc1f46fb",                                                 /* 5 -> 8 */
    "d7b4454d066196ab",                                                 /* 6 -> 8 */
    "9b09080aac4a518f",                                                 /* 7 -> 8 */
    "08d7b4fb629d08854a1982e9c289a172",                                 /* 8 -> 16 */
    "08d7b4fb629d08857ccbfb571a28b979",                                 /* 9 -> 16 */
    "08d7b4fb629d08859ae786d093e24594",                                 /* 10 -> 16 */
    "08d7b4fb629d088521fb49ff14a91c30",                                 /* 11 -> 16 */
    "08d7b4fb629d0885209cb2c29e1d818e",                                 /* 12 -> 16 */
    "08d7b4fb629d0885ab950460cb7c564b",                                 /* 13 -> 16 */
    "08d7b4fb629d08851a7df461f7d600a5",                                 /* 14 -> 16 */
    "08d7b4fb629d08852c689143ded741a9",                                 /* 15 -> 16 */
    "08d7b4fb629d0885a121d2f767ee4cbd2b91e3c21ab219db",                 /* 16 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbd26f203c487b3ffd9",                 /* 17 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbd54f82421fd882bb2",                 /* 18 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbdfff413cf046cf6ed",                 /* 19 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbd85b286977f47695f",                 /* 20 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbda81c0fb64475b299",                 /* 21 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbda20c40c5c404a85c",                 /* 22 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbd65606145dbeb7697",                 /* 23 -> 24 */
    "08d7b4fb629d0885a121d2f767ee4cbd74bd72e3e8b3946885d627fd245e1040", /* 24 -> 32 */
};
/* tdes_ecb: des-ede3-ecb, OpenSSL 3.5.10 */
static const char *const tdes_ecb_ct[25] = {
    "2e24eeb85aef49ae",                                                 /* 0 -> 8 */
    "3e8249d331a19592",                                                 /* 1 -> 8 */
    "85a0c3be3bc31ebf",                                                 /* 2 -> 8 */
    "0d1a76efeb84b04e",                                                 /* 3 -> 8 */
    "f0730372ad35e606",                                                 /* 4 -> 8 */
    "6a3c90257b7c0a62",                                                 /* 5 -> 8 */
    "e982d5518a11faac",                                                 /* 6 -> 8 */
    "b065fba6cbc35d9c",                                                 /* 7 -> 8 */
    "a85ceb8cdadff8082e24eeb85aef49ae",                                 /* 8 -> 16 */
    "a85ceb8cdadff808a892c5bfa5ed6480",                                 /* 9 -> 16 */
    "a85ceb8cdadff808e726ee738acac7fd",                                 /* 10 -> 16 */
    "a85ceb8cdadff8083b0e36c2d3e90c4b",                                 /* 11 -> 16 */
    "a85ceb8cdadff808619e01aa4be59d4f",                                 /* 12 -> 16 */
    "a85ceb8cdadff808c6305660ff650d86",                                 /* 13 -> 16 */
    "a85ceb8cdadff808892b6bdc68574e52",                                 /* 14 -> 16 */
    "a85ceb8cdadff8084daf27775db7bf06",                                 /* 15 -> 16 */
    "a85ceb8cdadff80855d4ed36ca9af7ab2e24eeb85aef49ae",                 /* 16 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7abbdacd54c9da51995",                 /* 17 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7aba6ac257a4d43bab7",                 /* 18 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7abc7ac3513f6edd90b",                 /* 19 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7ab727cc3d500210804",                 /* 20 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7ab300796932b2b4541",                 /* 21 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7ab8be2e2107115b096",                 /* 22 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7ab1b5c1237d80e9e9f",                 /* 23 -> 24 */
    "a85ceb8cdadff80855d4ed36ca9af7ab64e96b5084ab2dc62e24eeb85aef49ae", /* 24 -> 32 */
};

#endif
