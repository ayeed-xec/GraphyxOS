/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * damage <image> <what> <new image>: copies an APFS image and spoils one thing in the copy.
 * Without arguments: lists what it can spoil, and what our fsck_apfs exits with after it. It can
 * also spoil `field-pool-offset`, and `long-keys` in an image with blocks of 16384 bytes.
 *
 * Damage to an object breaks its checksum, as a bad disk does. Damage to a field gives the object
 * a new checksum, as a mistake in a file system does: only a check of what the field means can
 * find that.
 */

#include <apfs/apfs.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK 4096u
#define NX(field) offsetof(struct apfs_nx_superblock, field)
#define FS(field) offsetof(struct apfs_apfs_superblock, field)

static int image;
static uint64_t blocks;
static struct apfs_host host;
static struct apfs_nx nx;
static struct apfs_volume volume;
static uint64_t volume_block;

static void need(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "damage: %s\n", what);
        exit(2);
    }
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const size_t n = (size_t)count * BLOCK;

    (void)dev;
    return paddr < blocks && pread(image, buf, n, (off_t)(paddr * BLOCK)) == (ssize_t)n ? 0 : -1;
}

static void *host_alloc(size_t n)
{
    return malloc(n);
}

static void host_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void get(uint64_t paddr, uint8_t *b)
{
    need(host_read(NULL, paddr, 1, b) == 0, "a block cannot be read");
}

static void put(uint64_t paddr, const uint8_t *b)
{
    need(pwrite(image, b, BLOCK, (off_t)(paddr * BLOCK)) == (ssize_t)BLOCK, "cannot write");
}

static void put_sealed(uint64_t paddr, uint8_t *b)
{
    apfs_put_le64(b, apfs_fletcher64(b, BLOCK));
    put(paddr, b);
}

static void flip(uint64_t paddr)
{
    uint8_t b[BLOCK];

    get(paddr, b);
    b[1000] ^= 0x10;
    put(paddr, b);
}

static void clear(uint64_t paddr)
{
    static const uint8_t zero[BLOCK];

    put(paddr, zero);
}

/* The superblock of the checkpoint that is `back` before the newest one. */
static uint64_t superblock(uint32_t back)
{
    uint8_t b[BLOCK];

    for (uint32_t i = 0; i < nx.xp_desc_blocks; i++) {
        get(nx.xp_desc_base + i, b);
        if (apfs_obj_verify(b, BLOCK) == APFS_ERR_OK &&
            (apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK) == APFS_TYPE_NX_SUPERBLOCK &&
            apfs_le64(b + 16) + back == nx.xid)
            return nx.xp_desc_base + i;
    }
    need(0, "that checkpoint is not in the ring");
    return 0;
}

static uint64_t map_of(uint64_t sb)
{
    uint8_t b[BLOCK];

    get(sb, b);
    return nx.xp_desc_base + apfs_le32(b + NX(nx_xp_desc_index));
}

static void everything_in_the_ring(uint32_t type)
{
    uint8_t b[BLOCK];

    for (uint32_t i = 0; i < nx.xp_desc_blocks; i++) {
        get(nx.xp_desc_base + i, b);
        if ((apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK) == type)
            flip(nx.xp_desc_base + i);
    }
}

static uint64_t checkpoint_object(uint64_t oid)
{
    uint64_t paddr;

    need(apfs_nx_checkpoint_lookup(&nx, oid, &paddr) == APFS_ERR_OK, "no such object");
    return paddr;
}

static uint64_t field(uint64_t paddr, size_t at)
{
    uint8_t b[BLOCK];

    get(paddr, b);
    return apfs_le64(b + at);
}

static void add(uint64_t paddr, size_t at, size_t size, uint32_t n)
{
    uint8_t b[BLOCK];

    get(paddr, b);
    if (size == 8)
        apfs_put_le64(b + at, apfs_le64(b + at) + n);
    else if (size == 4)
        apfs_put_le32(b + at, apfs_le32(b + at) + n);
    else
        apfs_put_le16(b + at, (uint16_t)(apfs_le16(b + at) + n));
    put_sealed(paddr, b);
}

/* ---- records ---- */

struct mapped {
    uint64_t paddr[4096];
    size_t n;
};

static int note_mapping(const struct apfs_btree_entry *e, void *arg)
{
    struct mapped *m = arg;

    need(m->n < sizeof(m->paddr) / sizeof(m->paddr[0]), "too many nodes");
    m->paddr[m->n++] = apfs_le64(e->val + 8);
    return APFS_ERR_OK;
}

/* Adds to a field of the last record of a type of an object that the user made, in the key or in
   the value. at is an offset from its start. */
static void add_to_record(uint32_t type, int in_key, size_t at, size_t size, uint32_t n)
{
    static struct mapped m;
    uint8_t b[BLOCK];

    need(apfs_btree_walk(&volume.omap.tree, note_mapping, &m) == APFS_ERR_OK, "the object map");
    for (size_t i = 0; i < m.n; i++) {
        uint32_t count;
        uint32_t toc;
        uint32_t keys;
        uint32_t end;

        get(m.paddr[i], b);
        if (apfs_le16(b + 34) != 0)
            continue;
        count = apfs_le32(b + 36);
        toc = 56u + apfs_le16(b + 40);
        keys = toc + apfs_le16(b + 42);
        end = BLOCK - ((apfs_le16(b + 32) & APFS_BTNODE_ROOT) != 0 ? 40u : 0u);
        for (uint32_t k = count; k-- > 0;) {
            const uint8_t *e = b + toc + 8u * k;
            const uint32_t key = keys + apfs_le16(e);
            const uint32_t val = end - apfs_le16(e + 4);
            const uint64_t head = apfs_le64(b + key);

            if (apfs_jkey_type(head) != type || (apfs_jkey_id(head) < 16 && type != APFS_DIR_REC))
                continue;
            add(m.paddr[i], (in_key ? key : val) + at, size, n);
            return;
        }
    }
    need(0, "no such record");
}

static uint64_t extents(void)
{
    return field(volume_block, FS(apfs_extentref_tree_oid));
}

/* The value of the first record of the extent-reference tree. */
static size_t extent_value(void)
{
    uint8_t b[BLOCK];
    uint32_t toc;

    get(extents(), b);
    need(apfs_le16(b + 34) == 0 && apfs_le32(b + 36) != 0, "no extent in the root");
    toc = 56u + apfs_le16(b + 40);
    return BLOCK - 40u - apfs_le16(b + toc + 4);
}

/* ---- what can be spoiled ---- */

static uint64_t spaceman(void)
{
    return checkpoint_object(nx.spaceman_oid);
}

static uint64_t cib(void)
{
    const uint64_t sm = spaceman();
    uint8_t b[BLOCK];

    get(sm, b);
    return apfs_le64(b + apfs_le32(b + 80));
}

/* The bitmap of the first chunk of CIBs has the blocks in use from the start of the container. */
static void change_bitmap(int set)
{
    const uint64_t at = field(cib(), 40 + 24);
    uint8_t b[BLOCK];

    get(at, b);
    if (set) {
        for (uint32_t i = 0; i < BLOCK; i++) {
            if (b[i] != 0xff) {
                b[i] = (uint8_t)(b[i] | (b[i] + 1));
                put(at, b);
                return;
            }
        }
    }
    b[0] &= 0xfe;
    put(at, b);
}

static void d_none(void) {}
static void d_superblock(void)
{
    flip(superblock(0));
}
static void d_superblock_zero(void)
{
    clear(superblock(0));
}
static void d_superblock_magic(void)
{
    add(superblock(0), NX(nx_magic), 4, 1);
}
static void d_superblock_two(void)
{
    const uint64_t a = superblock(0);
    const uint64_t b = superblock(1);

    flip(a);
    flip(b);
}
static void d_superblock_three(void)
{
    const uint64_t c = superblock(2);

    d_superblock_two();
    flip(c);
}
static void d_superblocks(void)
{
    everything_in_the_ring(APFS_TYPE_NX_SUPERBLOCK);
}
static void d_map(void)
{
    flip(map_of(superblock(0)));
}
static void d_map_zero(void)
{
    clear(map_of(superblock(0)));
}
static void d_map_last(void)
{
    add(map_of(superblock(0)), 32, 4, UINT32_MAX);
}
static void d_map_xid(void)
{
    add(map_of(superblock(0)), 16, 8, 1);
}
static void d_maps(void)
{
    everything_in_the_ring(APFS_TYPE_CHECKPOINT_MAP);
}
static void d_superblock_and_map(void)
{
    const uint64_t older = map_of(superblock(1));

    flip(superblock(0));
    flip(older);
}
static void d_spaceman(void)
{
    flip(spaceman());
}
static void d_reaper(void)
{
    flip(checkpoint_object(APFS_OID_REAPER));
}
static void d_pool_queue(void)
{
    flip(checkpoint_object(field(spaceman(), 208)));
}
static void d_main_queue(void)
{
    flip(checkpoint_object(field(spaceman(), 248)));
}
static void d_omap(void)
{
    flip(nx.omap_oid);
}
static void d_omap_tree(void)
{
    flip(field(nx.omap_oid, 48));
}
static void d_volume(void)
{
    flip(volume_block);
}
static void d_volume_omap(void)
{
    flip(volume.omap_oid);
}
static void d_volume_omap_tree(void)
{
    flip(volume.omap.tree.root_paddr);
}
static void d_files(void)
{
    flip(volume.tree.root_paddr);
}
static void d_extents(void)
{
    flip(extents());
}
static void d_snapshots(void)
{
    flip(field(volume_block, FS(apfs_snap_meta_tree_oid)));
}
static void d_cib(void)
{
    flip(cib());
}
static void d_bitmap_set(void)
{
    change_bitmap(1);
}
static void d_bitmap_clear(void)
{
    change_bitmap(0);
}
static void d_block0(void)
{
    flip(0);
}
static void d_block0_zero(void)
{
    clear(0);
}

static void f_free_count(void)
{
    add(spaceman(), 72, 8, 1);
}
static void f_chunk_free(void)
{
    add(cib(), 40 + 20, 4, 1);
}
static void f_queue_count(void)
{
    add(spaceman(), 240, 8, 1);
}
static void f_next_id(void)
{
    uint8_t b[BLOCK];

    get(volume_block, b);
    apfs_put_le64(b + FS(apfs_next_obj_id), 17);
    put_sealed(volume_block, b);
}
static void f_files(void)
{
    add(volume_block, FS(apfs_num_files), 8, 1);
}
static void f_directories(void)
{
    add(volume_block, FS(apfs_num_directories), 8, 1);
}
static void f_volume_blocks(void)
{
    add(volume_block, FS(apfs_fs_alloc_count), 8, 1);
}
/* The table 8 bytes shorter, with the keys behind it and all else in order. */
static void f_table_length(void)
{
    const uint64_t at = volume.omap.tree.root_paddr;
    uint8_t b[BLOCK];
    uint32_t keys;

    get(at, b);
    keys = 56u + apfs_le16(b + 42);
    memmove(b + keys - 8u, b + keys, apfs_le16(b + 44));
    apfs_put_le16(b + 42, (uint16_t)(apfs_le16(b + 42) - 8u));
    apfs_put_le16(b + 46, (uint16_t)(apfs_le16(b + 46) + 8u));
    put_sealed(at, b);
}
static void f_key_count(void)
{
    add(volume.tree.root_paddr, BLOCK - 16, 8, 1);
}
static void f_node_count(void)
{
    add(volume.tree.root_paddr, BLOCK - 8, 8, 1);
}
static void f_link_count(void)
{
    add_to_record(APFS_INODE, 0, offsetof(struct apfs_inode_val, nchildren), 4, 1);
}
static void f_mode(void)
{
    add_to_record(APFS_INODE, 0, offsetof(struct apfs_inode_val, mode), 2, 0x7000);
}
static void f_parent(void)
{
    add_to_record(APFS_INODE, 0, offsetof(struct apfs_inode_val, parent_id), 8, 1000);
}
static void f_entry_target(void)
{
    add_to_record(APFS_DIR_REC, 0, 0, 8, 1000);
}
static void f_entry_type(void)
{
    add_to_record(APFS_DIR_REC, 0, 16, 2, 1);
}
static void f_entry_hash(void)
{
    add_to_record(APFS_DIR_REC, 1, 8, 4, 1u << 10);
}
static void f_extent_length(void)
{
    add_to_record(APFS_FILE_EXTENT, 0, 0, 8, BLOCK);
}
static void f_extent_odd(void)
{
    add_to_record(APFS_FILE_EXTENT, 0, 0, 8, 1);
}
static void f_extent_address(void)
{
    add_to_record(APFS_FILE_EXTENT, 0, 8, 8, 1);
}
static void f_extent_offset(void)
{
    add_to_record(APFS_FILE_EXTENT, 1, 8, 8, BLOCK);
}
static void f_stream_count(void)
{
    add_to_record(APFS_DSTREAM_ID, 0, 0, 4, 1);
}
static void f_reference_count(void)
{
    add(extents(), extent_value() + 16, 4, 1);
}
static void f_reference_length(void)
{
    add(extents(), extent_value(), 8, 1);
}
static void f_reference_owner(void)
{
    add(extents(), extent_value() + 8, 8, 1000);
}

/* An offset of a table in the space manager that wraps when the length of the table is added. */
static void f_pool_offset(void)
{
    uint8_t b[BLOCK];

    get(spaceman(), b);
    apfs_put_le32(b + 328, 0xfffffffeu);
    put_sealed(spaceman(), b);
}

/*
 * A key that is longer than any key is, in an image with blocks of LONG bytes: the newest root of
 * a file-system tree that is one leaf becomes a leaf with two such keys, which differ at their end.
 */
#define LONG 16384u
#define LONG_KEY 6000u
static void long_keys(void)
{
    static uint8_t b[LONG];
    static uint8_t node[LONG];
    uint64_t at = 0;
    uint64_t newest = 0;
    uint8_t head[8];
    const uint32_t keys = 56u + 16u; /* the table of contents has two entries of 8 bytes */
    const uint32_t end = LONG - 40u; /* the tree's information is behind the values */

    for (uint64_t i = 1; i < blocks * BLOCK / LONG; i++) {
        need(pread(image, b, LONG, (off_t)(i * LONG)) == (ssize_t)LONG, "cannot read");
        if (apfs_le64(b) == apfs_fletcher64(b, LONG) &&
            (apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK) == APFS_TYPE_BTREE &&
            apfs_le32(b + 28) == APFS_TYPE_FSTREE && apfs_le16(b + 32) == 3 &&
            apfs_le32(b + 36) != 0 && apfs_le64(b + 16) >= newest) {
            newest = apfs_le64(b + 16);
            at = i;
            memcpy(node, b, LONG);
        }
    }
    need(at != 0, "no file-system tree of one leaf");
    memcpy(head, node + 56 + apfs_le16(node + 42) + apfs_le16(node + 56), 8);
    memset(node + 56, 0, end - 56u);
    apfs_put_le32(node + 36, 2);
    apfs_put_le16(node + 40, 0);
    apfs_put_le16(node + 42, 16);
    apfs_put_le16(node + 44, 2u * LONG_KEY);
    apfs_put_le16(node + 46, (uint16_t)(end - keys - 2u * LONG_KEY - 16u));
    apfs_put_le16(node + 48, 0xffff);
    apfs_put_le16(node + 52, 0xffff);
    for (uint32_t i = 0; i < 2; i++) {
        uint8_t *entry = node + 56 + 8u * i;

        apfs_put_le16(entry, (uint16_t)(i * LONG_KEY));
        apfs_put_le16(entry + 2, LONG_KEY);
        apfs_put_le16(entry + 4, (uint16_t)(8u * (i + 1u)));
        apfs_put_le16(entry + 6, 8);
        memcpy(node + keys + i * LONG_KEY, head, 8);
        node[keys + i * LONG_KEY + LONG_KEY - 1u] = (uint8_t)i;
    }
    apfs_put_le64(node, apfs_fletcher64(node, LONG));
    need(pwrite(image, node, LONG, (off_t)(at * LONG)) == (ssize_t)LONG, "cannot write");
}

/* After each: what our fsck_apfs exits with. */
static const struct {
    const char *name;
    int code;
    void (*spoil)(void);
} list[] = {
    {"none", 0, d_none},
    {"superblock", 0, d_superblock},
    {"superblock-zero", 0, d_superblock_zero},
    {"superblock-magic", 0, d_superblock_magic},
    {"superblock-two", 0, d_superblock_two},
    {"superblock-three", 8, d_superblock_three},
    {"superblock-and-map", 0, d_superblock_and_map},
    {"superblocks", 8, d_superblocks},
    {"map", 0, d_map},
    {"map-zero", 0, d_map_zero},
    {"map-last", 0, d_map_last},
    {"map-xid", 0, d_map_xid},
    {"maps", 8, d_maps},
    {"spaceman", 0, d_spaceman},
    {"reaper", 0, d_reaper},
    {"pool-queue", 8, d_pool_queue},
    {"main-queue", 8, d_main_queue},
    {"omap", 0, d_omap},
    {"omap-tree", 0, d_omap_tree},
    {"volume", 0, d_volume},
    {"volume-omap", 8, d_volume_omap},
    {"volume-omap-tree", 8, d_volume_omap_tree},
    {"files", 8, d_files},
    {"extents", 8, d_extents},
    {"snapshots", 8, d_snapshots},
    {"cib", 8, d_cib},
    {"bitmap-set", 8, d_bitmap_set},
    {"bitmap-clear", 8, d_bitmap_clear},
    {"block0", 8, d_block0},
    {"block0-zero", 8, d_block0_zero},
    {"field-free-count", 8, f_free_count},
    {"field-chunk-free", 8, f_chunk_free},
    {"field-queue-count", 0, f_queue_count},
    {"field-next-id", 8, f_next_id},
    {"field-files", 0, f_files},
    {"field-directories", 0, f_directories},
    {"field-volume-blocks", 0, f_volume_blocks},
    {"field-table-length", 8, f_table_length},
    {"field-key-count", 8, f_key_count},
    {"field-node-count", 8, f_node_count},
    {"field-link-count", 8, f_link_count},
    {"field-mode", 8, f_mode},
    {"field-parent", 8, f_parent},
    {"field-entry-target", 8, f_entry_target},
    {"field-entry-type", 8, f_entry_type},
    {"field-entry-hash", 0, f_entry_hash},
    {"field-extent-length", 8, f_extent_length},
    {"field-extent-odd", 8, f_extent_odd},
    {"field-extent-address", 8, f_extent_address},
    {"field-extent-offset", 8, f_extent_offset},
    {"field-stream-count", 0, f_stream_count},
    {"field-reference-count", 0, f_reference_count},
    {"field-reference-length", 8, f_reference_length},
    {"field-reference-owner", 0, f_reference_owner},
};

/* Blocks of zeros become holes. */
static void copy_image(const char *from, const char *to)
{
    static const uint8_t zero[BLOCK];
    static uint8_t b[BLOCK];
    const int in = open(from, O_RDONLY);
    struct stat st;

    need(in >= 0 && fstat(in, &st) == 0, "cannot open the image");
    image = open(to, O_RDWR | O_CREAT | O_EXCL, 0644);
    need(image >= 0 && ftruncate(image, st.st_size) == 0, "cannot make the new image");
    blocks = (uint64_t)st.st_size / BLOCK;
    for (uint64_t i = 0; i < blocks; i++) {
        need(pread(in, b, BLOCK, (off_t)(i * BLOCK)) == (ssize_t)BLOCK, "cannot read the image");
        if (memcmp(b, zero, BLOCK) != 0)
            put(i, b);
    }
    close(in);
}

int main(int argc, char **argv)
{
    struct apfs_omap map;
    struct apfs_omap_val val;

    if (argc == 1) {
        for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++)
            printf("%s %d\n", list[i].name, list[i].code);
        return 0;
    }
    need(argc == 4, "usage: damage [<image> <what> <new image>]");
    copy_image(argv[1], argv[3]);
    /* These two are not in the list: nobody knows what Apple's tool makes of them. */
    if (strcmp(argv[2], "long-keys") == 0) {
        long_keys();
        return close(image) == 0 ? 0 : 2;
    }
    host.block_size = BLOCK;
    host.read_blocks = host_read;
    host.alloc = host_alloc;
    host.free = host_free;
    need(apfs_nx_open(&host, &nx) == APFS_ERR_OK, "no container");
    need(apfs_omap_open(&host, BLOCK, nx.block_count, nx.omap_oid, &map) == APFS_ERR_OK,
         "no object map");
    need(apfs_omap_lookup(&map, nx.fs_oid[0], nx.xid, &val) == APFS_ERR_OK, "no volume");
    volume_block = val.ov_paddr;
    need(apfs_volume_open(&host, &nx, nx.fs_oid[0], &volume) == APFS_ERR_OK, "no volume");
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        if (strcmp(argv[2], list[i].name) == 0) {
            list[i].spoil();
            apfs_volume_close(&volume);
            return close(image) == 0 ? 0 : 2;
        }
    }
    if (strcmp(argv[2], "field-pool-offset") == 0) {
        f_pool_offset();
        apfs_volume_close(&volume);
        return close(image) == 0 ? 0 : 2;
    }
    need(0, "nothing of that name");
    return 2;
}
