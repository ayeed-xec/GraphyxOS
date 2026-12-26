/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_DISK_H
#define APFS_DISK_H

#include <apfs/types.h>

#define APFS_OBJ_HDR_SIZE 32
#define APFS_MAX_CKSUM_SIZE 8

#define APFS_BTREE_UINT64_KEYS 0x1u
#define APFS_BTREE_SEQUENTIAL_INSERT 0x2u
#define APFS_BTREE_ALLOW_GHOSTS 0x4u
#define APFS_BTREE_EPHEMERAL 0x8u
#define APFS_BTREE_PHYSICAL 0x10u
#define APFS_BTREE_NONPERSISTENT 0x20u
#define APFS_BTREE_KV_NONALIGNED 0x40u
#define APFS_BTREE_HASHED 0x80u
#define APFS_BTREE_NOHEADER 0x100u

#define APFS_BTNODE_ROOT 0x1u
#define APFS_BTNODE_LEAF 0x2u
#define APFS_BTNODE_FIXED_KV_SIZE 0x4u
#define APFS_BTNODE_HASHED 0x8u
#define APFS_BTNODE_NOHEADER 0x10u

#define APFS_BTOFF_INVALID 0xffffu
#define APFS_BTREE_TOC_ENTRY_INCREMENT 8
#define APFS_BTREE_NODE_HASH_SIZE_MAX 64

#define APFS_OMAP_MANUALLY_MANAGED 0x1u
#define APFS_OMAP_VAL_DELETED 0x1u
#define APFS_OMAP_VAL_SAVED 0x2u
#define APFS_OMAP_VAL_ENCRYPTED 0x4u
#define APFS_OMAP_VAL_NOHEADER 0x8u
#define APFS_OMAP_VAL_CRYPTO_GENERATION 0x10u
#define APFS_OMAP_VAL_VALID_MASK 0x1fu

#define APFS_CHECKPOINT_MAP_LAST 0x1u

#define APFS_NX_MAX_FILE_SYSTEMS 100
#define APFS_MODIFIED_NAMELEN 32
#define APFS_NX_RESERVED_COUNT 1024

#define APFS_JKEY_TYPE_MASK 0xffffffff00000000ull
#define APFS_JKEY_ID_MASK 0x0fffffffffffffffull
#define APFS_JKEY_OBJ_ID(x) ((uint64_t)((x) & APFS_JKEY_ID_MASK))
#define APFS_JKEY_TYPE(x) ((uint32_t)(((x) >> 60) & 0xffu))
#define APFS_JKEY_TYPE_SHIFT 60

#define APFS_SNAP_METADATA 1u
#define APFS_EXTENT 2u
#define APFS_INODE 3u
#define APFS_XATTR 4u
#define APFS_SIBLING_LINK 5u
#define APFS_DSTREAM_ID 6u
#define APFS_CRYPTO_STATE 7u
#define APFS_FILE_EXTENT 8u
#define APFS_DIR_REC 9u
#define APFS_DIR_STATS 10u
#define APFS_SNAP_NAME 11u
#define APFS_SIBLING_MAP 12u
#define APFS_FILE_INFO 13u
#define APFS_TYPE_MAX_VALID 13u

#define APFS_DREC_LEN_MASK 0x3ffu
#define APFS_DREC_HASH_MASK 0xfffffc00u
#define APFS_DREC_HASH_SHIFT 10

struct apfs_obj_phys {
    uint64_t o_cksum;
    uint64_t o_oid;
    uint64_t o_xid;
    uint32_t o_type;
    uint32_t o_subtype;
} __attribute__((packed));

struct apfs_prange {
    uint64_t start_block;
    uint64_t block_count;
} __attribute__((packed));

struct apfs_nx_superblock {
    struct apfs_obj_phys nx_o;
    uint32_t nx_magic;
    uint32_t nx_block_size;
    uint64_t nx_block_count;
    uint64_t nx_features;
    uint64_t nx_readonly_compatible_features;
    uint64_t nx_incompatible_features;
    unsigned char nx_uuid[16];
    uint64_t nx_next_oid;
    uint64_t nx_next_xid;
    uint32_t nx_xp_desc_blocks;
    uint32_t nx_xp_data_blocks;
    uint64_t nx_xp_desc_base;
    uint64_t nx_xp_data_base;
    uint32_t nx_xp_desc_next;
    uint32_t nx_xp_data_next;
    uint32_t nx_xp_desc_index;
    uint32_t nx_xp_desc_len;
    uint32_t nx_xp_data_index;
    uint32_t nx_xp_data_len;
    uint64_t nx_spaceman_oid;
    uint64_t nx_omap_oid;
    uint64_t nx_reaper_oid;
    uint32_t nx_test_type;
    uint32_t nx_max_file_systems;
    uint64_t nx_fs_oid[APFS_NX_MAX_FILE_SYSTEMS];
    uint64_t nx_counters[32];
    struct apfs_prange nx_blocked_out_prange;
    uint64_t nx_evict_mapping_tree_oid;
    uint64_t nx_flags;
    uint64_t nx_efi_jumpstart;
    unsigned char nx_fusion_uuid[16];
    struct apfs_prange nx_keylocker;
    uint64_t nx_ephemeral_info[4];
    uint64_t nx_test_oid;
    uint64_t nx_fusion_mt_oid;
    uint64_t nx_fusion_wbc_oid;
    struct apfs_prange nx_fusion_wbc;
    uint64_t nx_newest_mounted_version;
    struct apfs_prange nx_mkb_locker;
} __attribute__((packed));

/* spaceman_phys_t: sm_dev[SD_MAIN].sm_free_count */
#define APFS_SPACEMAN_MAIN_FREE 72u

struct apfs_checkpoint_map_phys {
    struct apfs_obj_phys cpm_o;
    uint32_t cpm_flags;
    uint32_t cpm_count;
} __attribute__((packed));

struct apfs_checkpoint_mapping {
    uint32_t cpm_type;
    uint32_t cpm_subtype;
    uint32_t cpm_size;
    uint32_t cpm_pad;
    uint64_t cpm_fs_oid;
    uint64_t cpm_oid;
    uint64_t cpm_paddr;
} __attribute__((packed));

struct apfs_omap_phys {
    struct apfs_obj_phys om_o;
    uint32_t om_flags;
    uint32_t om_snap_count;
    uint32_t om_tree_type;
    uint32_t om_snapshot_tree_type;
    uint64_t om_tree_oid;
    uint64_t om_snapshot_tree_oid;
    uint64_t om_most_recent_snap;
    uint64_t om_pending_revert_min;
    uint64_t om_pending_revert_max;
} __attribute__((packed));

struct apfs_omap_key {
    uint64_t ok_oid;
    uint64_t ok_xid;
} __attribute__((packed));

struct apfs_omap_val {
    uint32_t ov_flags;
    uint32_t ov_size;
    uint64_t ov_paddr;
} __attribute__((packed));

struct apfs_nloc {
    uint16_t off;
    uint16_t len;
} __attribute__((packed));

struct apfs_kvloc {
    struct apfs_nloc k;
    struct apfs_nloc v;
} __attribute__((packed));

struct apfs_kvoff {
    uint16_t k;
    uint16_t v;
} __attribute__((packed));

struct apfs_btree_info {
    uint32_t bt_flags;
    uint32_t bt_node_size;
    uint32_t bt_key_size;
    uint32_t bt_val_size;
    uint32_t bt_longest_key;
    uint32_t bt_longest_val;
    uint64_t bt_key_count;
    uint64_t bt_node_count;
} __attribute__((packed));

struct apfs_btree_node {
    struct apfs_obj_phys btn_o;
    uint16_t btn_flags;
    uint16_t btn_level;
    uint32_t btn_nkeys;
    struct apfs_nloc btn_table_space;
    struct apfs_nloc btn_free_space;
    struct apfs_nloc btn_key_free_list;
    struct apfs_nloc btn_val_free_list;
} __attribute__((packed));

struct apfs_btn_index_node_val {
    uint64_t binv_child_oid;
    unsigned char binv_child_hash[APFS_BTREE_NODE_HASH_SIZE_MAX];
} __attribute__((packed));

struct apfs_apfs_superblock {
    struct apfs_obj_phys apfs_o;
    uint32_t apfs_magic;
    uint32_t apfs_fs_index;
    uint64_t apfs_features;
    uint64_t apfs_readonly_compatible_features;
    uint64_t apfs_incompatible_features;
    uint64_t apfs_unmount_time;
    uint64_t apfs_fs_reserve_block_count;
    uint64_t apfs_fs_quota_block_count;
    uint64_t apfs_fs_alloc_count;
    unsigned char apfs_meta_crypto[20];
    uint32_t apfs_root_tree_type;
    uint32_t apfs_extentref_tree_type;
    uint32_t apfs_snap_meta_tree_type;
    uint64_t apfs_omap_oid;
    uint64_t apfs_root_tree_oid;
    uint64_t apfs_extentref_tree_oid;
    uint64_t apfs_snap_meta_tree_oid;
    uint64_t apfs_revert_to_xid;
    uint64_t apfs_revert_to_sblock_oid;
    uint64_t apfs_next_obj_id;
    uint64_t apfs_num_files;
    uint64_t apfs_num_directories;
    uint64_t apfs_num_symlinks;
    uint64_t apfs_num_other_fsobjects;
    uint64_t apfs_num_snapshots;
    uint64_t apfs_total_blocks_alloced;
    uint64_t apfs_total_blocks_freed;
    unsigned char apfs_vol_uuid[16];
    uint64_t apfs_last_mod_time;
    uint64_t apfs_fs_flags;
    unsigned char apfs_formatted_by[48];
    unsigned char apfs_modified_by[384];
    unsigned char apfs_volname[256];
    uint32_t apfs_next_doc_id;
    uint16_t apfs_role;
    uint16_t reserved;
    uint64_t apfs_root_to_xid;
    uint64_t apfs_er_state_oid;
    uint64_t apfs_cloneinfo_id_epoch;
    uint64_t apfs_cloneinfo_xid;
    uint64_t apfs_snap_meta_ext_oid;
    unsigned char apfs_volume_group_id[16];
    uint64_t apfs_integrity_meta_oid;
    uint64_t apfs_fext_tree_oid;
    uint32_t apfs_fext_tree_type;
    uint32_t reserved_type;
    uint64_t reserved_oid;
} __attribute__((packed));

struct apfs_drec_val {
    uint64_t file_id;
    uint64_t date_added;
    uint16_t flags;
} __attribute__((packed));

struct apfs_inode_val {
    uint64_t parent_id;
    uint64_t private_id;
    uint64_t create_time;
    uint64_t mod_time;
    uint64_t change_time;
    uint64_t access_time;
    uint64_t internal_flags;
    uint32_t nchildren;
    uint32_t default_protection_class;
    uint32_t write_generation_counter;
    uint32_t bsd_flags;
    uint32_t owner;
    uint32_t group;
    uint16_t mode;
    uint16_t pad1;
    uint64_t uncompressed_size;
} __attribute__((packed));

struct apfs_file_extent_val {
    uint64_t len_and_flags;
    uint64_t phys_block_num;
    uint64_t crypto_id;
} __attribute__((packed));

uint64_t apfs_fletcher64(const void *data, size_t len);
int apfs_obj_verify(const void *obj, size_t len);
int apfs_obj_type_check(const void *obj, size_t len, uint32_t want_type, uint32_t want_storage,
                        int check_subtype, uint32_t want_subtype);
uint64_t apfs_jkey_type(uint64_t hdr);
uint64_t apfs_jkey_id(uint64_t hdr);

#endif
