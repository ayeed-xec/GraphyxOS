/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/byteorder.h>
#include <apfs/fletcher.h>

#define FLETCHER_MOD 0xffffffffull
#define FLETCHER_RUN 4096u

static uint64_t fletcher_sum(const uint8_t *data, size_t len, uint32_t *a_out, uint32_t *b_out)
{
    uint64_t a = 0;
    uint64_t b = 0;
    size_t i = 0;
    while (i + 4 <= len) {
        size_t end = len - i > FLETCHER_RUN * 4 ? i + FLETCHER_RUN * 4 : len;
        for (; i + 4 <= end; i += 4) {
            a += apfs_le32(data + i);
            b += a;
        }
        a %= FLETCHER_MOD;
        b %= FLETCHER_MOD;
    }
    *a_out = (uint32_t)a;
    *b_out = (uint32_t)b;
    return 0;
}

uint64_t apfs_fletcher64(const void *data, size_t len)
{
    if (data == NULL || len < 8 || ((len - 8) % 4) != 0)
        return 0;
    const uint8_t *p = data;
    if (len == 8)
        return 0;
    uint32_t a;
    uint32_t b;
    fletcher_sum(p + 8, len - 8, &a, &b);
    uint64_t ab = ((uint64_t)a + (uint64_t)b) % FLETCHER_MOD;
    uint32_t c1 = (uint32_t)(FLETCHER_MOD - ab);
    if (c1 == 0)
        c1 = 0xffffffffu;
    uint64_t ac1 = ((uint64_t)a + (uint64_t)c1) % FLETCHER_MOD;
    uint32_t c2 = (uint32_t)(FLETCHER_MOD - ac1);
    if (c2 == 0)
        c2 = 0xffffffffu;
    return ((uint64_t)c2 << 32) | (uint64_t)c1;
}
