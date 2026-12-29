/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * mkapfs [-cz] [-n name] [-s mebibytes] <directory> <image>
 *
 * Writes an APFS container with one volume that holds a copy of a directory. -c makes the volume
 * case-sensitive, -n names it, and -s gives its size, which otherwise is the smallest whole number
 * of mebibytes that fits, and 4 or more. -z compresses the files that become smaller by a block or
 * more, the way macOS keeps the files of its own system volume.
 *
 * Everything belongs to root:wheel. The same directory gives the same image: entries are taken in
 * the order of their names, a time after SOURCE_DATE_EPOCH is replaced by it, and the UUIDs come
 * from the contents. Regular files, hard links, directories and symbolic links are copied;
 * anything else is an error.
 *
 * The format is Docs/design/apfs/on-disk-format.md. The container has one checkpoint and nothing
 * in its free queues, as if every block had been written in the first transaction:
 *
 *   0                         copy of the container superblock
 *   1                         checkpoint descriptors: the map and the superblock
 *                             checkpoint data: space manager, reaper, two free queues
 *                             internal pool bitmaps
 *                             internal pool: chunk information, then the bitmaps of used chunks
 *                             file contents
 *                             volume and container metadata
 */

#include <apfs/apfs.h>
#include <apfs/disk.h>
#include <apfs/hash.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lzvn.h"

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the structures are written as they lie in memory"
#endif

#define BLOCK 4096u
#define XID 1u
#define BLOCKS_PER_CHUNK 32768u
#define CHUNKS_PER_CIB 126u
#define CIBS_PER_CAB 507u
#define POOL_BITMAPS 16u
#define NONE 0xffffu

/* Where the space manager's variable part starts; the four arrays follow it:
 * one xid per bitmap block, one bitmap slot per block, one next link per
 * ring slot, then the CIB addresses (or the CAB addresses once there are
 * CABs). */
#define SPACEMAN_XIDS 2520u
#define SPACEMAN_CAB_HEADER 40u
#define POOL_BITMAP_BLOCKS 64u

enum {
    SPACEMAN_OID = 1024,
    REAPER_OID,
    VOLUME_OID,
    POOL_QUEUE_OID,
    ROOT_OID,
    MAIN_QUEUE_OID,
    FIRST_NODE_OID
};
enum { ROOT_PARENT = 1, ROOT_INODE = 2, PRIVATE_INODE = 3, FIRST_INODE = 16 };

#define TYPE_REAPER 0x11u
#define TYPE_FREE_QUEUE 0x09u
#define INODE_NO_RSRC_FORK 0x8000u
#define INODE_HAS_RSRC_FORK 0x4000u
#define INODE_HAS_UNCOMPRESSED_SIZE 0x40000u
#define XATTR_STREAM 0x1u
#define XATTR_EMBEDDED 0x2u
#define XATTR_SYSTEM 0x4u
#define XATTR_EMBEDDED_MAX 3804u
#define SYMLINK_XATTR "com.apple.fs.symlink"
#define FORK_XATTR "com.apple.ResourceFork"
#define DECMPFS_XATTR "com.apple.decmpfs"
#define COMPRESSED_FLAG 0x20u /* UF_COMPRESSED */
#define DECMPFS_IN_XATTR 7u   /* one LZVN stream, after the header */
#define DECMPFS_IN_FORK 8u    /* a stream for each 64 KiB, in the resource fork */
#define DECMPFS_HEADER 16u
#define DECMPFS_MAGIC 0x636d7066u

#define FIELD_SIBLING 1u
#define FIELD_NAME 4u
#define FIELD_DSTREAM 8u
#define FIELD_KEEP 0x02u   /* DO_NOT_COPY */
#define FIELD_SYSTEM 0x20u /* SYSTEM_FIELD */
#define FIELD_SIBLING_FLAGS 0x08u

static void die(const char *format, ...)
{
    va_list args;

    fputs("mkapfs: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    exit(1);
}

static void *grow(void *array, size_t count, size_t size)
{
    /* Doubles at each power of two. */
    if ((count & (count - 1)) == 0) {
        array = realloc(array, (count != 0 ? count * 2 : 1) * size);
        if (array == NULL)
            die("out of memory");
    }
    return array;
}

static uint64_t round_up(uint64_t n, uint64_t unit)
{
    return (n + unit - 1) / unit * unit;
}

/* ---- the source directory ---- */

struct node {
    char *path;
    uint64_t inode;
    uint64_t size;
    uint64_t start; /* the first block of its contents, counted from the first of all contents */
    uint64_t time;
    uint32_t links; /* found in the source; for a directory, its entries */
    uint32_t mode;
    dev_t source_dev;
    ino_t source_ino;
    char *target;
    /* What is stored of a compressed file: a stream, or a resource fork, which has contents. */
    unsigned char *packed;
    uint64_t packed_size;
    uint32_t packing;
    uint64_t fork;
    uint64_t parent; /* of its first link, as is the name */
    const char *name;
};

struct link {
    uint64_t parent;
    uint64_t sibling;
    size_t node;
    char *name;
};

static struct node *nodes;
static size_t node_count;
static struct link *links;
static size_t link_count;
static uint64_t content_blocks;
static uint64_t time_limit = UINT64_MAX;
static uint64_t newest;
static uint64_t content_sum;
static int compress;

static uint64_t source_time(const struct stat *st)
{
#ifdef __APPLE__
    const struct timespec t = st->st_mtimespec;
#else
    const struct timespec t = st->st_mtim;
#endif
    uint64_t ns = t.tv_sec < 0 ? 0 : (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;

    if (ns > time_limit)
        ns = time_limit;
    if (ns > newest)
        newest = ns;
    return ns;
}

/* How many bytes of contents the node has: those of the file, or of its fork. */
static uint64_t stored_size(const struct node *n)
{
    return n->packing == 0 ? n->size : n->packing == DECMPFS_IN_FORK ? n->packed_size : 0;
}

static unsigned char *read_file(const struct node *n)
{
    unsigned char *data = malloc(n->size);
    const int from = open(n->path, O_RDONLY);
    size_t have = 0;

    if (data == NULL)
        die("out of memory");
    if (from < 0)
        die("%s: %s", n->path, strerror(errno));
    while (have < n->size) {
        const ssize_t got = read(from, data + have, n->size - have);

        if (got <= 0)
            die("%s: %s", n->path, got == 0 ? "it shrank" : strerror(errno));
        have += (size_t)got;
    }
    close(from);
    return data;
}

/*
 * The fork begins with a table: where each chunk starts, and where the last one ends. A chunk that
 * does not become smaller is stored as it is, after a byte no stream begins with.
 */
static void pack(struct node *n)
{
    const uint64_t chunks = round_up(n->size, LZVN_CHUNK) / LZVN_CHUNK;
    const uint64_t table = 4 * (chunks + 1);
    const uint64_t room = table + n->size + chunks;
    unsigned char *data;
    unsigned char *packed;
    uint64_t at = table;

    if (n->size == 0 || room > UINT32_MAX)
        return;
    data = read_file(n);
    packed = malloc(room);
    if (packed == NULL)
        die("out of memory");
    for (uint64_t i = 0; i < chunks; i++) {
        const uint64_t offset = i * LZVN_CHUNK;
        const size_t length =
            (size_t)(n->size - offset < LZVN_CHUNK ? n->size - offset : LZVN_CHUNK);
        const uint32_t start = (uint32_t)at;
        size_t size = lzvn_encode(data + offset, length, packed + at, length);

        if (size == 0) {
            packed[at] = 0x06;
            memcpy(packed + at + 1, data + offset, length);
            size = length + 1;
        }
        memcpy(packed + 4 * i, &start, sizeof(start));
        at += size;
    }
    memcpy(packed + 4 * chunks, &(uint32_t){(uint32_t)at}, 4);
    if (chunks == 1 && at - table <= XATTR_EMBEDDED_MAX - DECMPFS_HEADER && packed[table] != 0x06) {
        n->packing = DECMPFS_IN_XATTR;
        n->packed_size = at - table;
        memmove(packed, packed + table, n->packed_size);
    }
    else if (round_up(at, BLOCK) < round_up(n->size, BLOCK)) {
        n->packing = DECMPFS_IN_FORK;
        n->packed_size = at;
    }
    if (n->packing != 0)
        n->packed = packed;
    else
        free(packed);
    free(data);
}

static size_t add_node(const char *path, const struct stat *st)
{
    struct node *n;

    if (S_ISREG(st->st_mode) && st->st_nlink > 1) {
        for (size_t i = 0; i < node_count; i++) {
            if (nodes[i].source_ino == st->st_ino && nodes[i].source_dev == st->st_dev &&
                S_ISREG(nodes[i].mode))
                return i;
        }
    }
    nodes = grow(nodes, node_count, sizeof(*nodes));
    n = &nodes[node_count];
    memset(n, 0, sizeof(*n));
    n->path = strdup(path);
    n->inode = node_count == 0 ? ROOT_INODE : FIRST_INODE + node_count - 1;
    n->mode = st->st_mode & (S_IFMT | 07777);
    n->time = source_time(st);
    n->source_dev = st->st_dev;
    n->source_ino = st->st_ino;
    if (S_ISREG(st->st_mode)) {
        n->size = (uint64_t)st->st_size;
        n->start = content_blocks;
        if (compress)
            pack(n);
        content_blocks += round_up(stored_size(n), BLOCK) / BLOCK;
    }
    else if (S_ISLNK(st->st_mode)) {
        ssize_t length;

        n->target = calloc(1, XATTR_EMBEDDED_MAX);
        if (n->target == NULL)
            die("out of memory");
        length = readlink(path, n->target, XATTR_EMBEDDED_MAX);
        if (length <= 0 || length >= (ssize_t)XATTR_EMBEDDED_MAX)
            die("%s: cannot read the link, or its target is too long", path);
    }
    else if (!S_ISDIR(st->st_mode)) {
        die("%s: not a file, a directory or a symbolic link", path);
    }
    return node_count++;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void scan(size_t directory)
{
    char **names = NULL;
    size_t count = 0;
    const char *at = nodes[directory].path;
    DIR *d = opendir(at);
    struct dirent *e;

    if (d == NULL)
        die("%s: %s", at, strerror(errno));
    while (errno = 0, (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        names = grow(names, count, sizeof(*names));
        names[count] = strdup(e->d_name);
        if (names[count++] == NULL)
            die("out of memory");
    }
    if (errno != 0)
        die("%s: %s", at, strerror(errno));
    closedir(d);
    if (count != 0)
        qsort(names, count, sizeof(*names), by_name);
    nodes[directory].links = (uint32_t)count;
    for (size_t i = 0; i < count; i++) {
        const size_t length = strlen(at) + strlen(names[i]) + 2;
        char *path = malloc(length);
        struct stat st;
        size_t node;

        if (path == NULL)
            die("out of memory");
        snprintf(path, length, "%s/%s", at, names[i]);
        if (lstat(path, &st) != 0)
            die("%s: %s", path, strerror(errno));
        node = add_node(path, &st);
        links = grow(links, link_count, sizeof(*links));
        links[link_count++] = (struct link){nodes[directory].inode, 0, node, names[i]};
        if (nodes[node].name == NULL) {
            nodes[node].name = names[i];
            nodes[node].parent = nodes[directory].inode;
        }
        if (S_ISDIR(st.st_mode))
            scan(node);
        else
            nodes[node].links++;
        free(path);
    }
    free(names);
}

/* ---- file system records ---- */

struct record {
    unsigned char *key;
    unsigned char *value;
    uint16_t key_length;
    uint16_t value_length;
};

struct records {
    struct record *list;
    size_t count;
};

static void add_record(struct records *r, const void *key, size_t key_length, const void *value,
                       size_t value_length)
{
    struct record *n;

    r->list = grow(r->list, r->count, sizeof(*r->list));
    n = &r->list[r->count++];
    n->key = malloc(key_length + value_length);
    if (n->key == NULL)
        die("out of memory");
    n->value = n->key + key_length;
    n->key_length = (uint16_t)key_length;
    n->value_length = (uint16_t)value_length;
    memcpy(n->key, key, key_length);
    memcpy(n->value, value, value_length);
}

static void free_records(struct records *r)
{
    for (size_t i = 0; i < r->count; i++)
        free(r->list[i].key);
    free(r->list);
    *r = (struct records){NULL, 0};
}

struct bytes {
    unsigned char at[BLOCK];
    size_t length;
};

static void put(struct bytes *b, const void *data, size_t length)
{
    if (length > sizeof(b->at) - b->length)
        die("a record is larger than a block");
    memcpy(b->at + b->length, data, length);
    b->length += length;
}

static void put16(struct bytes *b, uint16_t v)
{
    put(b, &v, sizeof(v));
}
static void put32(struct bytes *b, uint32_t v)
{
    put(b, &v, sizeof(v));
}
static void put64(struct bytes *b, uint64_t v)
{
    put(b, &v, sizeof(v));
}

static void start_key(struct bytes *b, uint64_t id, uint32_t type)
{
    b->length = 0;
    put64(b, id | (uint64_t)type << APFS_JKEY_TYPE_SHIFT);
}

struct field {
    uint8_t type;
    uint8_t flags;
    uint16_t length;
    const void *data;
};

/* Each field's data is padded to eight bytes; the total counts the data alone. */
static void put_fields(struct bytes *b, const struct field *fields, size_t count)
{
    static const unsigned char zeros[8];
    uint64_t total = 0;

    for (size_t i = 0; i < count; i++)
        total += round_up(fields[i].length, 8);
    put16(b, (uint16_t)count);
    put16(b, (uint16_t)total);
    for (size_t i = 0; i < count; i++) {
        put(b, &fields[i].type, 1);
        put(b, &fields[i].flags, 1);
        put16(b, fields[i].length);
    }
    for (size_t i = 0; i < count; i++) {
        put(b, fields[i].data, fields[i].length);
        put(b, zeros, round_up(fields[i].length, 8) - fields[i].length);
    }
}

static void add_entry(struct records *r, uint64_t parent, const char *name, uint64_t inode,
                      uint32_t mode, uint64_t time, uint64_t sibling, int fold)
{
    const struct field field = {FIELD_SIBLING, FIELD_SIBLING_FLAGS, 8, &sibling};
    const size_t length = strlen(name) + 1;
    struct bytes key;
    struct bytes value = {.length = 0};
    uint32_t hash;
    int check;

    check = apfs_name_create_check((const uint8_t *)name, length - 1);
    if (check == APFS_ERR_NAMETOOLONG)
        die("%s: the name is too long (more than 255 UTF-16 units)", name);
    if (check != APFS_ERR_OK)
        die("%s: the name is not UTF-8 or has a character outside Unicode 16.0", name);
    if (apfs_name_hash_utf8((const uint8_t *)name, length - 1, fold, &hash) != APFS_ERR_OK)
        die("%s: the name is not UTF-8", name);
    start_key(&key, parent, APFS_DIR_REC);
    put32(&key, hash << APFS_DREC_HASH_SHIFT | (uint32_t)length);
    put(&key, name, length);
    put64(&value, inode);
    put64(&value, time);
    put16(&value, (uint16_t)((mode & S_IFMT) >> 12));
    if (sibling != 0)
        put_fields(&value, &field, 1);
    add_record(r, key.at, key.length, value.at, value.length);
}

static void add_inode(struct records *r, const struct node *n)
{
    const struct {
        uint64_t size, allocated, crypto, written, read;
    } stream = {n->size, round_up(n->size, BLOCK), 0, n->size, 0};
    const struct apfs_inode_val inode = {
        .parent_id = n->parent,
        .private_id = n->inode,
        .create_time = n->time,
        .mod_time = n->time,
        .change_time = n->time,
        .access_time = n->time,
        .internal_flags =
            (n->packing == DECMPFS_IN_FORK ? INODE_HAS_RSRC_FORK : INODE_NO_RSRC_FORK) |
            (n->packing != 0 ? INODE_HAS_UNCOMPRESSED_SIZE : 0),
        .nchildren = n->links,
        .write_generation_counter = 1,
        .bsd_flags = n->packing != 0 ? COMPRESSED_FLAG : 0,
        .mode = (uint16_t)n->mode,
        .uncompressed_size = n->packing != 0 ? n->size : 0,
    };
    const struct field fields[] = {
        {FIELD_NAME, FIELD_KEEP, (uint16_t)(strlen(n->name) + 1), n->name},
        {FIELD_DSTREAM, FIELD_SYSTEM, sizeof(stream), &stream},
    };
    struct bytes key;
    struct bytes value = {.length = 0};

    start_key(&key, n->inode, APFS_INODE);
    put(&value, &inode, sizeof(inode));
    put_fields(&value, fields, n->size != 0 && n->packing == 0 ? 2 : 1);
    add_record(r, key.at, key.length, value.at, value.length);
}

static void add_attribute(struct records *r, uint64_t inode, const char *name, uint16_t flags,
                          const void *data, size_t length)
{
    struct bytes key;
    struct bytes value = {.length = 0};

    start_key(&key, inode, APFS_XATTR);
    put16(&key, (uint16_t)(strlen(name) + 1));
    put(&key, name, strlen(name) + 1);
    put16(&value, flags);
    put16(&value, (uint16_t)length);
    put(&value, data, length);
    add_record(r, key.at, key.length, value.at, value.length);
}

static void add_compression(struct records *r, const struct node *n)
{
    const uint32_t kind[2] = {DECMPFS_MAGIC, n->packing};
    struct bytes header = {.length = 0};

    put(&header, kind, sizeof(kind));
    put64(&header, n->size);
    if (n->packing == DECMPFS_IN_XATTR) {
        put(&header, n->packed, n->packed_size);
    }
    else {
        const uint64_t stream[6] = {n->fork, n->packed_size, round_up(n->packed_size, BLOCK),
                                    0,       n->packed_size, 0};

        add_attribute(r, n->inode, FORK_XATTR, XATTR_STREAM, stream, sizeof(stream));
    }
    add_attribute(r, n->inode, DECMPFS_XATTR, XATTR_EMBEDDED, header.at, header.length);
}

static void add_contents(struct records *r, struct records *extents, const struct node *n,
                         uint64_t first_block)
{
    const uint64_t blocks = round_up(stored_size(n), BLOCK) / BLOCK;
    const uint64_t stream = n->packing == 0 ? n->inode : n->fork;
    const struct apfs_file_extent_val extent = {blocks * BLOCK, first_block + n->start, 0};
    const uint32_t one = 1;
    struct bytes key;
    struct bytes value = {.length = 0};

    if (n->target != NULL)
        add_attribute(r, n->inode, SYMLINK_XATTR, XATTR_EMBEDDED | XATTR_SYSTEM, n->target,
                      strlen(n->target) + 1);
    if (n->packing != 0)
        add_compression(r, n);
    if (blocks == 0)
        return;
    /* Only the stream of an inode has this record; macOS writes none for a fork's. */
    if (n->packing == 0) {
        start_key(&key, stream, APFS_DSTREAM_ID);
        add_record(r, key.at, key.length, &one, sizeof(one));
    }
    start_key(&key, stream, APFS_FILE_EXTENT);
    put64(&key, 0);
    add_record(r, key.at, key.length, &extent, sizeof(extent));

    /* The volume's own record of the run: its length and kind, its owner, one reference. */
    start_key(&key, first_block + n->start, APFS_EXTENT);
    put64(&value, blocks | 1ull << APFS_JKEY_TYPE_SHIFT);
    put64(&value, stream);
    put32(&value, one);
    add_record(extents, key.at, key.length, value.at, value.length);
}

static void add_sibling(struct records *r, const struct link *l)
{
    const uint64_t inode = nodes[l->node].inode;
    struct bytes key;
    struct bytes value = {.length = 0};

    start_key(&key, inode, APFS_SIBLING_LINK);
    put64(&key, l->sibling);
    put64(&value, l->parent);
    put16(&value, (uint16_t)(strlen(l->name) + 1));
    put(&value, l->name, strlen(l->name) + 1);
    add_record(r, key.at, key.length, value.at, value.length);
    start_key(&key, l->sibling, APFS_SIBLING_MAP);
    add_record(r, key.at, key.length, &inode, sizeof(inode));
}

static uint64_t field64(const unsigned char *p)
{
    uint64_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t field32(const unsigned char *p)
{
    uint32_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

#define ORDER(a, b) ((a) < (b) ? -1 : (a) > (b))

static int by_key(const void *a, const void *b)
{
    const unsigned char *x = ((const struct record *)a)->key;
    const unsigned char *y = ((const struct record *)b)->key;
    const uint64_t kx = field64(x);
    const uint64_t ky = field64(y);

    if (APFS_JKEY_OBJ_ID(kx) != APFS_JKEY_OBJ_ID(ky))
        return ORDER(APFS_JKEY_OBJ_ID(kx), APFS_JKEY_OBJ_ID(ky));
    if (kx != ky)
        return ORDER(kx, ky);
    switch (APFS_JKEY_TYPE(kx)) {
    case APFS_DIR_REC:
        if (field32(x + 8) != field32(y + 8))
            return ORDER(field32(x + 8), field32(y + 8));
        return strcmp((const char *)x + 12, (const char *)y + 12);
    case APFS_XATTR:
        return strcmp((const char *)x + 10, (const char *)y + 10);
    case APFS_SIBLING_LINK:
        return ORDER(field64(x + 8), field64(y + 8));
    default:
        return 0;
    }
}

/* On a volume that ignores case, two names the source tells apart can be one. */
static void refuse_equal_names(const struct records *r, int fold)
{
    for (size_t i = 0; i < r->count; i++) {
        const unsigned char *x = r->list[i].key;

        if (APFS_JKEY_TYPE(field64(x)) != APFS_DIR_REC)
            continue;
        for (size_t j = i + 1; j < r->count; j++) {
            const unsigned char *y = r->list[j].key;
            const char *const nx = (const char *)x + 12;

            /* The names may differ in length, and equal names lie together by hash alone. */
            if (field64(x) != field64(y) ||
                (field32(x + 8) ^ field32(y + 8)) >> APFS_DREC_HASH_SHIFT != 0)
                break;
            if (apfs_name_equal(x + 12, strlen(nx), y + 12, strlen((const char *)y + 12), fold))
                die("%s and %s are the same name on this volume", nx, (const char *)y + 12);
        }
    }
}

/* ---- blocks and trees ---- */

struct metadata {
    unsigned char *blocks;
    uint64_t count;
    uint64_t first;     /* the address of the first */
    uint64_t next_oid;  /* for virtual nodes */
    struct records map; /* of the virtual nodes */
};

static void *new_block(struct metadata *m, uint64_t *address)
{
    unsigned char *b;

    m->blocks = grow(m->blocks, m->count, BLOCK);
    *address = m->first + m->count;
    b = m->blocks + m->count++ * BLOCK;
    memset(b, 0, BLOCK);
    return b;
}

static void seal(void *block, uint64_t oid, uint32_t type, uint32_t subtype)
{
    struct apfs_obj_phys *o = block;

    o->o_oid = oid;
    o->o_xid = XID;
    o->o_type = type;
    o->o_subtype = subtype;
    o->o_cksum = apfs_fletcher64(block, BLOCK);
}

struct tree_kind {
    uint32_t storage;
    uint32_t subtype;
    uint32_t flags;
    uint32_t key_size; /* 0 when keys and values vary */
    uint32_t value_size;
    uint64_t root_oid; /* of a virtual tree */
};

struct tree_shape {
    uint32_t longest_key;
    uint32_t longest_value;
    uint64_t keys;
    uint64_t nodes;
};

/* The room for table entries: for fixed sizes as many as a node could hold, else in eights. */
static size_t table_entries(const struct tree_kind *kind, size_t room, uint32_t value_size,
                            size_t count)
{
    if (kind->key_size != 0)
        return round_up(room / (sizeof(struct apfs_kvoff) + kind->key_size + value_size), 8);
    return round_up(count != 0 ? count : 1, 8);
}

/* How many of the records fit in one node. */
static size_t node_fill(const struct tree_kind *kind, const struct record *r, size_t count,
                        int root)
{
    const size_t room =
        BLOCK - sizeof(struct apfs_btree_node) - (root ? sizeof(struct apfs_btree_info) : 0);
    const size_t entry =
        kind->key_size != 0 ? sizeof(struct apfs_kvoff) : sizeof(struct apfs_kvloc);
    size_t used = 0;
    size_t n;

    for (n = 0; n < count; n++) {
        used += (size_t)r[n].key_length + r[n].value_length;
        if (table_entries(kind, room, r[n].value_length, n + 1) * entry + used > room)
            break;
    }
    return n;
}

static void write_node(struct metadata *m, const struct tree_kind *kind, const struct record *r,
                       size_t count, unsigned level, const struct tree_shape *root,
                       uint64_t *address, uint64_t *oid)
{
    unsigned char *b = new_block(m, address);
    struct apfs_btree_node *n = (struct apfs_btree_node *)b;
    const size_t end = BLOCK - (root != NULL ? sizeof(struct apfs_btree_info) : 0);
    const size_t table = sizeof(*n);
    const int fixed = kind->key_size != 0;
    const size_t entries =
        table_entries(kind, end - table, level != 0 ? 8 : kind->value_size, count);
    const size_t keys =
        table + entries * (fixed ? sizeof(struct apfs_kvoff) : sizeof(struct apfs_kvloc));
    size_t k = 0;
    size_t v = 0;

    n->btn_flags =
        (uint16_t)((root != NULL ? APFS_BTNODE_ROOT : 0) | (level == 0 ? APFS_BTNODE_LEAF : 0) |
                   (fixed ? APFS_BTNODE_FIXED_KV_SIZE : 0));
    n->btn_level = (uint16_t)level;
    n->btn_nkeys = (uint32_t)count;
    n->btn_table_space.len = (uint16_t)(keys - table);
    for (size_t i = 0; i < count; i++) {
        memcpy(b + keys + k, r[i].key, r[i].key_length);
        v += r[i].value_length;
        memcpy(b + end - v, r[i].value, r[i].value_length);
        if (fixed) {
            ((struct apfs_kvoff *)(b + table))[i] = (struct apfs_kvoff){(uint16_t)k, (uint16_t)v};
        }
        else {
            ((struct apfs_kvloc *)(b + table))[i] = (struct apfs_kvloc){
                {(uint16_t)k, r[i].key_length}, {(uint16_t)v, r[i].value_length}};
        }
        k += r[i].key_length;
    }
    n->btn_free_space = (struct apfs_nloc){(uint16_t)k, (uint16_t)(end - v - keys - k)};
    n->btn_key_free_list = (struct apfs_nloc){NONE, 0};
    n->btn_val_free_list = (struct apfs_nloc){NONE, 0};
    if (root != NULL) {
        const struct apfs_btree_info info = {
            kind->flags,         BLOCK,      kind->key_size, kind->value_size, root->longest_key,
            root->longest_value, root->keys, root->nodes,
        };

        memcpy(b + end, &info, sizeof(info));
    }
    *oid = *address;
    if (kind->storage == APFS_OBJ_VIRTUAL) {
        const struct apfs_omap_key key = {root != NULL ? kind->root_oid : m->next_oid++, XID};
        const struct apfs_omap_val value = {0, BLOCK, *address};

        *oid = key.ok_oid;
        add_record(&m->map, &key, sizeof(key), &value, sizeof(value));
    }
    seal(b, *oid, kind->storage | (root != NULL ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE),
         kind->subtype);
}

/* Writes sorted records as a tree of full nodes, and returns the identifier of its root. */
static uint64_t write_tree(struct metadata *m, const struct tree_kind *kind,
                           const struct records *source)
{
    struct tree_shape shape = {kind->key_size, kind->value_size, source->count, 1};
    struct records level = *source;
    unsigned depth = 0;
    uint64_t address;
    uint64_t oid;

    for (size_t i = 0; i < source->count; i++) {
        if (source->list[i].key_length > shape.longest_key)
            shape.longest_key = source->list[i].key_length;
        if (source->list[i].value_length > shape.longest_value)
            shape.longest_value = source->list[i].value_length;
    }
    while (node_fill(kind, level.list, level.count, 1) < level.count) {
        struct records above = {NULL, 0};

        for (size_t done = 0; done < level.count;) {
            const struct record *r = &level.list[done];
            const size_t n = node_fill(kind, r, level.count - done, 0);

            if (n == 0)
                die("a record is larger than a node");
            write_node(m, kind, r, n, depth, NULL, &address, &oid);
            add_record(&above, r->key, r->key_length, &oid, sizeof(oid));
            shape.nodes++;
            done += n;
        }
        if (depth++ != 0)
            free_records(&level);
        level = above;
    }
    write_node(m, kind, level.list, level.count, depth, &shape, &address, &oid);
    if (depth != 0)
        free_records(&level);
    return oid;
}

static int by_oid(const void *a, const void *b)
{
    const uint64_t x = field64(((const struct record *)a)->key);
    const uint64_t y = field64(((const struct record *)b)->key);

    return ORDER(x, y);
}

static uint64_t write_omap(struct metadata *m, uint32_t flags, struct records *map)
{
    static const struct tree_kind kind = {APFS_OBJ_PHYSICAL,
                                          APFS_TYPE_OMAP,
                                          APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL,
                                          sizeof(struct apfs_omap_key),
                                          sizeof(struct apfs_omap_val),
                                          0};
    struct apfs_omap_phys *o;
    uint64_t address;
    uint64_t tree;

    qsort(map->list, map->count, sizeof(*map->list), by_oid);
    tree = write_tree(m, &kind, map);
    o = new_block(m, &address);
    o->om_flags = flags;
    o->om_tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    o->om_snapshot_tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    o->om_tree_oid = tree;
    seal(o, address, APFS_OBJ_PHYSICAL | APFS_TYPE_OMAP, 0);
    return address;
}

/* A UUID of the custom kind (RFC 9562, version 8) from the contents, one for each use. */
static void make_uuid(unsigned char uuid[16], const struct metadata *m, uint64_t use)
{
    uint64_t halves[3] = {0, content_sum + use, use};
    uint64_t a = apfs_fletcher64(m->blocks, m->count * BLOCK);

    for (size_t i = 0; i < 2; i++) {
        /* A Fletcher sum changes little when its input does; two rounds of CRC spread it. */
        halves[0] = a ^ halves[2];
        a = (uint64_t)apfs_crc32c(halves, sizeof(halves)) << 32 | (uint32_t)a;
        halves[2] = a;
        a = a << 32 | apfs_crc32c(halves, sizeof(halves));
        memcpy(uuid + 8 * i, &a, 8);
    }
    uuid[6] = (uuid[6] & 0x0f) | 0x80;
    uuid[8] = (uuid[8] & 0x3f) | 0x80;
}

/* Writes all but the space manager, and returns the container's object map. */
static uint64_t write_volume(struct metadata *m, uint64_t first_content, const char *name, int fold)
{
    static const unsigned char no_protection[20] = {5, 0, 0, 0,    0, 0,    0,    0, 6,
                                                    0, 0, 0, 0x7d, 0, 0x44, 0x19, 1};
    static const struct tree_kind files = {APFS_OBJ_VIRTUAL,
                                           APFS_TYPE_FSTREE,
                                           APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_KV_NONALIGNED,
                                           0,
                                           0,
                                           ROOT_OID};
    static const struct tree_kind extents = {APFS_OBJ_PHYSICAL,
                                             APFS_TYPE_BLOCKREFTREE,
                                             APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL |
                                                 APFS_BTREE_KV_NONALIGNED,
                                             0,
                                             0,
                                             0};
    static const struct tree_kind snapshots = {APFS_OBJ_PHYSICAL,
                                               APFS_TYPE_SNAPMETATREE,
                                               APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL |
                                                   APFS_BTREE_KV_NONALIGNED,
                                               0,
                                               0,
                                               0};
    const struct node private = {
        .inode = PRIVATE_INODE,
        .parent = ROOT_PARENT,
        .name = "private-dir",
        .mode = S_IFDIR | 0700,
        .time = newest,
    };
    struct records r = {NULL, 0};
    struct records owned = {NULL, 0};
    const struct records none = {NULL, 0};
    struct records container = {NULL, 0};
    struct apfs_apfs_superblock *v;
    uint64_t counts[3] = {0, 0, 0};
    uint64_t next_id = FIRST_INODE + node_count - 1;
    uint64_t file_tree;
    uint64_t extent_tree;
    uint64_t snapshot_tree;
    uint64_t map;
    uint64_t address;

    add_entry(&r, ROOT_PARENT, "root", ROOT_INODE, S_IFDIR, newest, 0, fold);
    add_entry(&r, ROOT_PARENT, private.name, PRIVATE_INODE, S_IFDIR, newest, 0, fold);
    add_inode(&r, &private);
    for (size_t i = 0; i < node_count; i++) {
        if (nodes[i].packing == DECMPFS_IN_FORK)
            nodes[i].fork = next_id++;
        add_inode(&r, &nodes[i]);
        add_contents(&r, &owned, &nodes[i], first_content);
        if (i != 0)
            counts[S_ISREG(nodes[i].mode) ? 0 : S_ISDIR(nodes[i].mode) ? 1 : 2]++;
    }
    for (size_t i = 0; i < link_count; i++) {
        const struct node *n = &nodes[links[i].node];

        links[i].sibling = !S_ISDIR(n->mode) && n->links > 1 ? next_id++ : 0;
        add_entry(&r, links[i].parent, links[i].name, n->inode, n->mode, n->time, links[i].sibling,
                  fold);
        if (links[i].sibling != 0)
            add_sibling(&r, &links[i]);
    }
    qsort(r.list, r.count, sizeof(*r.list), by_key);
    refuse_equal_names(&r, fold);
    if (owned.count != 0)
        qsort(owned.list, owned.count, sizeof(*owned.list), by_key);

    file_tree = write_tree(m, &files, &r);
    extent_tree = write_tree(m, &extents, &owned);
    snapshot_tree = write_tree(m, &snapshots, &none);
    map = write_omap(m, 0, &m->map);

    v = new_block(m, &address);
    v->apfs_magic = APFS_FS_MAGIC_DISK;
    v->apfs_features = 0x2; /* APFS_FEATURE_HARDLINK_MAP_RECORDS */
    v->apfs_incompatible_features =
        fold ? APFS_INCOMPAT_CASE_INSENSITIVE : APFS_INCOMPAT_NORMALIZATION_INSENSITIVE;
    v->apfs_unmount_time = newest;
    v->apfs_fs_alloc_count = content_blocks + m->count - 1;
    memcpy(v->apfs_meta_crypto, no_protection, sizeof(no_protection));
    v->apfs_root_tree_type = APFS_OBJ_VIRTUAL | APFS_TYPE_BTREE;
    v->apfs_extentref_tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    v->apfs_snap_meta_tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    v->apfs_omap_oid = map;
    v->apfs_root_tree_oid = file_tree;
    v->apfs_extentref_tree_oid = extent_tree;
    v->apfs_snap_meta_tree_oid = snapshot_tree;
    v->apfs_next_obj_id = next_id;
    v->apfs_num_files = counts[0];
    v->apfs_num_directories = counts[1];
    v->apfs_num_symlinks = counts[2];
    v->apfs_total_blocks_alloced = content_blocks;
    v->apfs_last_mod_time = newest;
    v->apfs_fs_flags = APFS_FS_UNENCRYPTED;
    /* Who formatted the volume, when, and in which transaction. */
    strcpy((char *)v->apfs_formatted_by, "mkapfs");
    memcpy(v->apfs_formatted_by + APFS_MODIFIED_NAMELEN, (uint64_t[]){newest, XID}, 16);
    strcpy((char *)v->apfs_volname, name);
    v->apfs_next_doc_id = 3;
    make_uuid(v->apfs_vol_uuid, m, 1);
    seal(v, VOLUME_OID, APFS_OBJ_VIRTUAL | APFS_TYPE_FS, 0);

    {
        const struct apfs_omap_key key = {VOLUME_OID, XID};
        const struct apfs_omap_val value = {0, BLOCK, address};

        add_record(&container, &key, sizeof(key), &value, sizeof(value));
        address = write_omap(m, APFS_OMAP_MANUALLY_MANAGED, &container);
    }
    free_records(&container);
    free_records(&r);
    free_records(&owned);
    free_records(&m->map);
    return address;
}

/* ---- the container ---- */

struct layout {
    uint64_t blocks;
    uint64_t chunks;
    uint32_t cibs;
    uint32_t cabs;
    uint32_t pool_bitmap_blocks;
    uint32_t descriptors;
    uint32_t data;
    uint32_t volumes;
    uint32_t main_queue, pool_queue; /* the most nodes of each queue */
    uint32_t volume_nodes;
    uint64_t pool_bitmaps;
    uint64_t pool;
    uint64_t pool_blocks;
    uint64_t content;
};

/* macOS opens no container smaller than this, its own included. */
#define MIN_MEBIBYTES 4
/* Records in a leaf of a free queue, objects in a block of a checkpoint map. */
#define QUEUE_LEAF_RECORDS 142
#define MAP_OBJECTS 101
#define QUEUE_NODES_MAX 512
#define VOLUME_NODES_MAX 8
#define VOLUME_TREES 8
#define CHECKPOINTS 4
#define BLOCKS_PER_VOLUME 131072 /* 512 MiB */
#define BLOCKS_PER_GIB 262144

/* The nodes of a queue with a leaf for every `per_leaf` blocks; two leaves take a root as well. */
static uint32_t queue_nodes(uint64_t blocks, uint32_t per_leaf)
{
    const uint64_t leaves = (blocks + per_leaf - 1) / per_leaf;

    return (uint32_t)(leaves == 2 ? 3 : leaves > QUEUE_NODES_MAX ? QUEUE_NODES_MAX : leaves);
}

/*
 * The sizes macOS gives a container, found by formatting ones of 4 MiB to 128 GiB (ADR-185).
 * The rings hold four checkpoints. The data of one is the space manager, the reaper, a spare
 * block, the two queues at their largest, and eight trees for each volume there may be;
 * its descriptors are the maps of those objects and a superblock.
 */
static struct layout lay_out(uint64_t blocks)
{
    struct layout l = {.blocks = blocks};
    uint32_t records = 32, objects;

    l.chunks = (blocks + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK;
    if (l.chunks > UINT32_MAX)
        die("the volume is too large");
    l.cibs = (uint32_t)((l.chunks + CHUNKS_PER_CIB - 1) / CHUNKS_PER_CIB);
    l.cabs = l.cibs <= CIBS_PER_CAB ? 0 : (l.cibs + CIBS_PER_CAB - 1) / CIBS_PER_CAB;
    l.pool_blocks = 3 * (l.chunks + l.cibs + l.cabs);
    l.pool_bitmap_blocks = (uint32_t)((l.pool_blocks + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK);
    if (l.pool_bitmap_blocks == 0 || l.pool_bitmap_blocks > POOL_BITMAP_BLOCKS ||
        SPACEMAN_XIDS + 40ull * l.pool_bitmap_blocks + 8ull * (l.cabs != 0 ? l.cabs : l.cibs) >
            BLOCK)
        die("the volume is too large");
    l.volumes = (uint32_t)((blocks + BLOCKS_PER_VOLUME - 1) / BLOCKS_PER_VOLUME);
    if (l.volumes > APFS_NX_MAX_FILE_SYSTEMS)
        l.volumes = APFS_NX_MAX_FILE_SYSTEMS;
    if (blocks >= 4ull * BLOCKS_PER_GIB)
        records = 8;
    else if (blocks >= BLOCKS_PER_GIB)
        records = 16;
    l.main_queue = queue_nodes(blocks, QUEUE_LEAF_RECORDS * records);
    l.pool_queue = queue_nodes(l.pool_blocks, QUEUE_LEAF_RECORDS * 8);
    l.volume_nodes = l.main_queue < VOLUME_NODES_MAX ? l.main_queue : VOLUME_NODES_MAX;
    objects = 3 + l.main_queue + l.pool_queue + VOLUME_TREES * l.volume_nodes * l.volumes;
    l.data = CHECKPOINTS * objects;
    l.descriptors = CHECKPOINTS * ((objects + MAP_OBJECTS - 1) / MAP_OBJECTS + 1);
    l.pool_bitmaps = 1 + (uint64_t)l.descriptors + l.data;
    l.pool = l.pool_bitmaps + (uint64_t)POOL_BITMAPS * l.pool_bitmap_blocks;
    l.content = l.pool + l.pool_blocks;
    return l;
}

struct spaceman_device {
    uint64_t blocks, chunks;
    uint32_t cibs, cabs;
    uint64_t free;
    uint32_t addresses, reserved;
    uint64_t reserved2;
};

struct spaceman_queue {
    uint64_t count, tree, oldest;
    uint16_t node_limit, pad[3];
    uint64_t reserved;
};

struct spaceman {
    struct apfs_obj_phys o;
    uint32_t block_size, blocks_per_chunk, chunks_per_cib, cibs_per_cab;
    struct spaceman_device devices[2];
    uint32_t flags, pool_multiplier;
    uint64_t pool_blocks;
    uint32_t pool_bitmap_size, pool_bitmap_count;
    uint64_t pool_bitmaps, pool, reserved, reserve_used;
    struct spaceman_queue queues[3];
    uint16_t pool_free_head, pool_free_tail;
    uint32_t pool_xids, pool_current, pool_next, version, size;
};
_Static_assert(offsetof(struct spaceman, queues) == 200 && offsetof(struct spaceman, size) == 340,
               "the space manager's layout");

struct cib {
    struct apfs_obj_phys o;
    uint32_t index, count;
    struct chunk {
        uint64_t xid, address;
        uint32_t blocks, free;
        uint64_t bitmap;
    } chunks[CHUNKS_PER_CIB];
};
_Static_assert(sizeof(struct cib) <= BLOCK, "a chunk information block");

static int image = -1;
static const char *image_path;

static void write_at(const void *data, size_t length, uint64_t block)
{
    size_t done = 0;

    while (done < length) {
        const ssize_t n =
            pwrite(image, (const char *)data + done, length - done, (off_t)(block * BLOCK + done));

        if (n <= 0)
            die("%s: %s", image_path, n == 0 ? "no space" : strerror(errno));
        done += (size_t)n;
    }
}

static void set_bits(unsigned char *bits, uint64_t count)
{
    memset(bits, 0xff, count / 8);
    if (count % 8 != 0)
        bits[count / 8] = (unsigned char)((1u << count % 8) - 1);
}

struct sm_cab {
    uint32_t index;
    uint32_t count;
    uint64_t entries[CIBS_PER_CAB];
};

_Static_assert(sizeof(struct apfs_obj_phys) + sizeof(struct sm_cab) == BLOCK,
               "a chunk address block");

/* Every block before `used` is in use, and none after it. */
static void write_space(const struct layout *l, uint64_t used)
{
    static union {
        struct spaceman s;
        unsigned char bytes[BLOCK];
    } u;
    static unsigned char bits[BLOCK];
    static unsigned char poolbits[BLOCK * POOL_BITMAP_BLOCKS];
    struct spaceman *s = &u.s;
    const uint32_t sblocks = l->pool_bitmap_blocks;
    const uint32_t slots = POOL_BITMAPS * sblocks;
    const uint64_t xo = SPACEMAN_XIDS;
    const uint64_t bo = xo + 8ull * sblocks;
    const uint64_t no = bo + ((2ull * sblocks + 7u) & ~7ull);
    const uint64_t ao = no + 32ull * sblocks;
    uint64_t *addresses = (uint64_t *)(u.bytes + ao);
    uint16_t *next = (uint16_t *)(u.bytes + no);
    const uint64_t used_chunks = (used + BLOCKS_PER_CHUNK - 1) / BLOCKS_PER_CHUNK;
    const uint64_t pool_used = (uint64_t)l->cibs + l->cabs + used_chunks;

    memset(&u, 0, sizeof(u));
    s->block_size = BLOCK;
    s->blocks_per_chunk = BLOCKS_PER_CHUNK;
    s->chunks_per_cib = CHUNKS_PER_CIB;
    s->cibs_per_cab = CIBS_PER_CAB;
    s->devices[0] = (struct spaceman_device){l->blocks,        l->chunks,    l->cibs, l->cabs,
                                             l->blocks - used, (uint32_t)ao, 0,       0};
    s->devices[1].addresses = (uint32_t)(ao + 8ull * (l->cabs != 0 ? l->cabs : l->cibs));
    s->flags = 1; /* SM_FLAG_VERSIONED */
    s->pool_multiplier = POOL_BITMAPS;
    s->pool_blocks = l->pool_blocks;
    s->pool_bitmap_size = sblocks;
    s->pool_bitmap_count = slots;
    s->pool_bitmaps = l->pool_bitmaps;
    s->pool = l->pool;
    s->queues[0].tree = POOL_QUEUE_OID;
    s->queues[0].node_limit = (uint16_t)l->pool_queue;
    s->queues[1].tree = MAIN_QUEUE_OID;
    s->queues[1].node_limit = (uint16_t)l->main_queue;
    s->pool_xids = (uint32_t)xo;
    s->pool_current = (uint32_t)bo;
    s->pool_next = (uint32_t)no;
    s->version = 1;
    s->size = SPACEMAN_XIDS;
    /* The first bitmap is the current one; the others are a list, first to last. */
    for (uint32_t k = 0; k < sblocks; k++) {
        *(uint64_t *)(u.bytes + xo + 8ull * k) = XID;
        *(uint16_t *)(u.bytes + bo + 2ull * k) = (uint16_t)k;
    }
    s->pool_free_head = (uint16_t)sblocks;
    s->pool_free_tail = (uint16_t)(slots - 1u);
    for (uint32_t i = 0; i < slots; i++)
        next[i] = (uint16_t)(i < sblocks || i == slots - 1u ? NONE : i + 1u);

    for (uint32_t c = 0; c < l->cibs; c++) {
        union {
            struct cib c;
            unsigned char bytes[BLOCK];
        } block;

        memset(&block, 0, sizeof(block));
        block.c.index = c;
        for (uint64_t chunk = (uint64_t)c * CHUNKS_PER_CIB;
             chunk < l->chunks && block.c.count < CHUNKS_PER_CIB; chunk++) {
            struct chunk *info = &block.c.chunks[block.c.count++];
            uint64_t taken = 0;

            info->xid = XID;
            info->address = chunk * BLOCKS_PER_CHUNK;
            info->blocks =
                (uint32_t)(l->blocks - info->address < BLOCKS_PER_CHUNK ? l->blocks - info->address
                                                                        : BLOCKS_PER_CHUNK);
            if (chunk < used_chunks) {
                taken = used - info->address < info->blocks ? used - info->address : info->blocks;
                info->bitmap = l->pool + l->cibs + l->cabs + chunk;
                memset(bits, 0, sizeof(bits));
                set_bits(bits, taken);
                write_at(bits, BLOCK, info->bitmap);
            }
            info->free = info->blocks - (uint32_t)taken;
        }
        if (l->cabs == 0)
            addresses[c] = l->pool + c;
        seal(&block, l->pool + c, APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CIB, 0);
        write_at(&block, BLOCK, l->pool + c);
    }
    for (uint32_t cab = 0; cab < l->cabs; cab++) {
        union {
            struct {
                struct apfs_obj_phys o;
                struct sm_cab c;
            } cab;
            unsigned char bytes[BLOCK];
        } block;
        const uint32_t first = cab * CIBS_PER_CAB;
        const uint32_t n = l->cibs - first < CIBS_PER_CAB ? l->cibs - first : CIBS_PER_CAB;

        memset(&block, 0, sizeof(block));
        block.cab.c.index = cab;
        block.cab.c.count = n;
        for (uint32_t k = 0; k < n; k++)
            block.cab.c.entries[k] = l->pool + first + k;
        addresses[cab] = l->pool + l->cibs + cab;
        seal(&block, l->pool + l->cibs + cab, APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CAB, 0);
        write_at(&block, BLOCK, l->pool + l->cibs + cab);
    }
    memset(poolbits, 0, (size_t)sblocks * BLOCK);
    for (uint64_t i = 0; i < pool_used; i++)
        poolbits[i / 8] |= (unsigned char)(1u << (i % 8));
    for (uint32_t k = 0; k < sblocks; k++)
        write_at(poolbits + (size_t)k * BLOCK, BLOCK, l->pool_bitmaps + k);
    seal(&u, SPACEMAN_OID, APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN, 0);
    write_at(&u, BLOCK, 1 + (uint64_t)l->descriptors);
}

static void write_checkpoint(const struct layout *l, const struct metadata *m, uint64_t map)
{
    static const struct tree_kind queue = {APFS_OBJ_EPHEMERAL,
                                           TYPE_FREE_QUEUE,
                                           APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_ALLOW_GHOSTS |
                                               APFS_BTREE_EPHEMERAL,
                                           16,
                                           8,
                                           0};
    static const struct {
        uint32_t type, subtype;
        uint64_t oid;
    } objects[] = {
        {APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN, 0, SPACEMAN_OID},
        {APFS_OBJ_EPHEMERAL | TYPE_REAPER, 0, REAPER_OID},
        {APFS_OBJ_EPHEMERAL | APFS_TYPE_BTREE, TYPE_FREE_QUEUE, POOL_QUEUE_OID},
        {APFS_OBJ_EPHEMERAL | APFS_TYPE_BTREE, TYPE_FREE_QUEUE, MAIN_QUEUE_OID},
    };
    const uint32_t object_count = sizeof(objects) / sizeof(objects[0]);
    const uint64_t data = 1 + (uint64_t)l->descriptors;
    struct metadata q = {.blocks = NULL};
    const struct records none = {NULL, 0};
    union {
        struct apfs_nx_superblock s;
        struct {
            struct apfs_checkpoint_map_phys head;
            struct apfs_checkpoint_mapping list[4];
        } map;
        struct {
            struct apfs_obj_phys o;
            uint64_t next, completed, head, tail;
            uint32_t flags, list_size, type, subtype;
            uint64_t volume, oid, xid;
            uint32_t object_flags, buffer_size;
        } reaper;
        unsigned char bytes[BLOCK];
    } b;

    memset(&b, 0, sizeof(b));
    b.reaper.next = 1;
    b.reaper.flags = 1; /* NR_BHM_FLAG */
    b.reaper.buffer_size = BLOCK - sizeof(b.reaper);
    seal(&b, REAPER_OID, objects[1].type, 0);
    write_at(&b, BLOCK, data + 1);

    write_tree(&q, &queue, &none);
    for (uint32_t i = 2; i < object_count; i++) {
        seal(q.blocks, objects[i].oid, objects[i].type, objects[i].subtype);
        write_at(q.blocks, BLOCK, data + i);
    }
    free(q.blocks);

    memset(&b, 0, sizeof(b));
    b.map.head.cpm_flags = APFS_CHECKPOINT_MAP_LAST;
    b.map.head.cpm_count = object_count;
    for (uint32_t i = 0; i < object_count; i++) {
        b.map.list[i] = (struct apfs_checkpoint_mapping){
            objects[i].type, objects[i].subtype, BLOCK, 0, 0, objects[i].oid, data + i};
    }
    seal(&b, 1, APFS_OBJ_PHYSICAL | APFS_TYPE_CHECKPOINT_MAP, 0);
    write_at(&b, BLOCK, 1);

    memset(&b, 0, sizeof(b));
    b.s.nx_magic = APFS_NX_MAGIC_DISK;
    b.s.nx_block_size = BLOCK;
    b.s.nx_block_count = l->blocks;
    b.s.nx_incompatible_features = APFS_NX_INCOMPAT_VERSION2;
    make_uuid(b.s.nx_uuid, m, 2);
    b.s.nx_next_oid = m->next_oid;
    b.s.nx_next_xid = XID + 1;
    b.s.nx_xp_desc_blocks = l->descriptors;
    b.s.nx_xp_data_blocks = l->data;
    b.s.nx_xp_desc_base = 1;
    b.s.nx_xp_data_base = data;
    b.s.nx_xp_desc_next = 2;
    b.s.nx_xp_data_next = object_count;
    b.s.nx_xp_desc_len = 2;
    b.s.nx_xp_data_len = object_count;
    b.s.nx_spaceman_oid = SPACEMAN_OID;
    b.s.nx_omap_oid = map;
    b.s.nx_reaper_oid = REAPER_OID;
    b.s.nx_max_file_systems = l->volumes;
    b.s.nx_fs_oid[0] = VOLUME_OID;
    /* The least room for checkpoint data, the structures a volume may have there, version 1. */
    b.s.nx_ephemeral_info[0] = (uint64_t)l->volume_nodes << 32 | 4u << 16 | 1;
    seal(&b, APFS_OID_NX_SUPERBLOCK, APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK, 0);
    write_at(&b, BLOCK, 2);
    write_at(&b, BLOCK, 0);
}

/* Reads the next bytes of a file, no more than one block. */
static void read_block(int from, const char *path, unsigned char block[BLOCK], size_t length)
{
    size_t have = 0;

    while (have < length && have < BLOCK) {
        const size_t left = length - have;
        const size_t space = BLOCK - have;
        const ssize_t got = read(from, block + have, left < space ? left : space);

        if (got <= 0)
            die("%s: %s", path, got == 0 ? "it shrank" : strerror(errno));
        have += (size_t)got;
    }
}

static void copy_contents(const struct layout *l)
{
    const size_t room = 256 * BLOCK;
    unsigned char *buffer = malloc(room);

    if (buffer == NULL)
        die("out of memory");
    for (size_t i = 0; i < node_count; i++) {
        const struct node *n = &nodes[i];
        uint64_t done = 0;
        int from;

        if (n->packing == DECMPFS_IN_FORK) {
            const size_t whole = round_up(n->packed_size, BLOCK);
            unsigned char *fork = calloc(1, whole);

            if (fork == NULL)
                die("out of memory");
            memcpy(fork, n->packed, n->packed_size);
            content_sum = content_sum * 31 + apfs_fletcher64(fork, whole);
            write_at(fork, whole, l->content + n->start);
            free(fork);
        }
        if (stored_size(n) == 0 || n->packing != 0)
            continue;
        from = open(n->path, O_RDONLY);
        if (from < 0)
            die("%s: %s", n->path, strerror(errno));
        while (done < n->size) {
            const size_t want = n->size - done < room ? (size_t)(n->size - done) : room;
            const size_t whole = round_up(want, BLOCK);

            for (size_t at = 0; at < want; at += BLOCK)
                read_block(from, n->path, buffer + at, want - at < BLOCK ? want - at : BLOCK);
            memset(buffer + want, 0, whole - want);
            content_sum = content_sum * 31 + apfs_fletcher64(buffer, whole);
            write_at(buffer, whole, l->content + n->start + done / BLOCK);
            done += want;
        }
        close(from);
    }
    free(buffer);
}

int main(int argc, char **argv)
{
    const char *name = "GRAPHYX";
    const char *epoch = getenv("SOURCE_DATE_EPOCH");
    uint64_t mebibytes = 0;
    int fold = 1;
    int option;
    char *end = "";
    struct stat st;
    struct metadata m = {.next_oid = FIRST_NODE_OID};
    struct layout l;
    uint64_t metadata_blocks;
    uint64_t map;

    while ((option = getopt(argc, argv, "cn:s:z")) != -1) {
        switch (option) {
        case 'c':
            fold = 0;
            break;
        case 'n':
            name = optarg;
            break;
        case 's':
            mebibytes = strtoull(optarg, &end, 10);
            if (*end != 0 || mebibytes == 0 || mebibytes > UINT32_MAX)
                die("%s: not a size in mebibytes", optarg);
            if (mebibytes < MIN_MEBIBYTES)
                die("a container takes at least %d MiB", MIN_MEBIBYTES);
            break;
        case 'z':
            compress = 1;
            break;
        default:
            optind = argc;
            break;
        }
    }
    if (argc - optind != 2) {
        fputs("usage: mkapfs [-cz] [-n name] [-s mebibytes] <directory> <image>\n", stderr);
        return 2;
    }
    if (*name == 0 || strlen(name) >= sizeof(((struct apfs_apfs_superblock *)0)->apfs_volname))
        die("the volume's name is empty or too long");
    if (epoch != NULL) {
        const uint64_t seconds = strtoull(epoch, &end, 10);

        if (*epoch < '0' || *epoch > '9' || *end != 0 || seconds > UINT64_MAX / 1000000000u)
            die("SOURCE_DATE_EPOCH is not a number of seconds");
        time_limit = seconds * 1000000000u;
    }

    if (stat(argv[optind], &st) != 0)
        die("%s: %s", argv[optind], strerror(errno));
    if (!S_ISDIR(st.st_mode))
        die("%s: not a directory", argv[optind]);
    add_node(argv[optind], &st);
    nodes[0].parent = ROOT_PARENT;
    nodes[0].name = "root";
    scan(0);

    /* The metadata takes as many blocks wherever it lies, so a first round measures it. */
    write_volume(&m, 0, name, fold);
    metadata_blocks = m.count;
    if (mebibytes == 0) {
        /* The fixed part grows with the size it is for. */
        mebibytes = MIN_MEBIBYTES - 1;
        do {
            l = lay_out(++mebibytes * 256);
        } while (l.content + content_blocks + metadata_blocks > l.blocks);
    }
    l = lay_out(mebibytes * 256);
    if (l.content + content_blocks + metadata_blocks > l.blocks)
        die("%s does not fit in %llu MiB", argv[optind], (unsigned long long)mebibytes);

    image_path = argv[optind + 1];
    image = open(image_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (image < 0 || ftruncate(image, (off_t)(l.blocks * BLOCK)) != 0)
        die("%s: %s", image_path, strerror(errno));
    copy_contents(&l);
    m.count = 0;
    m.next_oid = FIRST_NODE_OID;
    m.first = l.content + content_blocks;
    map = write_volume(&m, l.content, name, fold);
    if (m.count != metadata_blocks)
        die("the metadata changed its size");
    write_at(m.blocks, m.count * BLOCK, m.first);
    write_space(&l, m.first + m.count);
    write_checkpoint(&l, &m, map);
    free(m.blocks);
    if (close(image) != 0)
        die("%s: %s", image_path, strerror(errno));
    return 0;
}
