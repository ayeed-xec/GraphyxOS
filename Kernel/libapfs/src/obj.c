/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/byteorder.h>
#include <apfs/disk.h>
#include <apfs/fletcher.h>

int apfs_obj_verify(const void *obj, size_t len)
{
    if (obj == NULL || len < APFS_OBJ_HDR_SIZE || ((len - 8) % 4) != 0)
        return APFS_ERR_BOUNDS;
    const uint8_t *p = obj;
    uint64_t stored = apfs_le64(p);
    uint64_t calc = apfs_fletcher64(p, len);
    if (stored != calc)
        return APFS_ERR_CKSUM;
    return APFS_ERR_OK;
}

int apfs_obj_type_check(const void *obj, size_t len, uint32_t want_type, uint32_t want_storage,
                        int check_subtype, uint32_t want_subtype)
{
    int err = apfs_obj_verify(obj, len);
    if (err != APFS_ERR_OK)
        return err;
    const uint8_t *p = obj;
    uint32_t type = apfs_le32(p + 24);
    if ((type & APFS_OBJ_STORAGETYPE_MASK) != want_storage)
        return APFS_ERR_TYPE;
    uint32_t storage = type & APFS_OBJ_STORAGETYPE_MASK;
    if (storage == (APFS_OBJ_EPHEMERAL | APFS_OBJ_PHYSICAL))
        return APFS_ERR_TYPE;
    if ((type & APFS_OBJ_TYPE_MASK) != want_type)
        return APFS_ERR_TYPE;
    if (check_subtype && apfs_le32(p + 28) != want_subtype)
        return APFS_ERR_TYPE;
    if ((type & APFS_OBJ_NOHEADER) != 0)
        return APFS_ERR_TYPE;
    return APFS_ERR_OK;
}

uint64_t apfs_jkey_type(uint64_t hdr)
{
    return (hdr >> 60) & 0xfu;
}

uint64_t apfs_jkey_id(uint64_t hdr)
{
    return hdr & APFS_JKEY_ID_MASK;
}
