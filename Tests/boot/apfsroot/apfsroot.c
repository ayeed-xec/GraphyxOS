/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Checks apfs.kext from a program on the volume it mounted as root: names, attributes, contents
 * by read and by mapping, directories in small and large parts, paths, and that nothing can be
 * written. tree.c made the volume's files.
 *
 * It starts as init, on Tests/boot/t0/start.S, and prints a line per check. Then it restarts the
 * machine, which unmounts the volume with all that was read from it in the cache, or exits with 44
 * if a check failed.
 */

#include "pattern.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

extern long trap(long number, long a, long b, long c, long d, long e, long f);
extern long t0_write(int fd, const void *buf, unsigned long len);
extern long t0_open(const char *path, int flags, int mode);
int t0_main(long *stack);

/* bsd/kern/syscalls.master */
enum {
    SYS_read = 3,
    SYS_close = 6,
    SYS_link = 9,
    SYS_unlink = 10,
    SYS_chmod = 15,
    SYS_access = 33,
    SYS_reboot = 55,
    SYS_readlink = 58,
    SYS_msync = 65,
    SYS_munmap = 73,
    SYS_madvise = 75,
    SYS_fcntl = 92,
    SYS_rename = 128,
    SYS_mkdir = 136,
    SYS_pread = 153,
    SYS_pathconf = 191,
    SYS_mmap = 197,
    SYS_lseek = 199,
    SYS_getxattr = 234,
    SYS_listxattr = 240,
    SYS_stat64 = 338,
    SYS_lstat64 = 340,
    SYS_getdirentries64 = 344,
    SYS_statfs64 = 345,
    SYS_fsgetpath = 427,
    SYS_getattrlistbulk = 461,
};

/* errno(2) */
enum { NOENT = 2, NOTDIR = 20, ISDIR = 21, INVAL = 22, NXIO = 6, ROFS = 30, NOATTR = 93 };

struct times {
    long long seconds, nanoseconds;
};

struct file_status {
    int dev;
    u16 mode, nlink;
    u64 ino;
    u32 uid, gid;
    int rdev;
    struct times access, modify, change, birth;
    long long size, blocks;
    int block_size;
    u32 flags, generation;
    int spare;
    long long spares[2];
};
_Static_assert(sizeof(struct file_status) == 144, "struct stat");

struct volume_status {
    u32 block_size;
    int io_size;
    u64 blocks, free, available, files, free_files;
    int fsid[2];
    u32 owner, type, flags, subtype;
    char type_name[16], on[1024], from[1024];
    u32 more_flags, reserved[7];
};
_Static_assert(sizeof(struct volume_status) == 2168, "struct statfs");

struct entry {
    u64 ino, next;
    u16 length, name_length;
    u8 type;
    char name[];
};

struct wanted {
    u16 bitmaps, reserved;
    u32 common, volume, directory, file, fork;
};

static int failures;
static _Alignas(16) u8 buffer[300000];
static struct file_status st;
static struct volume_status volume;

static unsigned long length_of(const char *s)
{
    unsigned long n = 0;

    while (s[n] != 0)
        n++;
    return n;
}

static int same(const char *a, const char *b)
{
    while (*a != 0 && *a == *b)
        a++, b++;
    return *a == *b;
}

static void say(const char *s)
{
    t0_write(1, s, length_of(s));
}

static void say_number(long long n)
{
    char digits[24];
    int at = sizeof(digits) - 1;
    unsigned long long v = n < 0 ? 0ull - (unsigned long long)n : (unsigned long long)n;

    digits[at] = 0;
    do
        digits[--at] = (char)('0' + v % 10);
    while ((v /= 10) != 0);
    if (n < 0)
        digits[--at] = '-';
    say(digits + at);
}

static void check(const char *what, long long got, long long want)
{
    say("apfsroot: ");
    say(what);
    if (got == want) {
        say(": ok\n");
        return;
    }
    failures++;
    say(": FAILED, ");
    say_number(got);
    say(" and not ");
    say_number(want);
    say("\n");
}

static long call(int number, long a, long b, long c, long d)
{
    return trap(number, a, b, c, d, 0, 0);
}

#define P(pointer) ((long)(pointer))

static long open_path(const char *path)
{
    return t0_open(path, 0, 0);
}

static long status_of(const char *path)
{
    return call(SYS_lstat64, P(path), P(&st), 0, 0);
}

/* How many bytes are those of the pattern, from the first on. */
static long long matching(const u8 *data, unsigned long long at, long long length)
{
    long long n = 0;

    while (n < length && data[n] == pattern_byte(at + (unsigned long long)n))
        n++;
    return n;
}

static void check_volume(void)
{
    check("statfs", call(SYS_statfs64, P("/"), P(&volume), 0, 0), 0);
    check("the root is apfs", same(volume.type_name, "apfs"), 1);
    check("it is read-only", volume.flags & 1, 1);
    check("a block is 4096 bytes", volume.block_size, 4096);
    check("blocks are free, and not all", volume.free > 0 && volume.free < volume.blocks, 1);
    check("the root is inode 2", status_of("/") == 0 ? (long long)st.ino : -1, 2);
    check("a name has 255 bytes", call(SYS_pathconf, P("/"), 4, 0, 0), 255);
    check("names keep their case", call(SYS_pathconf, P("/"), 12, 0, 0), 1);
}

static void check_names(void)
{
    char path[1024];
    u64 mixed;
    long fd;

    check("stat of a file", status_of("/data/MixedCase"), 0);
    check("its size", st.size, PATTERN_SMALL);
    check("its mode", st.mode, 0100640);
    check("its owner", st.uid + st.gid, 0);
    check("its links", st.nlink, 1);
    check("its blocks", st.flags & 0x20 ? st.blocks > 0 : st.blocks, st.flags & 0x20 ? 1 : 16);
    check("it was born", st.birth.seconds > 0, 1);
    mixed = st.ino;
    check("its name in another case", status_of("/DATA/mixedcase"), 0);
    check("is the same file", (long long)st.ino, (long long)mixed);
    fd = open_path("/DATA/mixedcase");
    check("open by it", fd >= 0, 1);
    check("the path of the descriptor", call(SYS_fcntl, fd, 50, P(path), 0), 0);
    check("has the names on disk", same(path, "/data/MixedCase"), 1);
    call(SYS_close, fd, 0, 0, 0);
    check("a path from the number",
          call(SYS_fsgetpath, P(path), sizeof(path), P(volume.fsid), (long)mixed), 16);
    check("is the path", same(path, "/data/MixedCase"), 1);
    check("a missing name", status_of("/data/nothing"), -NOENT);
    check("and again, from the cache", status_of("/data/nothing"), -NOENT);
    check("a name below a file", status_of("/data/MixedCase/x"), -NOTDIR);
    check("dot-dot", status_of("/data/../many/../data/large"), 0);
    check("a file with two names", st.nlink, 2);
    say(st.flags & 0x20 ? "apfsroot: the files are compressed\n"
                        : "apfsroot: the files are stored as they are\n");
    mixed = st.ino;
    check("its other name", status_of("/data/second"), 0);
    check("is the same inode", (long long)st.ino, (long long)mixed);
    check("a directory's links", status_of("/many") == 0 ? st.nlink : -1, PATTERN_ENTRIES + 2);
    check("a directory's size", st.size, (PATTERN_ENTRIES + 2) * 32);
    check("a link's size", status_of("/data/pointer") == 0 ? st.size : -1, 17);
    check("its target's length", call(SYS_readlink, P("/data/pointer"), P(path), sizeof(path), 0),
          17);
    path[17] = 0;
    check("its target", same(path, "../data/MixedCase"), 1);
    check("through it", call(SYS_stat64, P("/data/pointer"), P(&st), 0, 0), 0);
    check("is the file", st.size, PATTERN_SMALL);
}

/*
 * Touches single pages of a file through a mapping, so that a read then finds a part of it there.
 * The kernel maps those pages with the ones it reads, and on arm64 they look modified after that.
 */
static void touch_pages(const char *path, unsigned long long size)
{
    const long fd = open_path(path);
    const long mapped = trap(SYS_mmap, 0, (long)size, 1, 2, fd, 0);
    long long good = 0;
    long long pages = 0;

    check("map a file nobody has read", mapped > 0, 1);
    if (mapped > 0) {
        check("for single pages", call(SYS_madvise, mapped, (long)size, 1, 0), 0);
        for (unsigned long long at = 100000; at < size; at += 200000, pages++)
            good += matching((const u8 *)mapped + at, at, 1);
        check("which are right", good, pages);
        call(SYS_munmap, mapped, (long)size, 0, 0);
    }
    call(SYS_close, fd, 0, 0, 0);
}

static void check_contents(void)
{
    static const long sizes[] = {1, 511, 4096, 4097, 65536, 299999};
    const long fd = open_path("/data/large");
    unsigned long long at = 0;
    long long good = 0;
    long mapped;
    long n;

    check("open", fd >= 0, 1);
    for (int i = 0; (n = call(SYS_read, fd, P(buffer), sizes[i % 6], 0)) > 0; i++) {
        good += matching(buffer, at, n);
        at += (unsigned long long)n;
    }
    check("read to the end", n, 0);
    check("reads give every byte", (long long)at, PATTERN_LARGE);
    check("and each is right", good, PATTERN_LARGE);
    n = call(SYS_pread, fd, P(buffer), 1000, 2000001);
    check("read in the middle", n == 1000 ? matching(buffer, 2000001, n) : n, 1000);
    check("read past the end", call(SYS_pread, fd, P(buffer), 10, PATTERN_LARGE + 5), 0);
    n = call(SYS_pread, fd, P(buffer), 1000, PATTERN_LARGE - 7);
    check("read over the end", n == 7 ? matching(buffer, PATTERN_LARGE - 7, n) : n, 7);
    check("the first hole is the end", call(SYS_lseek, fd, 0, 3, 0), PATTERN_LARGE);
    check("the first data", call(SYS_lseek, fd, 5, 4, 0), 5);
    check("no data after the end", call(SYS_lseek, fd, PATTERN_LARGE, 4, 0), -NXIO);

    /* The other name's vnode is this one's, so map a file nothing was read from as well. */
    mapped = trap(SYS_mmap, 0, PATTERN_LARGE, 1, 2, fd, 0);
    check("map", mapped > 0, 1);
    if (mapped > 0) {
        const u8 *bytes = (const u8 *)mapped;
        long long zeros = 0;

        check("the mapping is right", matching(bytes, 0, PATTERN_LARGE), PATTERN_LARGE);
        for (at = PATTERN_LARGE; at % 4096 != 0; at++)
            zeros += bytes[at] != 0;
        check("and zero after the end", zeros, 0);
        call(SYS_munmap, mapped, PATTERN_LARGE, 0, 0);
    }
    call(SYS_close, fd, 0, 0, 0);

    n = open_path("/data/MixedCase");
    mapped = trap(SYS_mmap, 0, PATTERN_SMALL, 1, 2, n, 0);
    check("a mapping that is not read first",
          mapped > 0 ? matching((const u8 *)mapped, 0, PATTERN_SMALL) : mapped, PATTERN_SMALL);
    call(SYS_close, n, 0, 0, 0);
    n = open_path("/data/empty");
    check("an empty file", call(SYS_read, n, P(buffer), 10, 0), 0);
    call(SYS_close, n, 0, 0, 0);
    n = open_path("/data");
    check("read of a directory", call(SYS_read, n, P(buffer), 10, 0), -ISDIR);
    call(SYS_close, n, 0, 0, 0);
}

/* Lists /many in parts of a size: each entry once, and the two that are always there. */
static void check_directory(const char *what, long size)
{
    const long fd = open_path("/many");
    long long sum = 0;
    long entries = 0;
    long dots = 0;
    long base = 0;
    long n;

    while ((n = call(SYS_getdirentries64, fd, P(buffer), size, P(&base))) > 0) {
        for (long at = 0; at < n;) {
            const struct entry *e = (const struct entry *)(const void *)(buffer + at);

            if (e->name[0] == '.') {
                dots += e->type == 4;
            }
            else {
                long number = 0;

                for (int i = 6; e->name[i] != 0; i++)
                    number = number * 10 + e->name[i] - '0';
                sum += number;
                entries += e->type == 8 && e->ino > 2;
            }
            at += e->length;
        }
    }
    check(what, n, 0);
    check("each entry", entries, PATTERN_ENTRIES);
    check("once", sum, (long long)PATTERN_ENTRIES * (PATTERN_ENTRIES + 1) / 2);
    check("dot and dot-dot", dots, 2);
    call(SYS_close, fd, 0, 0, 0);
}

static void check_bulk(void)
{
    /* ATTR_CMN_RETURNED_ATTRS, _NAME and _OBJTYPE */
    struct wanted wanted = {.bitmaps = 5, .common = 0x80000009u};
    const long fd = open_path("/many");
    long entries = 0;
    long n;

    while ((n = trap(SYS_getattrlistbulk, fd, P(&wanted), P(buffer), 65536, 0, 0)) > 0)
        entries += n;
    check("getattrlistbulk", n, 0);
    check("has each entry", entries, PATTERN_ENTRIES);
    call(SYS_close, fd, 0, 0, 0);
}

static void check_refusals(void)
{
    check("no attributes", trap(SYS_listxattr, P("/data/MixedCase"), P(buffer), 1000, 0, 0, 0), 0);
    check("nor one by name",
          trap(SYS_getxattr, P("/data/MixedCase"), P("a.b"), P(buffer), 1000, 0, 0), -NOATTR);
    check("the target of a link is not one",
          trap(SYS_getxattr, P("/data/pointer"), P("com.apple.fs.symlink"), P(buffer), 1000, 0, 1),
          -NOATTR);
    check("open to write", t0_open("/data/large", 1, 0), -ROFS);
    check("create", t0_open("/data/new", 0x201, 0644), -ROFS);
    check("make a directory", call(SYS_mkdir, P("/new"), 0755, 0, 0), -ROFS);
    check("remove", call(SYS_unlink, P("/data/large"), 0, 0, 0), -ROFS);
    check("rename", call(SYS_rename, P("/data/large"), P("/data/new"), 0, 0), -ROFS);
    check("link", call(SYS_link, P("/data/large"), P("/data/new"), 0, 0), -ROFS);
    check("change a mode", call(SYS_chmod, P("/data/large"), 0600, 0, 0), -ROFS);
    check("the files are still there", status_of("/data/large"), 0);
}

/* A sync of what was read, of which some looks modified, has to end and leave the contents. */
static void check_cache(void)
{
    const long fd = open_path("/data/large");
    const long mapped = trap(SYS_mmap, 0, PATTERN_LARGE, 1, 2, fd, 0);
    long long good = 0;
    long long at = 0;
    long n;

    check("map what was read", mapped > 0, 1);
    if (mapped > 0) {
        /* MS_SYNC and MS_INVALIDATE */
        check("sync it", call(SYS_msync, mapped, PATTERN_LARGE, 0x12, 0), 0);
        call(SYS_munmap, mapped, PATTERN_LARGE, 0, 0);
    }
    while ((n = call(SYS_read, fd, P(buffer), sizeof(buffer), 0)) > 0) {
        good += matching(buffer, (unsigned long long)at, n);
        at += n;
    }
    check("read it again", n, 0);
    check("each byte is right", good, PATTERN_LARGE);
    call(SYS_close, fd, 0, 0, 0);
}

int t0_main(long *stack)
{
    (void)stack;
    if (t0_open("/dev/console", 2, 0) != 0 || t0_open("/dev/console", 2, 0) != 1 ||
        t0_open("/dev/console", 2, 0) != 2)
        return 43;
    say("apfsroot: begin\n");
    check_volume();
    check_names();
    touch_pages("/data/large", PATTERN_LARGE);
    check_contents();
    check_directory("a directory in small parts", 1100);
    check_directory("a directory in large parts", 262144);
    check_bulk();
    check_refusals();
    check_cache();
    say(failures == 0 ? "apfsroot: all checks passed\n" : "apfsroot: some checks failed\n");
    say("apfsroot: done\n");
    if (failures == 0)
        call(SYS_reboot, 0, 0, 0, 0);
    return 44;
}
