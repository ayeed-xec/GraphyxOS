/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/hash.h>

#include "unicode_tables.h"

#define APFS_HASH_MASK 0x003fffffu
#define APFS_PENDING_MAX 32

struct apfs_pending {
    uint32_t cp[APFS_PENDING_MAX];
    uint8_t ccc[APFS_PENDING_MAX];
    uint32_t count;
};

struct apfs_hash_state {
    struct apfs_pending pending;
    uint32_t crc;
};

static uint32_t crc32c_update(uint32_t crc, uint8_t byte)
{
    uint32_t v = crc ^ (uint32_t)byte;
    for (int i = 0; i < 8; i++)
        v = (v >> 1) ^ (0x82f63b78u & (uint32_t) - (int32_t)(v & 1u));
    return v;
}

uint32_t apfs_crc32c(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; i++)
        crc = crc32c_update(crc, p[i]);
    return crc ^ 0xffffffffu;
}

static void hash_u32(struct apfs_hash_state *st, uint32_t v)
{
    st->crc = crc32c_update(st->crc, (uint8_t)(v & 0xffu));
    st->crc = crc32c_update(st->crc, (uint8_t)((v >> 8) & 0xffu));
    st->crc = crc32c_update(st->crc, (uint8_t)((v >> 16) & 0xffu));
    st->crc = crc32c_update(st->crc, (uint8_t)((v >> 24) & 0xffu));
}

static void pending_flush(struct apfs_hash_state *st)
{
    for (uint32_t i = 0; i < st->pending.count; i++)
        hash_u32(st, st->pending.cp[i]);
    st->pending.count = 0;
}

static int emit_ordered(struct apfs_hash_state *st, uint32_t cp, uint8_t ccc)
{
    if (ccc == 0) {
        pending_flush(st);
        hash_u32(st, cp);
        return 0;
    }
    if (st->pending.count >= APFS_PENDING_MAX)
        return -1;
    uint32_t pos = st->pending.count;
    while (pos > 0 && st->pending.ccc[pos - 1] > ccc) {
        st->pending.cp[pos] = st->pending.cp[pos - 1];
        st->pending.ccc[pos] = st->pending.ccc[pos - 1];
        pos--;
    }
    st->pending.cp[pos] = cp;
    st->pending.ccc[pos] = ccc;
    st->pending.count++;
    return 0;
}

static int emit_nfd(struct apfs_hash_state *st, uint32_t cp)
{
    struct apfs_unicode_seq seq;
    if (0xAC00u <= cp && cp <= 0xD7A3u) {
        uint32_t s = cp - 0xAC00u;
        if (emit_ordered(st, 0x1100u + s / 588u, 0) != 0)
            return -1;
        if (emit_ordered(st, 0x1161u + (s % 588u) / 28u, 0) != 0)
            return -1;
        if (s % 28u != 0 && emit_ordered(st, 0x11A7u + s % 28u, 0) != 0)
            return -1;
        return 0;
    }
    if (apfs_unicode_nfd(cp, &seq) != 0) {
        for (uint32_t i = 0; i < seq.len; i++) {
            if (emit_ordered(st, seq.cp[i], apfs_unicode_ccc(seq.cp[i])) != 0)
                return -1;
        }
        return 0;
    }
    return emit_ordered(st, cp, apfs_unicode_ccc(cp));
}

static int emit_folded(struct apfs_hash_state *st, uint32_t cp, int case_insensitive)
{
    struct apfs_unicode_seq seq;
    if (case_insensitive && apfs_unicode_fold(cp, &seq) != 0) {
        for (uint32_t i = 0; i < seq.len; i++) {
            if (emit_nfd(st, seq.cp[i]) != 0)
                return -1;
        }
        return 0;
    }
    return emit_nfd(st, cp);
}

static int utf8_decode(const uint8_t *name, size_t len, size_t *pos, uint32_t *out)
{
    size_t i = *pos;
    if (i >= len)
        return -1;
    uint8_t b0 = name[i];
    if (b0 < 0x80u) {
        if (b0 == 0)
            return -1;
        *out = b0;
        *pos = i + 1;
        return 0;
    }
    uint32_t cp;
    size_t need;
    if ((b0 & 0xe0u) == 0xc0u) {
        cp = b0 & 0x1fu;
        need = 1;
        if (cp < 2)
            return -1;
    }
    else if ((b0 & 0xf0u) == 0xe0u) {
        cp = b0 & 0x0fu;
        need = 2;
    }
    else if ((b0 & 0xf8u) == 0xf0u) {
        cp = b0 & 0x07u;
        need = 3;
    }
    else {
        return -1;
    }
    if (i + 1 + need > len)
        return -1;
    for (size_t j = 0; j < need; j++) {
        uint8_t b = name[i + 1 + j];
        if ((b & 0xc0u) != 0x80u)
            return -1;
        cp = (cp << 6) | (uint32_t)(b & 0x3fu);
    }
    if (need == 2 && cp < 0x800u)
        return -1;
    if (need == 3 && cp < 0x10000u)
        return -1;
    if (cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu))
        return -1;
    *out = cp;
    *pos = i + 1 + need;
    return 0;
}

int apfs_name_hash_utf8(const uint8_t *name, size_t len, int case_insensitive, uint32_t *hash_out)
{
    if (name == NULL || hash_out == NULL)
        return -5;
    struct apfs_hash_state st;
    st.crc = 0xffffffffu;
    st.pending.count = 0;
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp;
        if (utf8_decode(name, len, &pos, &cp) != 0)
            return -5;
        if (emit_folded(&st, cp, case_insensitive) != 0)
            return -4;
    }
    pending_flush(&st);
    *hash_out = (~(st.crc ^ 0xffffffffu)) & APFS_HASH_MASK;
    return 0;
}
