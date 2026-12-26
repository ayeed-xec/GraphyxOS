/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * check <image> <directory>: the image is a sound container, and its volume holds the directory.
 *
 * The first half reads the structures itself: every block has one owner, the space manager calls
 * exactly those blocks used, and each tree's counts are its contents'. The second half goes
 * through libapfs, as the kernel does.
 */

#include <apfs/apfs.h>
#include <apfs/disk.h>
#include <apfs/fs.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK 4096u

static const unsigned char *image;
static uint64_t blocks;
static unsigned char *owned;
static unsigned long passed;
static unsigned long failed;

#define CHECK(ok, ...)                                                                             \
    do {                                                                                           \
        if (ok) {                                                                                  \
            passed++;                                                                              \
        }                                                                                          \
        else if (++failed <= 20) {                                                                 \
            printf("FAIL %d: %s: ", __LINE__, #ok);                                                \
            printf(__VA_ARGS__);                                                                   \
            putchar('\n');                                                                         \
        }                                                                                          \
    } while (0)

static uint64_t u64(const unsigned char *p)
{
    uint64_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t u32(const unsigned char *p)
{
    return (uint32_t)u64(p);
}
static uint16_t u16(const unsigned char *p)
{
    return (uint16_t)u64(p);
}

static void own(uint64_t first, uint64_t count, const char *what)
{
    for (uint64_t b = first; b < first + count; b++) {
        if (b >= blocks) {
            CHECK(b < blocks, "%s at %llu", what, (unsigned long long)b);
            return;
        }
        CHECK(!owned[b], "%s at %llu", what, (unsigned long long)b);
        owned[b] = 1;
    }
}

static const unsigned char *object(uint64_t address, uint64_t oid, uint32_t type, uint32_t subtype)
{
    static const unsigned char zeros[BLOCK];
    const unsigned char *b = address < blocks ? image + address * BLOCK : zeros;

    CHECK(apfs_obj_verify(b, BLOCK) == APFS_ERR_OK && u64(b + 8) == oid && u32(b + 24) == type &&
              u32(b + 28) == subtype,
          "block %llu: oid %llu type %x subtype %x", (unsigned long long)address,
          (unsigned long long)u64(b + 8), u32(b + 24), u32(b + 28));
    return b;
}

struct tree {
    uint32_t storage;
    uint32_t subtype;
    const struct tree *map; /* of a virtual tree */
    uint64_t root;
    uint64_t keys;
    uint64_t nodes;
    void (*leaf)(const unsigned char *key, uint32_t key_length, const unsigned char *value,
                 uint32_t value_length);
};

/* The value of a fixed 16-byte key in an object map, found the slow way. */
static uint64_t resolve(const struct tree *map, uint64_t at, uint64_t oid)
{
    const unsigned char *b = image + at * BLOCK;
    const unsigned char *keys = b + 56 + u16(b + 40) + u16(b + 42);
    const unsigned char *end = b + BLOCK - (u16(b + 32) & 1 ? 40 : 0);
    uint64_t found = 0;

    for (uint32_t i = 0; i < u32(b + 36); i++) {
        const unsigned char *e = b + 56 + 4 * i;

        if (u64(keys + u16(e)) > oid)
            break;
        found = u16(b + 34) != 0            ? u64(end - u16(e + 2))
                : u64(keys + u16(e)) == oid ? u64(end - u16(e + 2) + 8)
                                            : 0;
    }
    return u16(b + 34) != 0 && found != 0 ? resolve(map, found, oid) : found;
}

static void walk(struct tree *t, uint64_t id, unsigned level, const unsigned char *first,
                 uint32_t first_length)
{
    const int root = t->nodes == 0;
    const uint64_t at = t->map != NULL ? resolve(t->map, t->map->root, id) : id;
    const unsigned char *b = object(at, id, t->storage | (root ? 2 : 3), t->subtype);
    const uint16_t flags = u16(b + 32);
    const uint32_t count = u32(b + 36);
    const uint32_t entry = flags & 4 ? 4 : 8;
    const unsigned char *keys = b + 56 + u16(b + 40) + u16(b + 42);
    const unsigned char *end = b + BLOCK - (root ? 40 : 0);
    uint64_t taken = 0;

    if (at == 0 || at >= blocks)
        return;
    own(at, 1, "a tree node");
    t->nodes++;
    if (root)
        level = u16(b + 34);
    CHECK(u16(b + 34) == level && (flags & 1) == root && !(flags & 2) == (level != 0), "node %llu",
          (unsigned long long)id);
    CHECK(root || count != 0, "node %llu is empty", (unsigned long long)id);
    CHECK(count * entry <= u16(b + 42), "node %llu", (unsigned long long)id);
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *e = b + 56 + entry * i;
        const uint32_t key_length = entry == 4 ? 16 : u16(e + 2);
        const uint32_t value_length = entry == 4 ? (level != 0 ? 8 : 16) : u16(e + 6);
        const unsigned char *key = keys + u16(e);
        const unsigned char *value = end - (entry == 4 ? u16(e + 2) : u16(e + 4));

        taken += key_length + value_length;
        CHECK(key + key_length <= value && value + value_length <= end, "node %llu entry %u",
              (unsigned long long)id, i);
        if (i == 0 && first != NULL)
            CHECK(key_length == first_length && memcmp(key, first, key_length) == 0,
                  "node %llu starts with another key than its parent has", (unsigned long long)id);
        if (level != 0) {
            walk(t, u64(value), level - 1, key, key_length);
        }
        else {
            t->keys++;
            if (t->leaf != NULL)
                t->leaf(key, key_length, value, value_length);
        }
    }
    CHECK(taken + u16(b + 46) + (uint64_t)(keys - b) == (uint64_t)(end - b), "node %llu's room",
          (unsigned long long)id);
    if (root)
        CHECK(u64(end + 24) == t->keys && u64(end + 32) == t->nodes, "tree %llu: %llu keys",
              (unsigned long long)id, (unsigned long long)t->keys);
}

static uint64_t data_blocks;
static uint64_t extent_blocks;

static void extent_leaf(const unsigned char *key, uint32_t key_length, const unsigned char *value,
                        uint32_t value_length)
{
    const uint64_t count = u64(value) & ~(15ull << 60);

    CHECK(key_length == 8 && value_length == 20 && u64(key) >> 60 == APFS_EXTENT &&
              u64(value) >> 60 == 1 && u32(value + 16) == 1,
          "extent %llx", (unsigned long long)u64(key));
    own(u64(key) & ~(15ull << 60), count, "file contents");
    extent_blocks += count;
}

static void file_leaf(const unsigned char *key, uint32_t key_length, const unsigned char *value,
                      uint32_t value_length)
{
    if (u64(key) >> 60 != APFS_FILE_EXTENT)
        return;
    CHECK(key_length == 16 && value_length == 24, "a file extent");
    data_blocks += u64(value) / BLOCK;
}

static void check_structure(void)
{
    const unsigned char *s = object(2, 1, 0x80000001, 0);
    const uint32_t descriptors = u32(s + 104);
    const uint32_t data = u32(s + 108);
    const unsigned char *map = object(1, 1, 0x4000000c, 0);
    const unsigned char *space = object(1 + descriptors, 1024, 0x80000005, 0);
    const uint64_t pool = u64(space + 176);
    const uint64_t pool_bitmaps = u64(space + 168);
    const uint32_t cibs = u32(space + 64);
    uint64_t used = 0;
    uint64_t free_blocks = 0;
    uint64_t pool_used = cibs;
    struct tree container = {.storage = 0x40000000, .subtype = 0xb};
    struct tree volume = {.storage = 0x40000000, .subtype = 0xb};
    struct tree files = {.subtype = 0xe, .map = &volume, .leaf = file_leaf};
    struct tree extents = {.storage = 0x40000000, .subtype = 0xf, .leaf = extent_leaf};
    struct tree snapshots = {.storage = 0x40000000, .subtype = 0x10};
    const unsigned char *o;
    const unsigned char *v;
    uint64_t at;

    CHECK(memcmp(image, s, BLOCK) == 0, "block 0 is not the superblock");
    own(0, 1 + (uint64_t)descriptors + data, "the checkpoint area");
    CHECK(u32(map + 36) == 4 && u32(map + 32) == 1, "the checkpoint map");
    for (uint32_t i = 0; i < 4; i++)
        object(u64(map + 40 + 40 * i + 32), u64(map + 40 + 40 * i + 24), u32(map + 40 + 40 * i),
               u32(map + 44 + 40 * i));
    own(pool_bitmaps, 16, "the pool's bitmaps");
    own(pool, u64(space + 152), "the pool");

    at = u64(s + 160);
    own(at, 1, "the container's object map");
    o = object(at, at, 0x4000000b, 0);
    container.root = u64(o + 48);
    walk(&container, container.root, 0, NULL, 0);
    at = resolve(&container, container.root, u64(s + 184));
    own(at, 1, "the volume");
    v = object(at, u64(s + 184), 0xd, 0);
    at = u64(v + 128);
    own(at, 1, "the volume's object map");
    o = object(at, at, 0x4000000b, 0);
    volume.root = u64(o + 48);
    walk(&volume, volume.root, 0, NULL, 0);
    walk(&files, u64(v + 136), 0, NULL, 0);
    walk(&extents, u64(v + 144), 0, NULL, 0);
    walk(&snapshots, u64(v + 152), 0, NULL, 0);
    CHECK(files.nodes == volume.keys, "%llu nodes in the map", (unsigned long long)volume.keys);
    CHECK(data_blocks == extent_blocks, "%llu blocks", (unsigned long long)data_blocks);
    CHECK(u64(v + 88) ==
              extent_blocks + files.nodes + extents.nodes + snapshots.nodes + volume.nodes + 1,
          "the volume's block count is %llu", (unsigned long long)u64(v + 88));

    CHECK(u64(space + 48) == blocks, "the space manager's size");
    for (uint32_t c = 0; c < cibs; c++) {
        const unsigned char *info = object(u64(space + 2568 + 8 * c), pool + c, 0x40000007, 0);

        CHECK(u32(info + 32) == c, "chunk block %u", c);
        for (uint32_t i = 0; i < u32(info + 36); i++) {
            const unsigned char *chunk = info + 40 + 32 * i;
            const uint64_t first = u64(chunk + 8);
            const uint64_t bitmap = u64(chunk + 24);
            uint64_t here = 0;

            CHECK(first == ((uint64_t)c * 126 + i) * 32768, "chunk %u", i);
            for (uint64_t b = 0; b < u32(chunk + 16); b++) {
                const int bit = bitmap != 0 && image[bitmap * BLOCK + b / 8] >> b % 8 & 1;

                CHECK(bit == owned[first + b], "block %llu is marked %d",
                      (unsigned long long)(first + b), bit);
                here += (uint64_t)bit;
            }
            CHECK(u32(chunk + 20) == u32(chunk + 16) - here, "chunk at %llu",
                  (unsigned long long)first);
            pool_used += bitmap != 0;
            used += here;
            free_blocks += u32(chunk + 20);
        }
    }
    CHECK(u64(space + 72) == free_blocks && used + free_blocks == blocks, "%llu free",
          (unsigned long long)free_blocks);
    for (uint64_t b = 0; b < BLOCK * 8; b++)
        CHECK((image[pool_bitmaps * BLOCK + b / 8] >> b % 8 & 1) == (b < pool_used), "pool %llu",
              (unsigned long long)b);
}

/* ---- the contents ---- */

static int read_blocks(void *dev, uint64_t address, uint32_t count, void *buffer)
{
    (void)dev;
    if (address >= blocks || count > blocks - address)
        return APFS_ERR_BOUNDS;
    memcpy(buffer, image + address * BLOCK, (size_t)count * BLOCK);
    return APFS_ERR_OK;
}

static void release(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void compare_file(const struct apfs_volume *vol, uint64_t inode, const char *path,
                         const struct stat *st)
{
    static unsigned char a[1u << 20];
    static unsigned char b[1u << 20];
    int f = open(path, O_RDONLY);
    uint64_t offset = 0;
    size_t got = 0;
    ssize_t want;

    CHECK(f >= 0, "%s", path);
    while ((want = read(f, a, sizeof(a))) > 0) {
        CHECK(apfs_volume_read(vol, inode, offset, b, sizeof(b), &got) == APFS_ERR_OK &&
                  got == (size_t)want && memcmp(a, b, got) == 0,
              "%s at %llu", path, (unsigned long long)offset);
        offset += (uint64_t)want;
    }
    CHECK(offset == (uint64_t)st->st_size, "%s", path);
    close(f);
}

static unsigned long packed;

static int count_entry(const uint8_t *name, uint32_t length, const struct apfs_drec *d, void *arg)
{
    (void)name;
    (void)length;
    (void)d;
    ++*(uint32_t *)arg;
    return 0;
}

static void compare(const struct apfs_volume *vol, uint64_t inode, const char *path)
{
    struct apfs_file_info info;
    struct stat st;

    if (lstat(path, &st) != 0 || apfs_volume_stat(vol, inode, &info) != APFS_ERR_OK) {
        CHECK(0, "%s", path);
        return;
    }
    CHECK(info.mode == (st.st_mode & 0177777), "%s: mode %o", path, info.mode);
    CHECK(info.owner == 0 && info.group == 0, "%s", path);
    if (S_ISREG(st.st_mode)) {
        CHECK(info.size == (uint64_t)st.st_size && info.links == st.st_nlink, "%s: %u links", path,
              info.links);
        packed += (info.bsd_flags & 0x20) != 0;
        compare_file(vol, inode, path, &st);
    }
    else if (S_ISLNK(st.st_mode)) {
        char want[4096];
        char have[4096];
        size_t length = 0;
        const ssize_t n = readlink(path, want, sizeof(want) - 1);

        want[n > 0 ? n : 0] = 0;
        CHECK(apfs_volume_getxattr(vol, inode, "com.apple.fs.symlink", 20, have, sizeof(have),
                                   &length) == APFS_ERR_OK &&
                  length == strlen(want) + 1 && memcmp(want, have, length) == 0,
              "%s", path);
    }
    else {
        DIR *d = opendir(path);
        const struct dirent *e;
        uint32_t entries = 0;
        uint32_t listed = 0;

        while (d != NULL && (e = readdir(d)) != NULL) {
            char below[8192];
            struct apfs_drec record;

            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            entries++;
            snprintf(below, sizeof(below), "%s/%s", path, e->d_name);
            if (apfs_volume_lookup(vol, inode, (const uint8_t *)e->d_name, strlen(e->d_name),
                                   &record) != APFS_ERR_OK) {
                CHECK(0, "%s is not in the image", below);
                continue;
            }
            compare(vol, record.file_id, below);
        }
        if (d != NULL)
            closedir(d);
        CHECK(apfs_volume_listdir(vol, inode, count_entry, &listed) == APFS_ERR_OK &&
                  listed == entries && info.links == entries,
              "%s has %u entries, not %u", path, listed, entries);
    }
}

int main(int argc, char **argv)
{
    struct apfs_host host = {.read_blocks = read_blocks, .alloc = malloc, .free = release};
    struct apfs_nx nx;
    struct apfs_volume vol;
    struct stat st;
    int f;

    if (argc != 3 || (f = open(argv[1], O_RDONLY)) < 0 || fstat(f, &st) != 0)
        return 2;
    blocks = (uint64_t)st.st_size / BLOCK;
    image = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, f, 0);
    owned = calloc(1, blocks + 1);
    if (image == MAP_FAILED || owned == NULL)
        return 2;
    check_structure();

    memset(&nx, 0, sizeof(nx));
    memset(&vol, 0, sizeof(vol));
    if (apfs_nx_open(&host, &nx) != APFS_ERR_OK ||
        apfs_volume_open(&host, &nx, nx.fs_oid[0], &vol) != APFS_ERR_OK) {
        CHECK(0, "the volume does not open");
    }
    else {
        uint64_t used = 0;
        uint64_t unused = 0;

        for (uint64_t b = 0; b < blocks; b++)
            used += owned[b] != 0;
        CHECK(apfs_nx_free_blocks(&nx, &unused) == APFS_ERR_OK && unused == blocks - used,
              "%llu free blocks, not %llu", (unsigned long long)unused,
              (unsigned long long)(blocks - used));
        compare(&vol, 2, argv[2]);
        apfs_volume_close(&vol);
    }
    free(owned);
    printf("check: compressed files: %lu\n", packed);
    printf("check: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
