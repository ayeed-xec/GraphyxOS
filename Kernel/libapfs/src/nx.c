/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/nx.h>

#define NX_MAX_DESC_BLOCKS 65536u
/* The space manager of the largest container is a few blocks: its lists are elsewhere. */
#define NX_MAX_SPACEMAN_BYTES (1u << 20)
/* How many damaged checkpoints are passed over. A descriptor ring that Apple's tools make holds
   4 to 142 of them, and one step back is the only one that is always sound (probes D.3). */
#define NX_MAX_FALLBACKS 256u

static int pow2_block(uint32_t v)
{
    return v >= 4096u && v <= 65536u && (v & (v - 1)) == 0;
}

static int range_ok(uint64_t base, uint64_t count, uint64_t total)
{
    return base <= total && count <= total - base;
}

static int read_checked(const struct apfs_host *host, uint32_t block_size, uint64_t block_count,
                        uint64_t paddr, uint8_t *buf)
{
    int rc;

    if (block_count == 0 || paddr >= block_count || paddr > UINT64_MAX / block_size)
        return APFS_ERR_BOUNDS;
    rc = host->read_blocks(host->dev, paddr, 1, buf);
    if (rc != 0)
        return APFS_ERR_IO;
    return apfs_obj_verify(buf, block_size);
}

static int read_object(const struct apfs_host *host, uint32_t block_size, uint64_t block_count,
                       uint64_t paddr, uint32_t blocks, uint8_t *buf)
{
    int rc;

    if (blocks == 0 || !range_ok(paddr, blocks, block_count) || paddr > UINT64_MAX / block_size)
        return APFS_ERR_BOUNDS;
    rc = host->read_blocks(host->dev, paddr, blocks, buf);
    if (rc != 0)
        return APFS_ERR_IO;
    return apfs_obj_verify(buf, (size_t)blocks * block_size);
}

/* Block 0 only says where the rings are, and it is written at unmount. The checkpoint's own
   superblock has to agree about them; it alone says how large the container is and what a reader
   has to know. */
static int ephemeral_nx_parse(const uint8_t *buf, const struct apfs_nx *nx, uint64_t xid,
                              struct apfs_nx *out)
{
    uint32_t type;
    size_t off;
    uint32_t i;
    uint32_t max_fs;

    type = apfs_le32(buf + 24);
    if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_NX_SUPERBLOCK ||
        (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL || (type & APFS_OBJ_NOHEADER))
        return APFS_ERR_TYPE;
    if (apfs_le64(buf + 8) != APFS_OID_NX_SUPERBLOCK)
        return APFS_ERR_TYPE;
    if (apfs_le64(buf + 16) != xid)
        return APFS_ERR_TYPE;
    if (apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_magic)) != APFS_NX_MAGIC_DISK)
        return APFS_ERR_MAGIC;
    if (apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_block_size)) != nx->block_size ||
        apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_blocks)) !=
            nx->xp_desc_blocks ||
        apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_base)) != nx->xp_desc_base ||
        apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_xp_data_blocks)) !=
            nx->xp_data_blocks ||
        apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_xp_data_base)) != nx->xp_data_base)
        return APFS_ERR_CORRUPT;
    if (apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_incompatible_features)) !=
        APFS_NX_INCOMPAT_VERSION2)
        return APFS_ERR_UNSUPPORTED;
    out->block_count = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_block_count));
    if (out->block_count > UINT64_MAX / nx->block_size ||
        !range_ok(nx->xp_desc_base, nx->xp_desc_blocks, out->block_count) ||
        !range_ok(nx->xp_data_base, nx->xp_data_blocks, out->block_count))
        return APFS_ERR_BOUNDS;
    max_fs = apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_max_file_systems));
    if (max_fs > APFS_NX_MAX_FILE_SYSTEMS)
        return APFS_ERR_CORRUPT;
    out->max_fs = max_fs;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        off = offsetof(struct apfs_nx_superblock, nx_fs_oid) + (size_t)i * 8u;
        out->fs_oid[i] = apfs_le64(buf + off);
    }
    out->omap_oid = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_omap_oid));
    out->spaceman_oid = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_spaceman_oid));
    if (out->omap_oid == 0)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int checkpoint_validate(struct apfs_nx *nx, uint64_t sb_paddr, uint64_t xid, uint8_t *sb_buf,
                               uint8_t *mapbuf, uint8_t *objbuf)
{
    uint32_t i;
    uint32_t k;
    uint32_t map_blocks;
    uint32_t desc_index;
    uint32_t desc_len;
    uint32_t total = 0;
    uint32_t blocks = 0; /* of the objects so far */
    uint64_t first_map = 0;
    size_t base = offsetof(struct apfs_checkpoint_map_phys, cpm_flags) + 8u;
    struct apfs_nx parsed;
    int err;
    uint32_t block_size = nx->block_size;

    err = ephemeral_nx_parse(sb_buf, nx, xid, &parsed);
    if (err != APFS_ERR_OK)
        return err;
    desc_index = apfs_le32(sb_buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_index));
    desc_len = apfs_le32(sb_buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_len));
    if (desc_len == 0 || desc_len > nx->xp_desc_blocks || desc_index >= nx->xp_desc_blocks)
        return APFS_ERR_CORRUPT;
    if (((uint64_t)desc_index + desc_len - 1) % nx->xp_desc_blocks != sb_paddr - nx->xp_desc_base)
        return APFS_ERR_CORRUPT;
    if (parsed.omap_oid >= parsed.block_count)
        return APFS_ERR_BOUNDS;
    map_blocks = desc_len - 1;
    for (k = 0; k < map_blocks; k++) {
        uint64_t mpaddr = nx->xp_desc_base + (uint64_t)((desc_index + k) % nx->xp_desc_blocks);
        uint32_t mtype;
        uint32_t flags;
        uint32_t count;

        err = read_checked(nx->host, block_size, parsed.block_count, mpaddr, mapbuf);
        if (err != APFS_ERR_OK)
            return err;
        mtype = apfs_le32(mapbuf + 24);
        if ((mtype & APFS_OBJ_TYPE_MASK) != APFS_TYPE_CHECKPOINT_MAP ||
            (mtype & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_PHYSICAL ||
            (mtype & APFS_OBJ_NOHEADER) || apfs_le64(mapbuf + 8) != mpaddr ||
            apfs_le64(mapbuf + 16) != xid)
            return APFS_ERR_TYPE;
        flags = apfs_le32(mapbuf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags));
        if ((flags & ~APFS_CHECKPOINT_MAP_LAST) != 0)
            return APFS_ERR_CORRUPT;
        if (k + 1 == map_blocks) {
            if ((flags & APFS_CHECKPOINT_MAP_LAST) == 0)
                return APFS_ERR_CORRUPT;
        }
        else if ((flags & APFS_CHECKPOINT_MAP_LAST) != 0) {
            return APFS_ERR_CORRUPT;
        }
        count = apfs_le32(mapbuf + offsetof(struct apfs_checkpoint_map_phys, cpm_count));
        if (count == 0 ||
            (uint64_t)base + (uint64_t)count * sizeof(struct apfs_checkpoint_mapping) > block_size)
            return APFS_ERR_BOUNDS;
        if (total > UINT32_MAX - count)
            return APFS_ERR_BOUNDS;
        if (k == 0)
            first_map = mpaddr;
        for (i = 0; i < count; i++) {
            size_t off = base + (size_t)i * sizeof(struct apfs_checkpoint_mapping);
            uint32_t emtype = apfs_le32(mapbuf + off);
            uint32_t emsub = apfs_le32(mapbuf + off + 4);
            uint32_t emsize = apfs_le32(mapbuf + off + 8);
            uint64_t emoid = apfs_le64(mapbuf + off + 24);
            uint64_t empaddr = apfs_le64(mapbuf + off + 32);
            uint32_t storage = emtype & APFS_OBJ_STORAGETYPE_MASK;
            uint32_t obj_blocks;
            uint64_t obj_xid;
            uint8_t *obuf = objbuf;
            int rc;

            if (emsize == 0 || emsize % block_size != 0 || emsize / block_size > nx->xp_data_blocks)
                return APFS_ERR_CORRUPT;
            if (emsize > NX_MAX_SPACEMAN_BYTES)
                return APFS_ERR_UNSUPPORTED;
            if (storage != APFS_OBJ_PHYSICAL && storage != APFS_OBJ_EPHEMERAL)
                return APFS_ERR_TYPE;
            obj_blocks = emsize / block_size;
            /*
             * The objects of a checkpoint are in its data area, each in blocks of its own, so
             * together they are no more than the area. A map that names more names one of them
             * again and again, and each is read and summed to be checked.
             */
            if (obj_blocks > nx->xp_data_blocks - blocks)
                return APFS_ERR_CORRUPT;
            blocks += obj_blocks;
            if (storage == APFS_OBJ_EPHEMERAL &&
                (empaddr < nx->xp_data_base || empaddr - nx->xp_data_base >= nx->xp_data_blocks))
                return APFS_ERR_CORRUPT;
            if (obj_blocks == 1) {
                rc = read_checked(nx->host, block_size, parsed.block_count, empaddr, objbuf);
            }
            else {
                obuf = nx->host->alloc(emsize);
                if (obuf == NULL)
                    return APFS_ERR_NOMEM;
                rc = read_object(nx->host, block_size, parsed.block_count, empaddr, obj_blocks,
                                 obuf);
            }
            if (rc == APFS_ERR_OK) {
                if (apfs_le32(obuf + 24) != emtype || apfs_le32(obuf + 28) != emsub ||
                    apfs_le64(obuf + 8) != emoid) {
                    rc = APFS_ERR_TYPE;
                }
                else {
                    obj_xid = apfs_le64(obuf + 16);
                    if (storage == APFS_OBJ_EPHEMERAL) {
                        if (obj_xid != xid)
                            rc = APFS_ERR_CORRUPT;
                    }
                    else if (obj_xid > xid) {
                        rc = APFS_ERR_CORRUPT;
                    }
                }
            }
            if (obuf != objbuf)
                nx->host->free(obuf, emsize);
            if (rc != APFS_ERR_OK)
                return rc;
        }
        total += count;
    }
    nx->xid = xid;
    nx->sb_paddr = sb_paddr;
    nx->block_count = parsed.block_count;
    nx->omap_oid = parsed.omap_oid;
    nx->spaceman_oid = parsed.spaceman_oid;
    nx->max_fs = parsed.max_fs;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++)
        nx->fs_oid[i] = parsed.fs_oid[i];
    nx->checkpoint_paddr = first_map;
    nx->checkpoint_count = total;
    return APFS_ERR_OK;
}

int apfs_nx_open(struct apfs_host *host, struct apfs_nx *nx)
{
    return apfs_nx_open_before(host, 0, nx);
}

int apfs_nx_open_before(struct apfs_host *host, uint64_t before, struct apfs_nx *nx)
{
    uint8_t *buf;
    uint8_t *objbuf;
    uint8_t *mapbuf;
    uint32_t block_size;
    uint64_t block_count;
    uint64_t desc_base;
    uint32_t desc_blocks;
    uint64_t data_base;
    uint32_t data_blocks;
    uint32_t type;
    uint64_t *ring;
    uint32_t refused = 0;
    uint32_t i;
    int err;
    int rc;

    if (nx == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(host, 1);
    if (rc != APFS_ERR_OK)
        return rc;
    buf = host->alloc(4096);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    host->block_size = 4096;
    rc = host->read_blocks(host->dev, 0, 1, buf);
    if (rc != 0) {
        host->free(buf, 4096);
        return APFS_ERR_IO;
    }
    block_size = apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_block_size));
    type = apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_magic));
    host->free(buf, 4096);
    if (type != APFS_NX_MAGIC_DISK)
        return APFS_ERR_MAGIC;
    if (!pow2_block(block_size))
        return APFS_ERR_CORRUPT;
    buf = host->alloc(block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    host->block_size = block_size;
    rc = host->read_blocks(host->dev, 0, 1, buf);
    if (rc != 0) {
        host->free(buf, block_size);
        return APFS_ERR_IO;
    }
    err = apfs_obj_verify(buf, block_size);
    if (err != APFS_ERR_OK) {
        host->free(buf, block_size);
        return err;
    }
    type = apfs_le32(buf + 24);
    if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_NX_SUPERBLOCK ||
        (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL || (type & APFS_OBJ_NOHEADER) ||
        apfs_le32(buf + 28) != 0 || apfs_le64(buf + 8) != APFS_OID_NX_SUPERBLOCK) {
        host->free(buf, block_size);
        return APFS_ERR_TYPE;
    }
    if (apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_magic)) != APFS_NX_MAGIC_DISK) {
        host->free(buf, block_size);
        return APFS_ERR_MAGIC;
    }
    if (apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_block_size)) != block_size) {
        host->free(buf, block_size);
        return APFS_ERR_CORRUPT;
    }
    if (apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_incompatible_features)) !=
        APFS_NX_INCOMPAT_VERSION2) {
        host->free(buf, block_size);
        return APFS_ERR_UNSUPPORTED;
    }
    block_count = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_block_count));
    if (block_count < 2 || block_count > UINT64_MAX / block_size) {
        host->free(buf, block_size);
        return APFS_ERR_BOUNDS;
    }
    desc_base = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_base));
    desc_blocks = apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_xp_desc_blocks));
    data_base = apfs_le64(buf + offsetof(struct apfs_nx_superblock, nx_xp_data_base));
    data_blocks = apfs_le32(buf + offsetof(struct apfs_nx_superblock, nx_xp_data_blocks));
    if (desc_blocks == 0 || desc_blocks > NX_MAX_DESC_BLOCKS ||
        !range_ok(desc_base, desc_blocks, block_count)) {
        host->free(buf, block_size);
        return APFS_ERR_CORRUPT;
    }
    if (data_blocks != 0 && !range_ok(data_base, data_blocks, block_count)) {
        host->free(buf, block_size);
        return APFS_ERR_CORRUPT;
    }
    nx->host = host;
    nx->block_size = block_size;
    nx->block_count = block_count;
    nx->checkpoint_paddr = 0;
    nx->checkpoint_count = 0;
    nx->xid = 0;
    nx->omap_oid = 0;
    nx->spaceman_oid = 0;
    nx->max_fs = 0;
    nx->unread = 0;
    nx->sb_paddr = 0;
    nx->xp_desc_base = desc_base;
    nx->xp_desc_blocks = desc_blocks;
    nx->xp_data_base = data_base;
    nx->xp_data_blocks = data_blocks;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++)
        nx->fs_oid[i] = 0;
    objbuf = host->alloc(block_size);
    if (objbuf == NULL) {
        host->free(buf, block_size);
        return APFS_ERR_NOMEM;
    }
    mapbuf = host->alloc(block_size);
    ring = host->alloc((size_t)desc_blocks * sizeof(*ring));
    if (mapbuf == NULL || ring == NULL) {
        if (mapbuf != NULL)
            host->free(mapbuf, block_size);
        if (ring != NULL)
            host->free(ring, (size_t)desc_blocks * sizeof(*ring));
        host->free(objbuf, block_size);
        host->free(buf, block_size);
        return APFS_ERR_NOMEM;
    }
    /* One pass notes the xid of every superblock in the ring, then the newest is tried first. */
    for (i = 0; i < desc_blocks; i++) {
        ring[i] = 0;
        err = read_checked(host, block_size, block_count, desc_base + i, objbuf);
        if (err == APFS_ERR_IO)
            nx->unread = 1;
        if (err != APFS_ERR_OK)
            continue;
        type = apfs_le32(objbuf + 24);
        if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_NX_SUPERBLOCK ||
            (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL ||
            (type & APFS_OBJ_NOHEADER) || apfs_le32(objbuf + 28) != 0 ||
            apfs_le64(objbuf + 8) != APFS_OID_NX_SUPERBLOCK ||
            apfs_le32(objbuf + offsetof(struct apfs_nx_superblock, nx_magic)) !=
                APFS_NX_MAGIC_DISK ||
            apfs_le32(objbuf + offsetof(struct apfs_nx_superblock, nx_block_size)) != block_size)
            continue;
        ring[i] = apfs_le64(objbuf + 16);
        if (before != 0 && ring[i] >= before) {
            ring[i] = 0;
            refused++;
        }
    }
    err = APFS_ERR_CORRUPT;
    for (nx->fallbacks = 0; nx->fallbacks <= NX_MAX_FALLBACKS; nx->fallbacks++) {
        uint32_t best = 0;

        for (i = 1; i < desc_blocks; i++) {
            if (ring[i] > ring[best])
                best = i;
        }
        if (ring[best] == 0)
            break;
        err = read_checked(host, block_size, block_count, desc_base + best, buf);
        if (err == APFS_ERR_OK)
            err = checkpoint_validate(nx, desc_base + best, ring[best], buf, mapbuf, objbuf);
        /* An older checkpoint must not stand in for a sound one that this code cannot read. */
        if (err == APFS_ERR_OK || err == APFS_ERR_UNSUPPORTED || err == APFS_ERR_NOMEM)
            break;
        if (err == APFS_ERR_IO)
            nx->unread = 1;
        ring[best] = 0;
    }
    nx->fallbacks += refused;
    host->free(ring, (size_t)desc_blocks * sizeof(*ring));
    host->free(mapbuf, block_size);
    host->free(objbuf, block_size);
    host->free(buf, block_size);
    if (err != APFS_ERR_OK)
        nx->xid = 0;
    return err;
}

static int checkpoint_find(const struct apfs_nx *nx, uint64_t oid, uint64_t *paddr_out,
                           uint32_t *size_out)
{
    uint8_t *buf;
    uint32_t step;
    size_t base;
    uint64_t ring_index;
    int err;

    if (nx == NULL || nx->host == NULL || paddr_out == NULL || oid == 0)
        return APFS_ERR_INVAL;
    if (nx->checkpoint_paddr == 0 || nx->checkpoint_count == 0 || nx->xp_desc_blocks == 0 ||
        nx->xp_desc_blocks > NX_MAX_DESC_BLOCKS || nx->checkpoint_paddr < nx->xp_desc_base ||
        nx->checkpoint_paddr >= nx->xp_desc_base + nx->xp_desc_blocks)
        return APFS_ERR_INVAL;
    buf = nx->host->alloc(nx->block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    base = offsetof(struct apfs_checkpoint_map_phys, cpm_flags) + 8u;
    err = APFS_ERR_NOTFOUND;
    ring_index = nx->checkpoint_paddr - nx->xp_desc_base;
    for (step = 0; step < nx->xp_desc_blocks; step++) {
        uint64_t mpaddr = nx->xp_desc_base + ((ring_index + step) % nx->xp_desc_blocks);
        uint32_t mtype;
        uint32_t flags;
        uint32_t count;
        uint32_t i;
        int rc;

        rc = read_checked(nx->host, nx->block_size, nx->block_count, mpaddr, buf);
        if (rc != APFS_ERR_OK) {
            err = rc;
            break;
        }
        mtype = apfs_le32(buf + 24);
        if ((mtype & APFS_OBJ_TYPE_MASK) != APFS_TYPE_CHECKPOINT_MAP ||
            (mtype & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_PHYSICAL ||
            (mtype & APFS_OBJ_NOHEADER) || apfs_le64(buf + 8) != mpaddr ||
            apfs_le64(buf + 16) != nx->xid) {
            err = APFS_ERR_TYPE;
            break;
        }
        flags = apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags));
        if ((flags & ~APFS_CHECKPOINT_MAP_LAST) != 0) {
            err = APFS_ERR_CORRUPT;
            break;
        }
        count = apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_count));
        if (count == 0 ||
            (uint64_t)base + (uint64_t)count * sizeof(struct apfs_checkpoint_mapping) >
                nx->block_size) {
            err = APFS_ERR_BOUNDS;
            break;
        }
        for (i = 0; i < count; i++) {
            size_t off = base + (size_t)i * sizeof(struct apfs_checkpoint_mapping);
            if (apfs_le64(buf + off + 24) == oid) {
                uint64_t p = apfs_le64(buf + off + 32);
                uint32_t msize = apfs_le32(buf + off + 8);
                if (p == 0 || msize == 0 || msize % nx->block_size != 0 ||
                    p > UINT64_MAX / nx->block_size ||
                    !range_ok(p, msize / nx->block_size, nx->block_count)) {
                    err = APFS_ERR_BOUNDS;
                    break;
                }
                *paddr_out = p;
                *size_out = msize;
                err = APFS_ERR_OK;
                break;
            }
        }
        if (err != APFS_ERR_NOTFOUND)
            break;
        if ((flags & APFS_CHECKPOINT_MAP_LAST) != 0)
            break;
    }
    nx->host->free(buf, nx->block_size);
    return err;
}

int apfs_nx_checkpoint_lookup(const struct apfs_nx *nx, uint64_t oid, uint64_t *paddr_out)
{
    uint32_t size;
    int rc;

    rc = checkpoint_find(nx, oid, paddr_out, &size);
    if (rc == APFS_ERR_OK && size != nx->block_size)
        return APFS_ERR_BOUNDS;
    return rc;
}

int apfs_nx_checkpoint_lookup_size(const struct apfs_nx *nx, uint64_t oid, uint64_t *paddr_out,
                                   uint32_t *size_out)
{
    if (size_out == NULL)
        return APFS_ERR_INVAL;
    return checkpoint_find(nx, oid, paddr_out, size_out);
}

int apfs_nx_free_blocks(const struct apfs_nx *nx, uint64_t *out)
{
    uint8_t *buf;
    uint64_t paddr;
    uint64_t free_blocks;
    uint32_t type;
    uint32_t size;
    int rc;

    if (nx == NULL || nx->host == NULL || out == NULL)
        return APFS_ERR_INVAL;
    rc = checkpoint_find(nx, nx->spaceman_oid, &paddr, &size);
    if (rc != APFS_ERR_OK)
        return rc;
    if (size > NX_MAX_SPACEMAN_BYTES)
        return APFS_ERR_BOUNDS;
    buf = nx->host->alloc(size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = nx->host->read_blocks(nx->host->dev, paddr, size / nx->block_size, buf);
    rc = rc != 0 ? APFS_ERR_IO : apfs_obj_verify(buf, size);
    if (rc == APFS_ERR_OK) {
        type = apfs_le32(buf + 24);
        free_blocks = apfs_le64(buf + APFS_SPACEMAN_MAIN_FREE);
        if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_SPACEMAN ||
            (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL ||
            apfs_le64(buf + 8) != nx->spaceman_oid)
            rc = APFS_ERR_TYPE;
        else if (free_blocks > nx->block_count)
            rc = APFS_ERR_CORRUPT;
        else
            *out = free_blocks;
    }
    nx->host->free(buf, size);
    return rc;
}
