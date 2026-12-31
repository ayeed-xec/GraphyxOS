/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_FORMAT_H
#define APFS_FORMAT_H

#include <apfs/host.h>
#include <apfs/txn.h>

/* Making containers and volumes. */

#define APFS_VOLUME_NAME_BYTES 256u /* with the NUL */

/* Where a new container keeps its checkpoints, as newfs_apfs lays them out (probes 1 and B.7). */
struct apfs_container_layout {
    uint32_t desc_blocks; /* from block 1 on */
    uint32_t data_blocks; /* right behind them */
    uint32_t max_volumes;
    uint32_t volume_nodes; /* blocks that each of a volume's structures may take in a checkpoint */
};

int apfs_container_layout(uint32_t block_size, uint64_t blocks, struct apfs_container_layout *out);

struct apfs_container_options {
    uint32_t block_size;
    uint64_t blocks;
    uint8_t uuid[16];
};

/*
 * Makes an empty container, checkpoint 1, and opens it. Whatever the device held is gone from the
 * first write on: block 0 is cleared first, and stays clear until apfs_writer_write_block0, so that
 * a container that was not finished is not taken for one. Content that nothing refers to is not
 * cleared.
 */
int apfs_container_create(struct apfs_host *host, const struct apfs_container_options *options,
                          struct apfs_writer **out);

/* Brings block 0, which says where the checkpoints are, to the newest one. No transaction may be
 * open. */
int apfs_writer_write_block0(struct apfs_writer *w);

struct apfs_volume_options {
    const char *name;         /* UTF-8, with the NUL at most APFS_VOLUME_NAME_BYTES */
    const char *formatted_by; /* what makes the volume, at most 31 bytes are kept */
    uint8_t uuid[16];
    int case_sensitive;
    uint16_t role;
    uint64_t quota;   /* blocks, 0 for none */
    uint64_t reserve; /* blocks that the other volumes cannot have */
    uint32_t owner;   /* of the root directory */
    uint32_t group;
    uint16_t mode; /* of the root directory: permissions only */
    uint64_t time; /* nanoseconds since 1970 */
};

/*
 * Adds an empty volume to the container. *index is its place in the container, from 0. A container
 * that has no place left gives APFS_ERR_OVERFLOW, one without the room, or whose free blocks do not
 * cover the reserve, APFS_ERR_NOSPACE. After an error the transaction has to be aborted.
 */
int apfs_volume_create(struct apfs_txn *t, const struct apfs_volume_options *options,
                       uint32_t *index);

#endif
