/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Writes to an APFS volume, over four restarts and a power cut (Tests/boot/smoke-apfs-write.sh).
 *
 * It is /sbin/launchd on a volume in the first partition of the disk and mounts that of the second
 * in /mnt. A file there tells it which start this is:
 *
 * 1. Every operation is tried, files are made to be kept, and the machine is shut down.
 * 2. The files are all there. Processes work on the same names at once, and others write until
 *    the machine loses its power.
 * 3. What was synced before that is there, what is there is whole, and nothing else is.
 * 4. The disk does not take the block that an unmount writes last: the unmount says so, and the
 *    volume is there still.
 * 5. The disk fails every flush: the volume says so, and stops where its last checkpoint is.
 *
 * It runs on Tests/boot/t0/start.S, prints a line per check and exits 42, or 44 if one failed.
 *
 * With ON_MACOS it is a program for a Mac that checks what is on the volume in the current folder:
 * xnu's calls are the same there, so nothing else has to be told what the files hold.
 */

#include "system.h"

int t0_main(long *stack);

#define DEVICE "/dev/disk0s2"
#define SHORT "/dev/disk0s3" /* it has half of the blocks that its container counts */
#ifdef ON_MACOS
#define VOLUME "."
#else
#define VOLUME "/mnt"
#endif

static int failures;
static _Alignas(16384) u8 buffer[MIB + 16384];
static struct file_status st;
static struct volume_status volume;

/* The compiler calls these even where there is no library. */
void *memcpy(void *to, const void *from, unsigned long n);
void *memset(void *to, int c, unsigned long n);

void *memcpy(void *to, const void *from, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++)
        ((u8 *)to)[i] = ((const u8 *)from)[i];
    return to;
}

void *memset(void *to, int c, unsigned long n)
{
    for (unsigned long i = 0; i < n; i++)
        ((u8 *)to)[i] = (u8)c;
    return to;
}

/* ---- Printing and small things ---- */

static unsigned long length_of(const char *s)
{
    unsigned long n = 0;

    while (s[n] != 0)
        n++;
    return n;
}

static void say(const char *s)
{
    t0_write(1, s, length_of(s));
}

static char *number(char *to, u64 v)
{
    char digits[24];
    int at = 0;

    do
        digits[at++] = (char)('0' + v % 10);
    while ((v /= 10) != 0);
    while (at > 0)
        *to++ = digits[--at];
    *to = 0;
    return to;
}

static void say_number(long long n)
{
    char text[24];

    if (n < 0)
        say("-");
    number(text, n < 0 ? 0ull - (u64)n : (u64)n);
    say(text);
}

static void check(const char *what, long long got, long long want)
{
    if (got == want) {
        say("apfswrite: ");
        say(what);
        say(": ok\n");
        return;
    }
    failures++;
    say("apfswrite: ");
    say(what);
    say(": FAILED, ");
    say_number(got);
    say(" instead of ");
    say_number(want);
    say("\n");
}

static u64 microseconds(void)
{
    long now[2] = {0, 0};

    trap(SYS_gettimeofday, P(now), 0, 0, 0, 0, 0);
    return (u64)now[0] * 1000000 + (u32)now[1];
}

static void rest(long us)
{
    long time[2] = {us / 1000000, us % 1000000};

    trap(SYS_select, 0, 0, 0, 0, P(time), 0);
}

/* A name out of a folder, a word and a number. */
static const char *path(char *to, const char *folder, const char *word, u64 n)
{
    char *p = to;

    while (*folder != 0)
        *p++ = *folder++;
    while (*word != 0)
        *p++ = *word++;
    number(p, n);
    return to;
}

/* ---- Files ---- */

/* The byte of a file: of which one, and at which place. No two blocks are alike. */
static u64 word_of(u64 file, u64 at)
{
    u64 x = (at / 8 + 1) * 0x9e3779b97f4a7c15ull + file * 0xbf58476d1ce4e5b9ull;

    x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
    return x ^ x >> 31;
}

static u8 byte_of(u64 file, u64 at)
{
    return (u8)(word_of(file, at) >> 8 * (at & 7));
}

struct anywhere {
    u64 word;
} __attribute__((packed));

static void fill(u8 *p, u64 file, u64 at, u64 size)
{
    u64 i = 0;

    for (; at % 8 == 0 && size - i >= 8; i += 8)
        ((struct anywhere *)(void *)(p + i))->word = word_of(file, at + i);
    for (; i < size; i++)
        p[i] = byte_of(file, at + i);
}

static u64 differences(const u8 *p, u64 file, u64 at, u64 size)
{
    u64 wrong = 0;
    u64 i = 0;

    for (; at % 8 == 0 && size - i >= 8; i += 8)
        wrong += ((const struct anywhere *)(const void *)(p + i))->word != word_of(file, at + i);
    for (; i < size; i++)
        wrong += p[i] != byte_of(file, at + i);
    return wrong;
}

static u64 not_zero(const u8 *p, u64 size)
{
    u64 wrong = 0;

    for (u64 i = 0; i < size; i++)
        wrong += p[i] != 0;
    return wrong;
}

static long open_file(const char *name, int flags)
{
    return t0_open(name, flags, 0644);
}

static void close_file(long fd)
{
    trap(SYS_close, fd, 0, 0, 0, 0, 0);
}

static long write_at(long fd, const void *from, u64 size, u64 at)
{
    return trap(SYS_pwrite, fd, P(from), (long)size, (long)at, 0, 0);
}

static long read_at(long fd, void *to, u64 size, u64 at)
{
    return trap(SYS_pread, fd, P(to), (long)size, (long)at, 0, 0);
}

static long control(long fd, int command, const void *argument)
{
    return trap(SYS_fcntl, fd, command, P(argument), 0, 0, 0);
}

static long get_status(const char *name)
{
    return trap(SYS_lstat64, P(name), P(&st), 0, 0, 0, 0);
}

static long call1(long what, const char *name)
{
    return trap(what, P(name), 0, 0, 0, 0, 0);
}

static long call2(long what, const char *name, const void *other)
{
    return trap(what, P(name), P(other), 0, 0, 0, 0);
}

static long rename_with(const char *from, const char *to, int flags)
{
    return trap(SYS_renameatx_np, -2, P(from), -2, P(to), flags, 0);
}

/* The bytes `from` to `to` of a file. 0, or what went wrong. */
static long write_range(long fd, u64 file, u64 from, u64 to, u64 step)
{
    while (from < to) {
        const u64 n = to - from < step ? to - from : step;
        long got;

        fill(buffer, file, from, n);
        got = write_at(fd, buffer, n, from);
        if (got != (long)n)
            return got < 0 ? got : -1000;
        from += n;
    }
    return 0;
}

/* How many bytes or words of a range are not what write_range wrote, or less than 0. */
static long read_range(long fd, u64 file, u64 from, u64 to)
{
    u64 wrong = 0;

    while (from < to) {
        const u64 n = to - from < MIB ? to - from : MIB;
        const long got = read_at(fd, buffer, n, from);

        if (got != (long)n)
            return got < 0 ? got : -1000;
        wrong += differences(buffer, file, from, n);
        from += n;
    }
    return (long)wrong;
}

static long make_file(const char *name, u64 file, u64 size)
{
    const long fd = open_file(name, O_RDWR | O_CREAT | O_TRUNC);
    long error;

    if (fd < 0)
        return fd;
    error = write_range(fd, file, 0, size, MIB);
    close_file(fd);
    return error;
}

/* Whether a file has a size and is all as make_file wrote it. */
static long check_file(const char *name, u64 file, u64 size)
{
    const long fd = open_file(name, O_RDONLY);
    long wrong;

    if (fd < 0)
        return fd;
    wrong = trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    if (wrong == 0)
        wrong = (u64)st.size != size ? -2000 : read_range(fd, file, 0, size);
    close_file(fd);
    return wrong;
}

/* The names in a folder without "." and "..", or an error. */
static long count_names(const char *name)
{
    const long fd = open_file(name, O_RDONLY);
    long long base = 0;
    long names = 0;
    long got;

    if (fd < 0)
        return fd;
    while ((got = trap(SYS_getdirentries64, fd, P(buffer), 65536, P(&base), 0, 0)) > 0) {
        for (long at = 0; at < got;) {
            const struct entry *e = (const struct entry *)(const void *)(buffer + at);

            names += !(e->name[0] == '.' &&
                       (e->name_length == 1 || (e->name[1] == '.' && e->name_length == 2)));
            at += e->length;
        }
    }
    close_file(fd);
    return got < 0 ? got : names;
}

static long mount_device(const char *device, int flags)
{
    return trap(SYS_mount, P("apfs"), P(VOLUME), flags, P(&device), 0, 0);
}

static long mount_volume(int flags)
{
    return mount_device(DEVICE, flags);
}

static long unmount_volume(void)
{
    return trap(SYS_unmount, P(VOLUME), 0, 0, 0, 0, 0);
}

static u64 free_blocks(void)
{
    call2(SYS_statfs64, VOLUME, &volume);
    return volume.free;
}

/* ---- Processes ---- */

/* Runs a function in processes of its own at the same time, and adds up what they return. */
static long in_parallel(int count, long (*work)(int))
{
    long failed = 0;

    for (int i = 0; i < count; i++) {
        const long parent = trap(SYS_getpid, 0, 0, 0, 0, 0, 0);
        const long child = trap(SYS_fork, 0, 0, 0, 0, 0, 0);

        if (child < 0)
            return child;
        /* A child without a library around the call gets its own number here as well. */
        if (trap(SYS_getpid, 0, 0, 0, 0, 0, 0) != parent) {
            const long wrong = work(i);

            if (wrong != 0) {
                say("apfswrite: process ");
                say_number(i);
                say(": ");
                say_number(wrong);
                say("\n");
            }
            trap(SYS_exit, wrong != 0, 0, 0, 0, 0, 0);
        }
    }
    for (int i = 0; i < count; i++) {
        int status = 0;

        if (trap(SYS_wait4, -1, P(&status), 0, 0, 0, 0) < 0 || status != 0)
            failed++;
    }
    return failed;
}

/* ---- The first start: every operation ---- */

static void check_contents(void)
{
    const u64 size = 3 * MIB + 5000;
    long fd = open_file(VOLUME "/contents", O_RDWR | O_CREAT | O_EXCL);
    long at;
    u8 *map;

    check("a file is made", fd >= 0, 1);
    check("that name is taken now", open_file(VOLUME "/contents", O_RDWR | O_CREAT | O_EXCL),
          -EXIST);
    check("it is written", write_range(fd, 1, 0, size, 70001), 0);
    check("and read back", read_range(fd, 1, 0, size), 0);
    check("a part is written over", write_range(fd, 2, 100001, 250003, 9001), 0);
    check("fsync", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    check("before the part", read_range(fd, 1, 0, 100001), 0);
    check("the part", read_range(fd, 2, 100001, 250003), 0);
    check("behind it", read_range(fd, 1, 250003, size), 0);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("its size", st.size, (long long)size);
    check("its blocks", st.blocks, (long long)((size + 4095) / 4096 * 8));

    check("it is made shorter", trap(SYS_ftruncate, fd, 10001, 0, 0, 0, 0), 0);
    check("and longer", trap(SYS_ftruncate, fd, 200000, 0, 0, 0, 0), 0);
    check("what was kept", read_range(fd, 1, 0, 10001), 0);
    check("all of the rest is read", read_at(fd, buffer, MIB, 10001), 200000 - 10001);
    check("and is zeros", (long long)not_zero(buffer, 200000 - 10001), 0);
    check("a write far behind the end", write_range(fd, 1, 5 * MIB + 3, 5 * MIB + 9000, MIB), 0);
    check("there is a gap", read_at(fd, buffer, MIB, 2 * MIB), (long long)MIB);
    check("that is zeros", (long long)not_zero(buffer, MIB), 0);
    check("F_FULLFSYNC", control(fd, F_FULLFSYNC, 0), 0);
    check("F_BARRIERFSYNC", control(fd, F_BARRIERFSYNC, 0), 0);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("a gap has no blocks", st.blocks < 1000, 1);
    at = trap(SYS_lseek, fd, 100000, 3, 0, 0, 0); /* SEEK_HOLE */
    check("SEEK_HOLE", at >= 10001 && at <= 100000, 1);
    at = trap(SYS_lseek, fd, 100000, 4, 0, 0, 0); /* SEEK_DATA */
    check("SEEK_DATA", at, (long long)(5 * MIB));
    check("SEEK_DATA behind the end", trap(SYS_lseek, fd, 6 * MIB, 4, 0, 0, 0), -NXIO);
    close_file(fd);

    fd = open_file(VOLUME "/contents", O_WRONLY | O_APPEND);
    fill(buffer, 1, 5 * MIB + 9000, 100);
    check("O_APPEND", t0_write((int)fd, buffer, 100), 100);
    close_file(fd);
    fd = open_file(VOLUME "/contents", O_RDWR);
    check("the end is what was added", read_range(fd, 1, 5 * MIB + 3, 5 * MIB + 9100), 0);

    /* Through a mapping, and seen by both sides. */
    check("another size", trap(SYS_ftruncate, fd, 300000, 0, 0, 0, 0), 0);
    map = (u8 *)trap(SYS_mmap, 0, 300000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    check("the file is mapped", P(map) > 0 && P(map) % 4096 == 0, 1);
    if (P(map) > 0) {
        fill(map, 3, 0, 300000);
        check("read sees the mapping", read_range(fd, 3, 0, 300000), 0);
        check("a write from a mapping of the file itself", write_at(fd, map + 4096, 100000, 8),
              100000);
        check("the mapping sees it", (long long)differences(map + 8, 3, 4096, 100000), 0);
        fill(map, 3, 0, 300000);
        check("msync", trap(SYS_msync, P(map), 300000, MS_SYNC, 0, 0, 0), 0);
        check("it is unmapped", trap(SYS_munmap, P(map), 300000, 0, 0, 0, 0), 0);
    }
    close_file(fd);
    check("the file has what the mapping wrote", check_file(VOLUME "/contents", 3, 300000), 0);
    fd = open_file(VOLUME "/contents", O_RDWR);
    control(fd, F_NOCACHE, (const void *)1);
    check("a write past the cache", write_range(fd, 4, 0, MIB, 65536), 0);
    check("a read past it", read_range(fd, 4, 0, MIB), 0);
    close_file(fd);
    check("the file goes", call1(SYS_unlink, VOLUME "/contents"), 0);
    check("and is gone", get_status(VOLUME "/contents"), -NOENT);
}

static long bad_memory;

/* In a process of its own, which is not root's after this. */
static long writes_as_the_owner(int me)
{
    long fd;
    long got;

    (void)me;
    if (trap(SYS_setuid, 501, 0, 0, 0, 0, 0) != 0)
        return 1;
    fd = open_file(VOLUME "/sparse", O_RDWR);
    got = write_at(fd, (const void *)bad_memory, MIB, 0);
    return got == 65536 || got == -FAULT ? 0 : 2;
}

/* A write whose memory ends early takes no blocks for what it did not write. */
static void check_bad_memory(void)
{
    static const long when[4] = {1000000000, 0, 1000000000, 0};
    const long fd = open_file(VOLUME "/sparse", O_RDWR | O_CREAT);
    const long at =
        trap(SYS_mmap, 0, 131072, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    long got;

    check("a file that is all hole", trap(SYS_ftruncate, fd, 64 * MIB, 0, 0, 0, 0), 0);
    fill((u8 *)at, 7, 0, 65536);
    trap(SYS_munmap, at + 65536, 65536, 0, 0, 0, 0);
    call2(SYS_utimes, VOLUME "/sparse", when);
    got = write_at(fd, (const void *)at, MIB, 0);
    check("a write from memory that ends", got == 65536 || got == -FAULT, 1);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("takes no blocks for the rest", st.blocks <= 65536 / 512, 1);
    if (read_at(fd, buffer, 65536, 0) == 65536 && not_zero(buffer, 65536) != 0)
        check("and what it reached is a change", st.modify.seconds > when[0], 1);
    if (got > 0)
        check("and has what was there", read_range(fd, 7, 0, (u64)got), 0);
    /* The bytes that it reached are in a program then, which nobody may run as another for it. */
    bad_memory = at;
    trap(SYS_chown, P(VOLUME "/sparse"), 501, 20, 0, 0, 0);
    check("a program that runs as its owner", call2(SYS_chmod, VOLUME "/sparse", (void *)06755), 0);
    check("is written to the same way", in_parallel(1, writes_as_the_owner), 0);
    check("and does not run so any more", get_status(VOLUME "/sparse") == 0 ? st.mode : 0, 0100755);
    trap(SYS_munmap, at, 65536, 0, 0, 0, 0);
    close_file(fd);
    check("that file goes", call1(SYS_unlink, VOLUME "/sparse"), 0);
}

/* fsync_volume_np(3) */
static long sync_volume(const char *name)
{
    u32 how = FSCTL_SYNC_FULLSYNC | FSCTL_SYNC_WAIT;

    return trap(SYS_fsctl, P(name), FSCTL_SYNC_VOLUME, P(&how), 0, 0, 0);
}

static long remount(void)
{
    const long error = unmount_volume();

    return error != 0 ? error : mount_volume(0);
}

/*
 * A file that leaves memory with contents that could not be written has nobody to tell of it. Who
 * asks the volume next hears of it, once. xnu takes a vnode away for a new one when it has as many
 * as it wants, the one that was used longest ago first, and a folder in /dev costs nothing else.
 */
static void check_left(void)
{
    char name[64];
    unsigned long size = sizeof(int);
    int wanted = 1;
    int before = 0;
    int vnodes = 0;
    long fd = open_file(VOLUME "/tight/leaves", O_RDWR);
    u8 *map = (u8 *)trap(SYS_mmap, 0, MIB, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

    if (P(map) > 0) {
        fill(map, 11, 0, MIB);
        trap(SYS_munmap, P(map), MIB, 0, 0, 0, 0);
    }
    close_file(fd);
    trap(SYS_sysctlbyname, P("kern.num_vnodes"), 15, P(&vnodes), P(&size), 0, 0);
    check("fewer vnodes are wanted",
          trap(SYS_sysctlbyname, P("kern.maxvnodes"), 14, P(&before), P(&size), P(&wanted),
               sizeof(wanted)),
          0);
    vnodes += 1000;
    for (int i = 0; i < vnodes; i++)
        call2(SYS_mkdir, path(name, "/dev/", "", (u64)i), (void *)0700);
    rest(2000000);
    check("a file left memory with what it could not write: a sync of the volume says so",
          sync_volume(VOLUME), -NOSPC);
    check("once", sync_volume(VOLUME), 0);
    trap(SYS_sysctlbyname, P("kern.maxvnodes"), 14, 0, 0, P(&before), sizeof(before));
    for (int i = 0; i < vnodes; i++)
        call1(SYS_rmdir, path(name, "/dev/", "", (u64)i));
    check("that file goes", call1(SYS_unlink, VOLUME "/tight/leaves"), 0);
}

/*
 * A page can be four blocks. The one with the end of a file has more of them in the file once it
 * has grown past that page. A mapping wrote to it, which nobody was told: it is written before the
 * size passes it, and needs none of the new ones then.
 */
static void check_end(void)
{
    long fd = open_file(VOLUME "/tight/end", O_RDWR);
    u8 *map = (u8 *)trap(SYS_mmap, 0, 5000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    long got = 1;

    if (P(map) > 0) {
        fill(map, 12, 0, 5000);
        trap(SYS_munmap, P(map), 5000, 0, 0, 0, 0);
    }
    for (u64 i = 1; got == 1 && i < 4096; i++)
        got = write_at(fd, "x", 1, i * MIB);
    check("bytes far behind a mapped end, until there is no room", got, -NOSPC);
    check("what they were told they have, they get", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    close_file(fd);
    check("that file goes", call1(SYS_unlink, VOLUME "/tight/end"), 0);
}

/*
 * What a write was told it has room for gets there, though each block is a file or an extent of
 * its own, and nothing is synced before the volume is full. What a mapping writes to a hole was
 * told nothing, and whoever asks for it on the disk hears that there is no room.
 */
static void check_promises(void)
{
    const u64 before = free_blocks();
    char name[64];
    u64 files = 0;
    u64 pieces = 0;
    u64 left;
    long wrong = 0;
    long got;
    long fd;
    u8 *map;

    call2(SYS_mkdir, VOLUME "/tight", (void *)0755);
    fd = open_file(VOLUME "/tight/hole", O_RDWR | O_CREAT);
    check("a hole", trap(SYS_ftruncate, fd, MIB, 0, 0, 0, 0), 0);
    close_file(fd);
    fd = open_file(VOLUME "/tight/leaves", O_RDWR | O_CREAT);
    check("and another", trap(SYS_ftruncate, fd, MIB, 0, 0, 0, 0), 0);
    close_file(fd);
    check("a file that ends inside a page", make_file(VOLUME "/tight/end", 12, 5000), 0);
    check("most of the space is taken", make_file(VOLUME "/tight/most", 8, (before - 5000) * 4096),
          0);
    fd = open_file(VOLUME "/tight/pieces", O_RDWR | O_CREAT);
    /* A piece is a page, which can be four blocks. */
    for (got = 0; got == 0 && pieces < 700; pieces += got == 0)
        got = write_range(fd, 9, pieces * 32768, pieces * 32768 + 4096, 4096);
    check("a file in pieces", got, 0);
    close_file(fd);
    for (got = 0; got == 0 && files < 20000; files += got == 0)
        got = make_file(path(name, VOLUME "/tight/", "", files), files, 4096);
    call1(SYS_unlink, name);
    check("small files, until the volume is full", got, -NOSPC);
    say("apfswrite: it took so many of them: ");
    say_number((long long)files);
    say(", blocks left: ");
    say_number((long long)free_blocks());
    say("\n");
    fd = open_file(VOLUME "/tight/pieces", O_RDWR);
    check("fsync of the pieces", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    close_file(fd);
    for (u64 i = 0; i < files; i++) {
        fd = open_file(path(name, VOLUME "/tight/", "", i), O_RDWR);
        wrong += trap(SYS_fsync, fd, 0, 0, 0, 0, 0) != 0;
        close_file(fd);
    }
    check("fsync of each file", wrong, 0);
    check("the volume is synced", sync_volume(VOLUME), 0);
    left = free_blocks();
    check("it is mounted again", remount(), 0);
    check("nothing was held for nobody", free_blocks() <= left + 64, 1);
    for (u64 i = 0; i < files; i++)
        wrong += check_file(path(name, VOLUME "/tight/", "", i), i, 4096) != 0;
    fd = open_file(VOLUME "/tight/pieces", O_RDWR);
    for (u64 i = 0; i < pieces; i++)
        wrong += read_range(fd, 9, i * 32768, i * 32768 + 4096) != 0;
    close_file(fd);
    check("and has all of them", wrong, 0);
    check_left();
    check_end();

    say("apfswrite: free blocks then: ");
    say_number((long long)free_blocks());
    say("\n");
    fd = open_file(VOLUME "/tight/hole", O_RDWR);
    map = (u8 *)trap(SYS_mmap, 0, MIB, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (P(map) > 0) {
        fill(map, 10, 0, MIB);
        trap(SYS_munmap, P(map), MIB, 0, 0, 0, 0);
    }
    check("fsync of a mapping without room", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), -NOSPC);
    check("and again", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), -NOSPC);
    close_file(fd);
    check("so says a sync of the volume", sync_volume(VOLUME), -NOSPC);
    check("and unmount, which would lose it", unmount_volume(), -NOSPC);
    check("there is room", call1(SYS_unlink, VOLUME "/tight/most"), 0);
    check("now it is synced", sync_volume(VOLUME), 0);
    check("and mounted again", remount(), 0);
    check("with what the mapping wrote", check_file(VOLUME "/tight/hole", 10, MIB), 0);
    for (u64 i = 0; i < files; i++)
        wrong += call1(SYS_unlink, path(name, VOLUME "/tight/", "", i)) != 0;
    check("they can be deleted", wrong, 0);
    call1(SYS_unlink, VOLUME "/tight/pieces");
    call1(SYS_unlink, VOLUME "/tight/hole");
    check("the folder goes", call1(SYS_rmdir, VOLUME "/tight"), 0);
    check("the space is back after them", sync_volume(VOLUME) == 0 && before - free_blocks() < 200,
          1);
}

static void check_space(void)
{
    struct preallocation more = {4, 3, 0, 4 * MIB, 0}; /* F_ALLOCATEALL, F_PEOFPOSMODE */
    struct hole hole = {0, 0, 65536, 131072};
    long fd = open_file(VOLUME "/space", O_RDWR | O_CREAT);
    const u64 before = free_blocks();
    char name[64];
    long got = 0;
    int files = 0;

    check("a file for holes", write_range(fd, 5, 0, MIB, MIB), 0);
    check("blocks are taken at the write", (long long)(before - free_blocks()), 256);
    check("fsync does not take them again",
          trap(SYS_fsync, fd, 0, 0, 0, 0, 0) == 0 && before - free_blocks() <= 260, 1);
    check("F_PUNCHHOLE", control(fd, F_PUNCHHOLE, &hole), 0);
    check("it reads as zeros",
          read_at(fd, buffer, 131072, 65536) == 131072 && not_zero(buffer, 131072) == 0, 1);
    check("before the hole", read_range(fd, 5, 0, 65536), 0);
    check("behind the hole", read_range(fd, 5, 65536 + 131072, MIB), 0);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("its blocks are free", st.blocks, (long long)((MIB - 131072) / 512));
    check("the hole is written to", write_range(fd, 5, 65536, 65536 + 131072, 5000), 0);
    check("and all is there", read_range(fd, 5, 0, MIB), 0);
    hole.offset = 100;
    check("F_PUNCHHOLE inside a block", control(fd, F_PUNCHHOLE, &hole), -INVAL);
    check("F_PREALLOCATE", control(fd, F_PREALLOCATE, &more), 0);
    check("all of it", more.allocated, 4 * MIB);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("the size stays", st.size, (long long)MIB);
    check("the blocks are the file's", st.blocks, 5 * MIB / 512);
    check("it grows into them", write_range(fd, 5, MIB, 3 * MIB, 100000), 0);
    check("fsync", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    check("with the right contents", read_range(fd, 5, 0, 3 * MIB), 0);
    more.length = 1ll << 40;
    check("F_PREALLOCATE of more than there is", control(fd, F_PREALLOCATE, &more), -NOSPC);
    close_file(fd);

    check_bad_memory();

    /* Until the volume is full, and a little further. */
    fill(buffer, 6, 0, MIB);
    call2(SYS_mkdir, VOLUME "/full", (void *)0755);
    while (files < 4000 && got >= 0) {
        fd = open_file(path(name, VOLUME "/full/", "", (u64)files++), O_RDWR | O_CREAT);
        got = fd;
        for (int i = 0; fd >= 0 && i < 16 && got >= 0; i++)
            got = write_at(fd, buffer, MIB, (u64)i * MIB);
        if (fd >= 0)
            close_file(fd);
    }
    check("a full volume says so", got, -NOSPC);
    say("apfswrite: free blocks then: ");
    say_number((long long)free_blocks());
    say("\n");
    check("all of it gets to the disk", sync_volume(VOLUME), 0);
    got = 0;
    for (int i = 0; i < files; i++) {
        const long error = call1(SYS_unlink, path(name, VOLUME "/full/", "", (u64)i));

        got += error != 0 && !(error == -NOENT && i == files - 1);
    }
    check("everything can be deleted on it", got, 0);
    check("the folder too", call1(SYS_rmdir, VOLUME "/full"), 0);
    check("the other file as well", call1(SYS_unlink, VOLUME "/space"), 0);
    trap(SYS_sync, 0, 0, 0, 0, 0, 0);
    trap(SYS_sync, 0, 0, 0, 0, 0, 0);
    trap(SYS_sync, 0, 0, 0, 0, 0, 0);
    check("and the space is back", before - free_blocks() < 200, 1);
}

static void check_names(void)
{
    char name[300];
    u64 number_of_it;
    long fd;
    long got;

    check("mkdir", call2(SYS_mkdir, VOLUME "/names", (void *)0750), 0);
    check("its mode", get_status(VOLUME "/names") == 0 ? st.mode : 0, 040750);
    check("a file in it", make_file(VOLUME "/names/a", 10, 100), 0);
    check("another", make_file(VOLUME "/names/b", 11, 200), 0);
    check("a name that is not there", get_status(VOLUME "/names/c"), -NOENT);
    check("rename", call2(SYS_rename, VOLUME "/names/a", VOLUME "/names/c"), 0);
    check("the new name", check_file(VOLUME "/names/c", 10, 100), 0);
    check("the old one is gone", get_status(VOLUME "/names/a"), -NOENT);
    check("rename over a file", call2(SYS_rename, VOLUME "/names/c", VOLUME "/names/b"), 0);
    check("that has the other's contents", check_file(VOLUME "/names/b", 10, 100), 0);
    make_file(VOLUME "/names/a", 12, 300);
    check("rename with exchange", rename_with(VOLUME "/names/a", VOLUME "/names/b", RENAME_SWAP),
          0);
    check("one", check_file(VOLUME "/names/a", 10, 100), 0);
    check("and the other", check_file(VOLUME "/names/b", 12, 300), 0);
    check("rename to a name that is taken",
          rename_with(VOLUME "/names/a", VOLUME "/names/b", RENAME_EXCL), -EXIST);
    check("rename to one that is not",
          rename_with(VOLUME "/names/a", VOLUME "/names/d", RENAME_EXCL), 0);
    call2(SYS_mkdir, VOLUME "/names/folder", (void *)0755);
    call2(SYS_mkdir, VOLUME "/names/other", (void *)0755);
    check("a folder into itself",
          call2(SYS_rename, VOLUME "/names/folder", VOLUME "/names/folder/x"), -INVAL);
    check("a file over a folder", call2(SYS_rename, VOLUME "/names/d", VOLUME "/names/folder"),
          -ISDIR);
    check("a folder over a file", call2(SYS_rename, VOLUME "/names/folder", VOLUME "/names/d"),
          -NOTDIR);
    make_file(VOLUME "/names/folder/x", 13, 5);
    check("over a folder with something",
          call2(SYS_rename, VOLUME "/names/other", VOLUME "/names/folder"), -NOTEMPTY);
    check("rmdir of it", call1(SYS_rmdir, VOLUME "/names/folder"), -NOTEMPTY);
    check("over an empty folder", call2(SYS_rename, VOLUME "/names/folder", VOLUME "/names/other"),
          0);
    check("what is in it came along", check_file(VOLUME "/names/other/x", 13, 5), 0);
    check("a file to another folder", call2(SYS_rename, VOLUME "/names/other/x", VOLUME "/x"), 0);
    check("..", get_status(VOLUME "/names/other/..") == 0 && st.ino > 2, 1);
    check("rmdir", call1(SYS_rmdir, VOLUME "/names/other"), 0);
    call1(SYS_unlink, VOLUME "/x");

    check("a hard link", call2(SYS_link, VOLUME "/names/b", VOLUME "/names/b2"), 0);
    get_status(VOLUME "/names/b");
    number_of_it = st.ino;
    check("two links", st.nlink, 2);
    check("to the same file", get_status(VOLUME "/names/b2") == 0 && st.ino == number_of_it, 1);
    check("a link to a folder", call2(SYS_link, VOLUME "/names", VOLUME "/names2"), -NOTPERMITTED);
    check("the first name goes", call1(SYS_unlink, VOLUME "/names/b"), 0);
    check("the second stays", check_file(VOLUME "/names/b2", 12, 300), 0);
    check("one link", st.nlink, 1);

    check("a symbolic link", call2(SYS_symlink, "b2", VOLUME "/names/s"), 0);
    got = trap(SYS_readlink, P(VOLUME "/names/s"), P(name), sizeof(name), 0, 0, 0);
    check("where it leads", got == 2 && name[0] == 'b' && name[1] == '2', 1);
    check("through it", check_file(VOLUME "/names/s", 12, 300), 0);
    check("a FIFO", trap(SYS_mkfifo, P(VOLUME "/names/fifo"), 0600, 0, 0, 0, 0), 0);
    check("is one", get_status(VOLUME "/names/fifo") == 0 ? st.mode : 0, 010600);
    check("a device", trap(SYS_mknod, P(VOLUME "/names/dev"), 020600, 0x3000002, 0, 0, 0),
          -NOTPERMITTED);
    check("four names", count_names(VOLUME "/names"), 4);

    fd = open_file(VOLUME "/names/b2", O_RDWR);
    check("a file goes while it is open", call1(SYS_unlink, VOLUME "/names/b2"), 0);
    check("it is read all the same", read_range(fd, 12, 0, 300), 0);
    check("and written", write_range(fd, 12, 300, MIB, MIB), 0);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("without a link", st.nlink, 0);
    close_file(fd);

    for (int i = 0; i < 255; i++)
        name[i] = 'n';
    name[255] = 0;
    fd = trap(SYS_mkdir, P(VOLUME "/long"), 0755, 0, 0, 0, 0);
    {
        char long_name[300] = VOLUME "/long/";
        const unsigned long at = length_of(long_name);

        for (unsigned long i = 0; i < 256; i++)
            long_name[at + i] = i < 255 ? 'n' : 0;
        check("a name of 255", make_file(long_name, 14, 10), 0);
        check("is found", check_file(long_name, 14, 10), 0);
        long_name[at + 255] = 'n';
        long_name[at + 256] = 0;
        check("one of 256", make_file(long_name, 14, 10), -NAMETOOLONG);
        long_name[at + 255] = 0;
        call1(SYS_unlink, long_name);
        long_name[at] = (char)0xff;
        long_name[at + 1] = 0;
        check("a name that is not UTF-8", make_file(long_name, 14, 10), -ILSEQ);
    }
    call1(SYS_rmdir, VOLUME "/long");
    call1(SYS_unlink, VOLUME "/names/d");
    call1(SYS_unlink, VOLUME "/names/s");
    call1(SYS_unlink, VOLUME "/names/fifo");
    check("the folder is empty again", call1(SYS_rmdir, VOLUME "/names"), 0);
}

/* ---- A file with several names ---- */

#define LINKS VOLUME "/links"

/* RETURNED_ATTRS, NAME, OBJID, FILEID and PARENTID, and of the extended ones LINKID; the options
   are NOFOLLOW, PACK_INVAL_ATTRS and ATTR_CMN_EXTENDED */
static const struct attribute_list identity = {5, 0, 0x86000021, 0, 0, 0, 0x10};
#define IDENTITY_OPTIONS 0x29

static struct link_answer named;

static int same_text(const char *a, const char *b)
{
    while (*a != 0 && *a == *b)
        a++, b++;
    return *a == *b;
}

static const char *last_part(const char *name)
{
    const char *last = name;

    for (; *name != 0; name++) {
        if (*name == '/')
            last = name + 1;
    }
    return last;
}

/* The number of the name that a file is looked up by, or 0 if anything about it is wrong. */
static u64 link_of(const char *name, u64 file, u64 parent)
{
    if (trap(SYS_getattrlist, P(name), P(&identity), P(&named), sizeof(named), IDENTITY_OPTIONS,
             0) != 0)
        return 0;
    if (!same_text((const char *)&named.name_at + named.name_at, last_part(name)) ||
        named.file != file || named.parent != parent || named.object[0] != (u32)named.link)
        return 0;
    return named.link;
}

/* What the number of a file or of a link leads to. */
static long path_is(u64 number, const char *want)
{
    static char found[1024];
    const long got =
        trap(SYS_fsgetpath, P(found), sizeof(found), P(volume.fsid), (long)number, 0, 0);

    return got < 0 ? got : same_text(found, want);
}

static long next_link(u64 from)
{
    u64 number = from;
    const long error = trap(SYS_fsctl, P(VOLUME), FSCTL_NEXT_LINK, P(&number), 0, 0, 0);

    return error != 0 ? error : (long)number;
}

/* Each process comes by a name of its own, and that is the name it is told. F_GETPATH would not do:
   the kernel answers that without the file system, with the name that was used last. */
static long by_its_own_name(int me)
{
    static const char *const name[] = {LINKS "/one/first", LINKS "/two/second", LINKS "/one/third",
                                       LINKS "/one/first"};
    long wrong = 0;

    for (int i = 0; i < 1500; i++) {
        const long fd = open_file(name[me], O_RDONLY);

        wrong += fd < 0 ||
                 trap(SYS_fgetattrlist, fd, P(&identity), P(&named), sizeof(named),
                      IDENTITY_OPTIONS, 0) != 0 ||
                 !same_text((const char *)&named.name_at + named.name_at, last_part(name[me]));
        close_file(fd);
    }
    return wrong;
}

static long not_the_owner(int me)
{
    u64 number = 2;

    (void)me;
    trap(SYS_setuid, 501, 0, 0, 0, 0, 0);
    return trap(SYS_fsctl, P(VOLUME), FSCTL_NEXT_LINK, P(&number), 0, 0, 0) != -ACCES;
}

static void check_links(void)
{
    u64 file;
    u64 one;
    u64 two;
    u64 link[3];

    trap(SYS_statfs64, P(VOLUME), P(&volume), 0, 0, 0, 0);
    call2(SYS_mkdir, LINKS, (void *)0755);
    call2(SYS_mkdir, LINKS "/one", (void *)0755);
    call2(SYS_mkdir, LINKS "/two", (void *)0755);
    get_status(LINKS "/one");
    one = st.ino;
    get_status(LINKS "/two");
    two = st.ino;
    make_file(LINKS "/one/first", 15, 100);
    get_status(LINKS "/one/first");
    file = st.ino;
    /* In the name cache it is now, which must not answer for the file once it has more names. */
    check("the only name of a file has the file's number",
          (long)link_of(LINKS "/one/first", file, one), (long)file);
    check("there is no next one", next_link(file), 0);
    call2(SYS_link, LINKS "/one/first", LINKS "/two/second");
    call2(SYS_link, LINKS "/one/first", LINKS "/one/third");
    link[0] = link_of(LINKS "/one/first", file, one);
    link[1] = link_of(LINKS "/two/second", file, two);
    link[2] = link_of(LINKS "/one/third", file, one);
    check("three names have numbers of their own",
          link[0] != 0 && link[0] != file && link[0] < link[1] && link[1] < link[2], 1);
    check("the first is the same when it is asked for again",
          link_of(LINKS "/one/first", file, one) == link[0], 1);
    check("a number leads to the first name", path_is(link[0], LINKS "/one/first"), 1);
    check("to the third", path_is(link[2], LINKS "/one/third"), 1);
    check("to the second", path_is(link[1], LINKS "/two/second"), 1);
    check("the file's own to the one it was reached by", path_is(file, LINKS "/two/second"), 1);
    check("after the file comes the first", next_link(file), (long)link[0]);
    check("then the second", next_link(link[0]), (long)link[1]);
    check("then the third", next_link(link[1]), (long)link[2]);
    check("and no more", next_link(link[2]), 0);
    check("a folder has none", next_link(one), 0);
    check("nothing has the number 0", next_link(0), -NOENT);
    check("an ordinary user may not ask", in_parallel(1, not_the_owner), 0);
    check("four processes are each told the name they used", in_parallel(4, by_its_own_name), 0);

    check("a link moves", call2(SYS_rename, LINKS "/two/second", LINKS "/two/moved"), 0);
    check("its number moves along", link_of(LINKS "/two/moved", file, two) == link[1], 1);
    check("and leads there", path_is(link[1], LINKS "/two/moved"), 1);
    call1(SYS_unlink, LINKS "/one/first");
    check("the number of a name that is gone", path_is(link[0], ""), -NOENT);
    check("nor does another come after it", next_link(link[0]), -NOENT);
    check("the file's own still leads to a name", path_is(file, LINKS "/two/moved"), 1);
    call1(SYS_unlink, LINKS "/two/moved");
    check("the last name has the file's number again", (long)link_of(LINKS "/one/third", file, one),
          (long)file);
    check("which leads to it", path_is(file, LINKS "/one/third"), 1);
    check("and no link comes after the file", next_link(file), 0);
    call1(SYS_unlink, LINKS "/one/third");
    call1(SYS_rmdir, LINKS "/one");
    call1(SYS_rmdir, LINKS "/two");
    check("nothing is left of them", call1(SYS_rmdir, LINKS), 0);
}

static void check_attributes(void)
{
    static const char name[] = VOLUME "/attributes";
    long when[4] = {1000000000, 250000, 1000000001, 500000};
    long later[4] = {1000000002, 0, 1000000001, 500000};
    long fd;
    long got;

    make_file(name, 20, 1000);
    check("chmod", call2(SYS_chmod, name, (void *)04711), 0);
    check("chown", trap(SYS_chown, P(name), 501, 20, 0, 0, 0), 0);
    check("chflags", call2(SYS_chflags, name, (void *)UF_HIDDEN), 0);
    check("utimes", call2(SYS_utimes, name, when), 0);
    get_status(name);
    check("the owner", st.uid, 501);
    check("the group", st.gid, 20);
    check("the flags", st.flags, UF_HIDDEN);
    check("the time of the last read", st.access.seconds, 1000000000);
    check("the time of the last write", st.modify.seconds, 1000000001);
    check("to the microsecond", st.modify.nanoseconds, 500000000);
    check("it was made no later than that", st.birth.seconds, 1000000001);
    check("a read", check_file(name, 20, 1000), 0);
    get_status(name);
    check("moves a time that is older than the write", st.access.seconds > 1000000002, 1);
    check("utimes again", call2(SYS_utimes, name, later), 0);
    check("another read", check_file(name, 20, 1000), 0);
    get_status(name);
    check("leaves a later one, however old", st.access.seconds, 1000000002);
    check("chflags uchg", call2(SYS_chflags, name, (void *)UF_IMMUTABLE), 0);
    check("a file that must not change", open_file(name, O_RDWR), -NOTPERMITTED);
    check("nor go", call1(SYS_unlink, name), -NOTPERMITTED);
    check("chflags again", call2(SYS_chflags, name, 0), 0);

    fill(buffer, 21, 0, 100000);
    check("a small attribute", trap(SYS_setxattr, P(name), P("small"), P(buffer), 100, 0, 0), 0);
    check("a large one", trap(SYS_setxattr, P(name), P("large"), P(buffer), 100000, 0, 0), 0);
    check("one that is there, as a new one",
          trap(SYS_setxattr, P(name), P("small"), P(buffer), 100, 0, 2), -EXIST);
    check("one that is not, as an old one",
          trap(SYS_setxattr, P(name), P("none"), P(buffer), 100, 0, 4), -NOATTR);
    for (int i = 0; i < 100000; i++)
        buffer[i] = 0;
    got = trap(SYS_getxattr, P(name), P("large"), P(buffer), 100000, 0, 0);
    check("the large one's size", got, 100000);
    check("and value", (long long)differences(buffer, 21, 0, 100000), 0);
    check("their names", trap(SYS_listxattr, P(name), P(buffer), 1000, 0, 0, 0), 12);
    check("the small one goes", trap(SYS_removexattr, P(name), P("small"), 0, 0, 0, 0), 0);
    check("and is gone", trap(SYS_getxattr, P(name), P("small"), P(buffer), 100, 0, 0), -NOATTR);
    fill(buffer, 22, 0, 300000);
    check("a resource fork",
          trap(SYS_setxattr, P(name), P("com.apple.ResourceFork"), P(buffer), 300000, 0, 0), 0);
    for (int i = 0; i < 300000; i++)
        buffer[i] = 0;
    check("is read from the middle",
          trap(SYS_getxattr, P(name), P("com.apple.ResourceFork"), P(buffer), 1000, 200000, 0),
          1000);
    check("with its contents", (long long)differences(buffer, 22, 200000, 1000), 0);
    /* A fork has no holes: what lies before a byte far behind its end is zeros. */
    check("a byte far behind the end of a fork",
          trap(SYS_setxattr, P(name), P("com.apple.ResourceFork"), P("x"), 1, 3000000, 0), 0);
    check("makes it that long",
          trap(SYS_getxattr, P(name), P("com.apple.ResourceFork"), 0, 0, 0, 0), 3000001);
    buffer[0] = buffer[999] = buffer[1000] = 1;
    check("with zeros before it",
          trap(SYS_getxattr, P(name), P("com.apple.ResourceFork"), P(buffer), 1001, 2999000, 0),
          1001);
    check("and the byte", buffer[0] == 0 && buffer[999] == 0 && buffer[1000] == 'x', 1);

    for (int i = 0; i < 32; i++)
        buffer[i] = i == 8 ? 0x40 : 0;
    check("Finder information: invisible",
          trap(SYS_setxattr, P(name), P("com.apple.FinderInfo"), P(buffer), 32, 0, 0), 0);
    get_status(name);
    check("shows as hidden", st.flags, UF_HIDDEN);
    check("it goes", trap(SYS_removexattr, P(name), P("com.apple.FinderInfo"), 0, 0, 0, 0), 0);
    get_status(name);
    check("and it stays hidden (probes H.4)", st.flags, UF_HIDDEN);
    trap(SYS_setxattr, P(name), P("com.apple.FinderInfo"), P(buffer), 32, 0, 0);
    check("chflags nohidden", call2(SYS_chflags, name, 0), 0);
    get_status(name);
    check("shows it", st.flags, 0);
    check("and clears what the Finder information said",
          trap(SYS_getxattr, P(name), P("com.apple.FinderInfo"), P(buffer), 32, 0, 0), -NOATTR);

    fd = open_file(name, O_RDWR);
    write_range(fd, 20, 0, 1000, 1000);
    close_file(fd);
    get_status(name);
    check("a write moves the time", st.modify.seconds > 1000000001, 1);
    check("the file goes with its attributes", call1(SYS_unlink, name), 0);
}

/* ---- Files that are kept ---- */

#define KEEP VOLUME "/keep"
#define KEEP_FILES 700

static void make_kept(void)
{
    long when[4] = {1111111111, 0, 1222222222, 123456};
    char name[64];
    long wrong = 0;
    long fd;

    call2(SYS_mkdir, KEEP, (void *)0755);
    call2(SYS_mkdir, KEEP "/many", (void *)0711);
    for (u64 i = 0; i < KEEP_FILES; i++)
        wrong += make_file(path(name, KEEP "/many/", "file ", i), 100 + i, i * 37) != 0;
    check("files to keep", wrong, 0);
    check("a large one", make_file(KEEP "/large", 30, 20 * MIB + 77), 0);
    fd = open_file(KEEP "/sparse", O_RDWR | O_CREAT);
    check("one with gaps",
          write_range(fd, 31, 7 * MIB, 7 * MIB + 100, MIB) == 0 &&
              write_range(fd, 31, 900 * MIB, 900 * MIB + 5000, MIB) == 0,
          1);
    close_file(fd);
    call2(SYS_link, KEEP "/large", KEEP "/many/linked");
    call2(SYS_symlink, "many/linked", KEEP "/symbolic");
    make_file(KEEP "/described", 32, 4096);
    fill(buffer, 33, 0, 200000);
    trap(SYS_setxattr, P(KEEP "/described"), P("one"), P(buffer), 200000, 0, 0);
    trap(SYS_setxattr, P(KEEP "/described"), P("two"), P("2"), 1, 0, 0);
    call2(SYS_chmod, KEEP "/described", (void *)0604);
    trap(SYS_chown, P(KEEP "/described"), 777, 888, 0, 0, 0);
    call2(SYS_chflags, KEEP "/described", (void *)UF_HIDDEN);
    call2(SYS_utimes, KEEP "/described", when);
}

static void check_kept(void)
{
    char name[64];
    long wrong = 0;
    long fd;

    for (u64 i = 0; i < KEEP_FILES; i++)
        wrong += check_file(path(name, KEEP "/many/", "file ", i), 100 + i, i * 37) != 0;
    check("the kept files", wrong, 0);
    check("and no others", count_names(KEEP "/many"), KEEP_FILES + 1);
    check("the large one", check_file(KEEP "/symbolic", 30, 20 * MIB + 77), 0);
    check("under two names", st.nlink, 2);
    fd = open_file(KEEP "/sparse", O_RDONLY);
    check("the one with gaps",
          read_range(fd, 31, 7 * MIB, 7 * MIB + 100) == 0 &&
              read_range(fd, 31, 900 * MIB, 900 * MIB + 5000) == 0 &&
              read_at(fd, buffer, MIB, 500 * MIB) == (long)MIB && not_zero(buffer, MIB) == 0,
          1);
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    check("its size", st.size, 900 * MIB + 5000);
    check("its gaps have no blocks", st.blocks < 200, 1);
    close_file(fd);
    get_status(KEEP "/described");
    check("the mode", st.mode, 0100604);
    check("the owner", st.uid, 777);
    check("the group", st.gid, 888);
    check("the flags", st.flags, UF_HIDDEN);
    check("the time of the last write", st.modify.seconds, 1222222222);
    check("to the microsecond", st.modify.nanoseconds, 123456000);
    check("its attribute",
          trap(SYS_getxattr, P(KEEP "/described"), P("one"), P(buffer), 200000, 0, 0) == 200000 &&
              differences(buffer, 33, 0, 200000) == 0,
          1);
    check("and its contents", check_file(KEEP "/described", 32, 4096), 0);
}

/* ---- Many at once ---- */

static u32 dice(u32 *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

#define SHARED VOLUME "/shared"
#define SHARED_NAMES 12u

/* All processes use the same few names for everything, so most calls find something else there
 * than the one before left. Only errors that say so are right. */
static long on_the_same_names(int me)
{
    u32 seed = (u32)me * 7919u + 1;
    char a[64];
    char b[64];

    for (int i = 0; i < 400; i++) {
        const u32 what = dice(&seed) % 10;
        const u32 size = dice(&seed) % 60000;
        long got = 0;
        long fd;

        path(a, SHARED, dice(&seed) % 2 ? "/one/" : "/two/", dice(&seed) % SHARED_NAMES);
        path(b, SHARED, dice(&seed) % 2 ? "/one/" : "/two/", dice(&seed) % SHARED_NAMES);
        switch (what) {
        case 0:
        case 1:
        case 2:
            fd = open_file(a, O_RDWR | O_CREAT);
            got = fd;
            if (fd >= 0) {
                got = write_range(fd, 40, size, size + 5000, 5000);
                if (got == 0 && what == 1)
                    got = trap(SYS_ftruncate, fd, size, 0, 0, 0, 0);
                if (got == 0 && what == 2)
                    got = control(fd, dice(&seed) % 2 ? F_FULLFSYNC : F_BARRIERFSYNC, 0);
                close_file(fd);
            }
            break;
        case 3:
            got = call1(SYS_unlink, a);
            break;
        case 4:
            got = call2(SYS_rename, a, b);
            break;
        case 5:
            got = rename_with(a, b, RENAME_SWAP);
            break;
        case 6:
            got = call2(SYS_link, a, b);
            break;
        case 7:
            got = trap(SYS_mkdir, P(a), 0755, 0, 0, 0, 0);
            break;
        case 8:
            got = call1(SYS_rmdir, a);
            break;
        default:
            /* Every byte is what one of them wrote there, or zero. */
            fd = open_file(a, O_RDONLY);
            got = fd;
            if (fd >= 0) {
                const long n = read_at(fd, buffer, 70000, 0);

                got = n < 0 ? n : 0;
                for (long at = 0; at < n; at++) {
                    if (buffer[at] != 0 && buffer[at] != byte_of(40, (u64)at))
                        got = -3000;
                }
                close_file(fd);
            }
            break;
        }
        if (got < 0 && got != -NOENT && got != -EXIST && got != -ISDIR && got != -NOTEMPTY &&
            got != -NOTDIR && got != -NOTPERMITTED && got != -INVAL) {
            say("apfswrite: operation ");
            say_number(what);
            say(" on ");
            say(a);
            say("\n");
            return got;
        }
    }
    return 0;
}

static long in_a_folder_each(int me)
{
    char folder[64];
    char name[80];
    long wrong = 0;

    path(folder, SHARED "/", "own ", (u64)me);
    if (trap(SYS_mkdir, P(folder), 0755, 0, 0, 0, 0) != 0)
        return -1;
    for (u64 round = 0; round < 3; round++) {
        for (u64 i = 0; i < 100; i++)
            wrong += make_file(path(name, folder, "/", i), i + round, 3000 + i * 100) != 0;
        for (u64 i = 0; i < 100; i++)
            wrong += check_file(path(name, folder, "/", i), i + round, 3000 + i * 100) != 0;
        wrong += count_names(folder) != 100;
        for (u64 i = 0; i < 100; i++)
            wrong += call1(SYS_unlink, path(name, folder, "/", i)) != 0;
    }
    wrong += call1(SYS_rmdir, folder) != 0;
    return wrong;
}

/* Each has every fourth piece of one file, in memory and with read and write. */
static long in_one_file(int me)
{
    const u64 piece = 10000;
    const long fd = open_file(SHARED "/file", O_RDWR | O_CREAT);
    long wrong = 0;

    if (fd < 0)
        return fd;
    for (u64 i = (u64)me; i < 400; i += 4)
        wrong += write_range(fd, 41, i * piece, (i + 1) * piece, piece) != 0;
    for (u64 i = (u64)me; i < 400; i += 4)
        wrong += read_range(fd, 41, i * piece, (i + 1) * piece) != 0;
    close_file(fd);
    return wrong;
}

/* All of them put their own file in the place of the same one, which is never away. */
static long replace_one(int me)
{
    char mine[64];
    long wrong = 0;

    path(mine, SHARED, "/mine ", (u64)me);
    for (int i = 0; i < 200; i++) {
        wrong += make_file(mine, 42, 3000) != 0;
        wrong += call2(SYS_rename, mine, SHARED "/target") != 0;
        wrong += check_file(SHARED "/target", 42, 3000) != 0;
    }
    return wrong;
}

/* One writes at the end, and the others send it to the disk and look for holes, of which it has
 * none. */
static long grow_and_look(int me)
{
    const long fd = open_file(SHARED "/grows", O_RDWR | O_CREAT);
    long wrong = 0;

    for (u64 i = 0; i < 300 && fd >= 0; i++) {
        if (me == 0) {
            wrong += write_range(fd, 43, i * 30000, (i + 1) * 30000, 30000) != 0;
            continue;
        }
        if (me == 1)
            wrong += trap(SYS_fsync, fd, 0, 0, 0, 0, 0) != 0;
        trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
        if (st.size != 0)
            wrong += trap(SYS_lseek, fd, 0, SEEK_HOLE, 0, 0, 0) < st.size;
    }
    close_file(fd);
    return fd < 0 ? fd : wrong;
}

/*
 * Two make a folder that two others remove at once. Whoever makes one may be told that it is there,
 * but not that it is missing. The VFS tries again by itself when open() makes a file, not here.
 */
/*
 * One makes holes in a file, one writes to the same place through a mapping and sends the pages
 * on their way, and two sync the volume. A page that comes while its blocks are being given back
 * has to come again, which is nobody's error, however often it happens.
 */
static long holes_pages_and_syncs(int me)
{
    const long fd = open_file(SHARED "/holes", O_RDWR | O_CREAT);
    struct hole hole = {.offset = 0, .length = MIB};
    long wrong = 0;
    u8 *map;

    if (fd < 0 || trap(SYS_ftruncate, fd, MIB, 0, 0, 0, 0) != 0)
        return 1;
    map = (u8 *)trap(SYS_mmap, 0, MIB, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (P(map) <= 0)
        return 2;
    for (u64 i = 0; i < 600; i++) {
        if (me == 0) {
            wrong += control(fd, F_PUNCHHOLE, &hole) != 0;
        }
        else if (me == 1) {
            for (u64 at = 0; at < MIB; at += 16384)
                map[at] = (u8)i;
            wrong += trap(SYS_msync, P(map), MIB, MS_ASYNC, 0, 0, 0) != 0;
        }
        else {
            wrong += sync_volume(VOLUME) != 0;
        }
    }
    trap(SYS_munmap, P(map), MIB, 0, 0, 0, 0);
    close_file(fd);
    return wrong;
}

static long make_and_remove(int me)
{
    long missing = 0;

    for (int i = 0; i < 3000; i++) {
        if (me % 2 == 0)
            missing += trap(SYS_mkdir, P(SHARED "/short"), 0755, 0, 0, 0, 0) == -NOENT;
        else
            call1(SYS_rmdir, SHARED "/short");
    }
    return missing;
}

static void check_together(void)
{
    call2(SYS_mkdir, SHARED, (void *)0755);
    call2(SYS_mkdir, SHARED "/one", (void *)0755);
    call2(SYS_mkdir, SHARED "/two", (void *)0755);
    check("four processes in four folders", in_parallel(4, in_a_folder_each), 0);
    check("four in one file", in_parallel(4, in_one_file), 0);
    check("which is whole", check_file(SHARED "/file", 41, 4000000), 0);
    check("six on the same names", in_parallel(6, on_the_same_names), 0);
    check("four replace one file", in_parallel(4, replace_one), 0);
    check("three look for holes in a file that grows", in_parallel(4, grow_and_look), 0);
    check("a folder is made and removed at once", in_parallel(4, make_and_remove), 0);
    check("holes, pages of a mapping and syncs at once", in_parallel(4, holes_pages_and_syncs), 0);
}

/* ---- Speed ---- */

static void speed(const char *what, u64 amount, const char *unit, u64 since)
{
    const u64 took = microseconds() - since;

    say("apfswrite: speed: ");
    say(what);
    say(": ");
    say_number((long long)(amount * 1000000 / (took == 0 ? 1 : took)));
    say(unit);
    say("\n");
}

static void measure(void)
{
    char name[64];
    long wrong = 0;
    u64 start = microseconds();
    u32 seed = 5;
    long fd = open_file(VOLUME "/speed", O_RDWR | O_CREAT);

    fill(buffer, 50, 0, MIB);
    for (u64 i = 0; i < 64; i++)
        wrong += write_at(fd, buffer, MIB, i * MIB) != (long)MIB;
    control(fd, F_FULLFSYNC, 0);
    speed("write 64 MiB in a row", 64, " MiB/s", start);
    start = microseconds();
    for (int i = 0; i < 2000; i++)
        wrong += write_at(fd, buffer, 4096, dice(&seed) % 16384 * 4096ull) != 4096;
    control(fd, F_FULLFSYNC, 0);
    speed("write 2000 blocks at random", 2000, " a second", start);
    close_file(fd);
    wrong += unmount_volume() != 0;
    start = microseconds();
    wrong += mount_volume(0) != 0;
    say("apfswrite: speed: mount: ");
    say_number((long long)(microseconds() - start));
    say(" us\n");
    fd = open_file(VOLUME "/speed", O_RDWR);
    start = microseconds();
    for (int i = 0; i < 2000; i++)
        wrong += read_at(fd, buffer, 4096, dice(&seed) % 16384 * 4096ull) != 4096;
    speed("read 2000 blocks at random", 2000, " a second", start);
    close_file(fd);
    wrong += unmount_volume() != 0;
    wrong += mount_volume(0) != 0;
    fd = open_file(VOLUME "/speed", O_RDWR);
    start = microseconds();
    for (u64 i = 0; i < 64; i++)
        wrong += read_at(fd, buffer, MIB, i * MIB) != (long)MIB;
    speed("read 64 MiB in a row", 64, " MiB/s", start);
    start = microseconds();
    for (int i = 0; i < 100; i++) {
        wrong += write_at(fd, buffer, 4096, (u64)i * 4096) != 4096;
        wrong += trap(SYS_fsync, fd, 0, 0, 0, 0, 0) != 0;
    }
    speed("fsync", 100, " a second", start);
    start = microseconds();
    for (int i = 0; i < 100; i++) {
        wrong += write_at(fd, buffer, 4096, (u64)i * 4096) != 4096;
        wrong += control(fd, F_FULLFSYNC, 0) != 0;
    }
    speed("F_FULLFSYNC", 100, " a second", start);
    close_file(fd);
    wrong += call1(SYS_unlink, VOLUME "/speed") != 0;

    /* A second lot in the same folder takes no longer than the first did. */
    call2(SYS_mkdir, VOLUME "/lots", (void *)0755);
    /* The name cache answers for a file with one name, and the file system for one with two. */
    for (int names = 1; names <= 2; names++) {
        if (names == 1)
            wrong += make_file(VOLUME "/lots/one", 51, 10) != 0;
        else
            wrong += call2(SYS_link, VOLUME "/lots/one", VOLUME "/lots/two") != 0;
        start = microseconds();
        for (int i = 0; i < 5000; i++)
            wrong += get_status(VOLUME "/lots/one") != 0;
        speed(names == 1 ? "look at a file" : "look at one of its two names", 5000, " a second",
              start);
    }
    call1(SYS_unlink, VOLUME "/lots/one");
    call1(SYS_unlink, VOLUME "/lots/two");
    for (u64 lot = 0; lot < 4; lot++) {
        start = microseconds();
        for (u64 i = lot * 1500; i < (lot + 1) * 1500; i++)
            wrong += make_file(path(name, VOLUME "/lots/", "", i), i, 1000) != 0;
        speed("make files of 1000 bytes", 1500, " a second", start);
    }
    start = microseconds();
    trap(SYS_sync, 0, 0, 0, 0, 0, 0);
    say("apfswrite: speed: sync after that: ");
    say_number((long long)(microseconds() - start));
    say(" us\n");
    for (u64 lot = 0; lot < 4; lot++) {
        start = microseconds();
        for (u64 i = lot * 1500; i < (lot + 1) * 1500; i++)
            wrong += call1(SYS_unlink, path(name, VOLUME "/lots/", "", i)) != 0;
        speed("delete them", 1500, " a second", start);
    }
    wrong += call1(SYS_rmdir, VOLUME "/lots") != 0;
    check("nothing went wrong while that was measured", wrong, 0);
}

/* ---- The power cut ---- */

#define CUT VOLUME "/cut"

/* What a file of the generation `n` says of itself, in front of its contents. */
struct stamp {
    u64 n;
    u64 size;
};

static u64 stamped_size(u64 n)
{
    return 16 + n * 7919 % 90000;
}

static long write_stamped(const char *name, u64 n)
{
    const struct stamp stamp = {n, stamped_size(n)};
    const long fd = open_file(name, O_RDWR | O_CREAT | O_TRUNC);
    long error;

    if (fd < 0)
        return fd;
    error = write_at(fd, &stamp, sizeof(stamp), 0) == sizeof(stamp) ? 0 : -1;
    if (error == 0)
        error = write_range(fd, n, sizeof(stamp), stamp.size, MIB);
    if (error == 0)
        error = control(fd, F_FULLFSYNC, 0);
    close_file(fd);
    return error;
}

/* Replaces a file by a newer one, always the whole of it. */
static long replaces(void)
{
    long error = 0;

    for (u64 n = 1; error == 0; n++) {
        error = write_stamped(CUT "/new", n);
        if (error == 0)
            error = call2(SYS_rename, CUT "/new", CUT "/whole");
        /* From here on the older one must never come back. */
        if (error == 0)
            error = write_stamped(CUT "/count", n);
    }
    return error;
}

/* Adds to a file that is synced each time, and says in another how much is certain. */
static long appends(void)
{
    const long fd = open_file(CUT "/log", O_RDWR | O_CREAT);
    const long certain = open_file(CUT "/certain", O_RDWR | O_CREAT);
    long error = 0;

    for (u64 at = 0; error == 0; at += 777) {
        error = write_range(fd, 60, at, at + 777, 777);
        if (error == 0)
            error = control(fd, F_FULLFSYNC, 0);
        if (error == 0 && write_at(certain, &at, sizeof(at), 0) != sizeof(at))
            error = -1;
        if (error == 0)
            error = control(certain, F_FULLFSYNC, 0);
    }
    return error;
}

/* Makes, changes and deletes files without a sync. */
static long churns(int me)
{
    char a[64];
    char b[64];
    u32 seed = (u32)me;
    long error = 0;

    while (error == 0) {
        const u32 size = dice(&seed) % 50000;
        long fd;

        path(a, CUT "/churn/", me == 0 ? "a" : "b", dice(&seed) % 40);
        path(b, CUT "/churn/", me == 0 ? "a" : "b", dice(&seed) % 40);
        switch (dice(&seed) % 4) {
        case 0:
            error = call1(SYS_unlink, a);
            break;
        case 1:
            error = call2(SYS_rename, a, b);
            break;
        default:
            fd = open_file(a, O_RDWR | O_CREAT);
            error = fd;
            if (fd >= 0) {
                error = write_range(fd, 61, size, size + 20000, 20000);
                if (error == 0 && dice(&seed) % 2)
                    error = trap(SYS_ftruncate, fd, size + 100, 0, 0, 0, 0);
                close_file(fd);
            }
            break;
        }
        if (error == -NOENT)
            error = 0;
        if (error > 0)
            error = 0;
    }
    return error;
}

static long writes_until_the_end(int me)
{
    return me == 0 ? replaces() : me == 1 ? appends() : churns(me - 2);
}

static long read_stamp(const char *name, struct stamp *stamp)
{
    const long fd = open_file(name, O_RDONLY);
    long wrong;

    if (fd < 0)
        return fd;
    wrong = read_at(fd, stamp, sizeof(*stamp), 0) != sizeof(*stamp) ? -1 : 0;
    trap(SYS_fstat64, fd, P(&st), 0, 0, 0, 0);
    if (wrong == 0 && (stamp->size != stamped_size(stamp->n) || (u64)st.size != stamp->size))
        wrong = -2;
    if (wrong == 0)
        wrong = read_range(fd, stamp->n, sizeof(*stamp), stamp->size);
    close_file(fd);
    return wrong;
}

static void check_cut(void)
{
    struct stamp whole = {0, 0};
    struct stamp count = {0, 0};
    char name[64];
    u64 certain = 0;
    long wrong = 0;
    long long size;
    long fd;

    check("the file that was replaced is whole", read_stamp(CUT "/whole", &whole), 0);
    /* The count is written over in place, so the cut may have hit it. */
    if (read_stamp(CUT "/count", &count) == 0)
        check("and not an older one", whole.n >= count.n, 1);
    say("apfswrite: generation ");
    say_number((long long)whole.n);
    say("\n");
    fd = open_file(CUT "/certain", O_RDONLY);
    check("how much of the log is certain", read_at(fd, &certain, 8, 0), 8);
    close_file(fd);
    get_status(CUT "/log");
    size = st.size;
    check("the log has that", size >= (long long)certain + 777, 1);
    fd = open_file(CUT "/log", O_RDONLY);
    check("and only what was written", read_range(fd, 60, 0, (u64)size), 0);
    close_file(fd);
    for (u64 i = 0; i < 80; i++) {
        long n;

        fd = open_file(path(name, CUT "/churn/", i < 40 ? "a" : "b", i % 40), O_RDONLY);
        if (fd < 0) {
            wrong += fd != -NOENT;
            continue;
        }
        n = read_at(fd, buffer, 100000, 0);
        wrong += n < 0;
        for (long at = 0; at < n; at++) {
            if (buffer[at] != 0 && buffer[at] != byte_of(61, (u64)at)) {
                wrong++;
                break;
            }
        }
        close_file(fd);
    }
    check("no file has what nobody wrote", wrong, 0);
}

/* ---- The starts ---- */

static void check_mounts(void)
{
    long fd;
    long at;

    check("a container larger than its device, read-only", mount_device(SHORT, MNT_RDONLY), -ILSEQ);
    check("and for writing", mount_device(SHORT, 0), -ILSEQ);
    check("the volume is mounted read-only", mount_volume(MNT_RDONLY), 0);
    check("nothing can be made on it", open_file(VOLUME "/x", O_RDWR | O_CREAT), -ROFS);
    check("mount -u -w", mount_volume(MNT_UPDATE), 0);
    check("now it can", make_file(VOLUME "/x", 1, 5000), 0);
    fd = open_file(VOLUME "/x", O_RDWR);
    check("mount -u -r with a file open for writing", mount_volume(MNT_UPDATE | MNT_RDONLY), -BUSY);
    check("which goes on", write_range(fd, 1, 5000, 9000, 4000), 0);
    at = trap(SYS_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close_file(fd);
    check("mount -u -r with a file mapped for writing", mount_volume(MNT_UPDATE | MNT_RDONLY),
          -BUSY);
    *(volatile u8 *)at = byte_of(1, 0);
    trap(SYS_munmap, at, 4096, 0, 0, 0, 0);
    check("mount -u -r", mount_volume(MNT_UPDATE | MNT_RDONLY), 0);
    check("the file is there", check_file(VOLUME "/x", 1, 9000), 0);
    check("it cannot be written to", open_file(VOLUME "/x", O_RDWR), -ROFS);
    check("mount -u -w again", mount_volume(MNT_UPDATE), 0);
    check("the file goes", call1(SYS_unlink, VOLUME "/x"), 0);
    check("unmount", unmount_volume(), 0);
    check("mount", mount_volume(0), 0);
    check("the file stayed away", get_status(VOLUME "/x"), -NOENT);
    call2(SYS_statfs64, VOLUME, &volume);
    check("statfs: the blocks' size", volume.block_size, 4096);
    check("statfs: the size of a transfer", volume.io_size, 2097152);
}

/* The bytes of /packed that are not what build.sh wrote. */
static u64 packed_differences(const u8 *p, u64 at, u64 size)
{
    u64 wrong = 0;

    for (u64 i = 0; i < size; i++) {
        const u64 column = (at + i) % 16;
        u64 line = (at + i) / 16;
        u8 want = column < 7 ? (u8) "packed "[column] : '\n';

        if (column >= 7 && column < 15) {
            for (u64 n = column; n < 14; n++)
                line /= 10;
            want = (u8)('0' + line % 10);
        }
        wrong += p[i] != want;
    }
    return wrong;
}

/*
 * A compressed file of which single pages are in the cache when the rest is read. The kernel maps
 * those with the others, and on arm64 they look modified after that. Nothing may come of it: the
 * file is as it was, and the volume has nothing that it could not write.
 */
static void check_packed(void)
{
    const u64 size = 2 * MIB;
    const long fd = open_file("/packed", O_RDONLY);
    const long map = trap(SYS_mmap, 0, (long)size, PROT_READ, MAP_SHARED, fd, 0);
    long long blocks;
    u64 wrong = 0;
    u64 pages = 0;

    check("a compressed file", get_status("/packed") == 0 ? st.size : -1, (long long)size);
    check("it is one", (st.flags & UF_COMPRESSED) != 0, 1);
    blocks = st.blocks;
    check("it is mapped", map > 0, 1);
    if (map <= 0)
        return;
    check("for single pages", trap(SYS_madvise, map, (long)size, MADV_RANDOM, 0, 0, 0), 0);
    for (u64 at = 100000; at < size; at += 200000, pages++)
        wrong += packed_differences((const u8 *)map + at, at, 1);
    check("which are right", wrong == 0 && pages > 0, 1);
    for (u64 at = 0; at < size; at += MIB)
        wrong += read_at(fd, buffer, MIB, at) == MIB ? packed_differences(buffer, at, MIB) : MIB;
    check("a read of all of it", (long long)wrong, 0);
    check("a sync of the mapping",
          trap(SYS_msync, map, (long)size, MS_SYNC | MS_INVALIDATE, 0, 0, 0), 0);
    check("nothing of it failed", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    check("the volume can be synced", sync_volume("/"), 0);
    check("the mapping again", (long long)packed_differences((const u8 *)map, 0, size), 0);
    check("it is compressed still",
          get_status("/packed") == 0 && (st.flags & UF_COMPRESSED) != 0 && st.blocks == blocks, 1);
    trap(SYS_munmap, map, (long)size, 0, 0, 0, 0);
    close_file(fd);
}

/* The volume the program is on: it was mounted read-only, and becomes writable like any other. */
static void check_root(int first)
{
    static const char *const device = "/dev/disk0s1";

    check("mount -u -w /", trap(SYS_mount, P("apfs"), P("/"), MNT_UPDATE, P(&device), 0, 0), 0);
    if (first)
        check("a file on the root", make_file("/kept", 70, 100000), 0);
    else
        check("the file on the root", check_file("/kept", 70, 100000), 0);
    check_packed();
}

/*
 * The disk fails every flush. Contents that are written over where they are change nothing else, so
 * the flush that is asked for after them is one without a checkpoint. What the disk held back may
 * be lost with it: nothing may be built on that any more.
 */
static void check_broken(void)
{
    long fd = open_file(KEEP "/large", O_RDWR);

    check("the same contents again", write_range(fd, 30, 0, MIB, MIB), 0);
    check("on their way to the disk", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    close_file(fd);
    fd = open_file(KEEP "/sparse", O_RDONLY);
    check("F_FULLFSYNC on a disk that cannot flush", control(fd, F_FULLFSYNC, 0), -IOFAILED);
    close_file(fd);
    check("nothing is written to it after that",
          open_file(VOLUME "/after the fault", O_RDWR | O_CREAT), -ROFS);
    check("what is there can be read", check_file(KEEP "/large", 30, 20 * MIB + 77), 0);
    check("and the volume can go", unmount_volume(), 0);
}

/*
 * Block 0 of the container is written by an unmount alone, and this disk does not take it. Who
 * unmounts hears of that while the volume is still there; nothing more can be done for it then.
 */
static void check_last(void)
{
    check("a mark for the next start", make_file(VOLUME "/started four times", 0, 0), 0);
    check("which is on the disk", sync_volume(VOLUME), 0);
    check("an unmount that cannot leave its last block says so", unmount_volume(), -IOFAILED);
    check("the volume is there still", check_file(KEEP "/large", 30, 20 * MIB + 77), 0);
    check("and goes when it is asked again", unmount_volume(), 0);
}

static int finish(void)
{
    if (failures == 0)
        say("apfswrite: all checks passed\n");
    return failures == 0 ? 42 : 44;
}

static int restart(void)
{
    const int result = finish();

    if (result != 42)
        return result;
    trap(SYS_reboot, 0, 0, 0, 0, 0, 0);
    rest(60000000);
    return 44;
}

#ifdef ON_MACOS
int t0_main(long *stack)
{
    (void)stack;
    return 44;
}

int main(void)
{
    check_kept();
    if (get_status(VOLUME "/started twice") == 0)
        check_cut();
    return finish() == 42 ? 0 : 1;
}
#else
int t0_main(long *stack)
{
    long started;

    (void)stack;
    if (t0_open("/dev/console", O_RDWR, 0) != 0 || trap(41, 0, 0, 0, 0, 0, 0) != 1)
        return 43;
    trap(41, 0, 0, 0, 0, 0, 0);
    say("apfswrite: begin\n");
    if (mount_volume(0) != 0) {
        check("the volume is mounted", 0, 1);
        return 44;
    }
    started = get_status(VOLUME "/started four times") == 0    ? 5
              : get_status(VOLUME "/started three times") == 0 ? 4
              : get_status(VOLUME "/started twice") == 0       ? 3
              : get_status(VOLUME "/started once") == 0        ? 2
                                                               : 1;
    say("apfswrite: start ");
    say_number(started);
    say("\n");
    if (started >= 4) {
        if (started == 4)
            check_last();
        else
            check_broken();
        return restart();
    }
    check_root(started == 1);
    if (started == 1) {
        check("unmount", unmount_volume(), 0);
        check_mounts();
        check_contents();
        check_names();
        check_links();
        check_attributes();
        check_space();
        check_promises();
        make_kept();
        check("a mark for the next start", make_file(VOLUME "/started once", 0, 0), 0);
        return restart();
    }
    check_kept();
    if (started == 2) {
        measure();
        check_together();
        call2(SYS_mkdir, CUT, (void *)0755);
        call2(SYS_mkdir, CUT "/churn", (void *)0755);
        check("a mark for the next start", make_file(VOLUME "/started twice", 0, 0), 0);
        trap(SYS_sync, 0, 0, 0, 0, 0, 0);
        if (trap(SYS_getpid, 0, 0, 0, 0, 0, 0) == 1 && finish() == 42) {
            const long child = trap(SYS_fork, 0, 0, 0, 0, 0, 0);

            if (child >= 0 && trap(SYS_getpid, 0, 0, 0, 0, 0, 0) != 1) {
                check("they only stop with the machine", in_parallel(4, writes_until_the_end), -1);
                return 0;
            }
            rest(12000000);
            say("apfswrite: now the power goes\n");
            rest(600000000);
        }
        return 44;
    }
    check_cut();
    check("a mark for the next start", make_file(VOLUME "/started three times", 0, 0), 0);
    return restart();
}
#endif
