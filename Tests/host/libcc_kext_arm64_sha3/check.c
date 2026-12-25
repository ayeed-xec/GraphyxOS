/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Keccak-f[1600] on the ARMv8.2 SHA-3 instructions (EOR3, RAX1, XAR).
 *
 * Two anchors, because a permutation that is wrong on most inputs can still
 * produce a right digest for `abc`:
 *   - the all-zero state, whose published output is f1258f7940e1dde7 84d5ccf9
 *     33c0478a ... , so a wrong round constant or lane order fails immediately;
 *   - the portable permutation in the same tree, which the SHA-3 suite pins to
 *     FIPS 202, compared state for state over 60 random states.
 */

#include <corecrypto/ccsha3.h>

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

void cckeccak_f1600_armv82(uint64_t state[25]);
void cckeccak_f1600(uint64_t state[25]);
int cc_cpu_has(unsigned bit);

/* The bit is CC_CPU_ARM_SHA3 in src/cpu/cc_cpu.h. */
#define ARM_SHA3_BIT (1u << 7)

static uint32_t rng_state = 0xa5a5a5a5u;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void hex(const uint8_t *in, char *out, size_t n)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * n] = '\0';
}

int main(void)
{
    uint8_t out[64];
    char got[129];

    /* The all-zero state against the published Keccak-f value. */
    {
        uint64_t state[25] = {0};
        int ok;

        cckeccak_f1600_armv82(state);
        ok = state[0] == 0xf1258f7940e1dde7ull && state[1] == 0x84d5ccf933c0478aull;
        check(ok, "zero state matches the published Keccak-f value");
    }

    /* 60 random states against the portable permutation the SHA-3 suite pins. */
    {
        int agree = 1;
        int first = -1;

        for (int t = 0; t < 60; t++) {
            uint64_t accel[25], ref[25];

            for (int i = 0; i < 25; i++) {
                accel[i] = ((uint64_t)rng_next() << 32) | rng_next();
            }
            memcpy(ref, accel, sizeof ref);
            cckeccak_f1600_armv82(accel);
            cckeccak_f1600(ref);
            if (memcmp(accel, ref, sizeof ref) != 0) {
                agree = 0;
                if (first < 0) {
                    first = t;
                }
            }
        }
        if (first >= 0) {
            printf("first divergent state %d\n", first);
        }
        check(agree, "accelerated permutation matches the portable oracle over 60 states");
    }

    /* FIPS 202 digests through the public interface. */
    {
        const struct ccdigest_info *di = ccsha3_256_di();

        ccsha3_digest(di, 3, "abc", out);
        hex(out, got, 32);
        check(strcmp(got, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532") == 0,
              "SHA3-256(abc)");
    }
    {
        ccshake128(16, out, 3, (const void *)"abc");
        hex(out, got, 16);
        check(strcmp(got, "5881092dd818bf5cf8a3ddb793fbcba7") == 0, "SHAKE128(abc, 16)");
    }

    printf("CPU SHA3 bit %s here\n", cc_cpu_has(ARM_SHA3_BIT) ? "set" : "clear");
    printf("libcc_kext_arm64_sha3: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
