/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Checks the storage stack from a program: an NVMe controller, IOStorageFamily's
 * block storage driver and partition scheme, and the nodes in /dev. The first
 * start writes areas of the first partition (layout.h) and reads them back; a
 * start that finds the mark of an earlier one checks that all is still there,
 * and then ends the machine by reboot(2) instead of its own exit.
 *
 * It starts as init, on Tests/boot/t0/start.S, prints a line per check and exits
 * 42, or 44 if a check failed.
 */

#include "layout.h"

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

extern long trap(long number, long a, long b, long c, long d, long e, long f);
extern long t0_write(int fd, const void *buf, unsigned long len);
extern long t0_open(const char *path, int flags, int mode);
int t0_main(long *stack);

/* bsd/kern/syscalls.master */
enum {
    SYS_exit = 1,
    SYS_fork = 2,
    SYS_close = 6,
    SYS_wait4 = 7,
    SYS_getpid = 20,
    SYS_ioctl = 54,
    SYS_reboot = 55,
    SYS_select = 93,
    SYS_fsync = 95,
    SYS_gettimeofday = 116,
    SYS_pread = 153,
    SYS_pwrite = 154,
};

/* sys/disk.h: a group 'd' command that reads or writes `size` bytes. */
#define READS(n, size) (0x40000000l | (size) << 16 | 'd' << 8 | (n))
#define WRITES(n, size) (0x80000000l | (size) << 16 | 'd' << 8 | (n))
#define GET_BLOCK_SIZE READS(24, 4l)
#define GET_BLOCK_COUNT READS(25, 8l)
#define IS_WRITABLE READS(29, 4l)
#define GET_MAX_READ READS(70, 8l)
#define GET_ALIGNMENT READS(74, 8l)
#define GET_FEATURES READS(76, 4l)
#define SYNCHRONIZE WRITES(22, 24l)
#define SYNCHRONIZE_CACHE (0x20000000l | 'd' << 8 | 22)
#define UNMAP WRITES(31, 16l)
#define FEATURE_UNMAP 0x10

#define IO 5
#define INVAL 22
#define P(x) ((long)(x))
#define MIB 0x100000ull

struct extent {
    u64 offset, length;
};
struct unmap {
    struct extent *extents;
    u32 count, options;
};
struct synchronize {
    u64 offset, length;
    u32 options, reserved;
};

static int failures;
static _Alignas(16384) u8 buffer[MIB + 16384];

static void say(const char *s)
{
    unsigned long n = 0;

    while (s[n] != 0)
        n++;
    t0_write(1, s, n);
}

static void say_number(long long n)
{
    char digits[24];
    int at = sizeof(digits) - 1;
    u64 v = n < 0 ? 0ull - (u64)n : (u64)n;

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
    say("disk: ");
    say(what);
    if (got == want) {
        say(": ok\n");
        return;
    }
    failures++;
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
    long time[2] = {0, us};

    trap(SYS_select, 0, 0, 0, 0, P(time), 0);
}

static long read_at(int fd, void *to, u64 size, u64 at)
{
    return trap(SYS_pread, fd, P(to), (long)size, (long)at, 0, 0);
}

static long write_at(int fd, const void *from, u64 size, u64 at)
{
    return trap(SYS_pwrite, fd, P(from), (long)size, (long)at, 0, 0);
}

/* A word anywhere in memory. */
struct anywhere {
    u64 word;
} __attribute__((packed));

static u8 byte_at(u64 at)
{
    return (u8)(word_at(at & ~7ull) >> 8 * (at & 7));
}

/* The bytes of `at`, which need not be where a word begins. */
static void fill(u8 *p, u64 at, u64 size)
{
    u64 i = 0;

    for (; at % 8 == 0 && size - i >= 8; i += 8)
        ((struct anywhere *)(void *)(p + i))->word = word_at(at + i);
    for (; i < size; i++)
        p[i] = byte_at(at + i);
}

static u64 differences(const u8 *p, u64 at, u64 size)
{
    u64 wrong = 0, i = 0;

    for (; at % 8 == 0 && size - i >= 8; i += 8)
        wrong += ((const struct anywhere *)(const void *)(p + i))->word != word_at(at + i);
    for (; i < size; i++)
        wrong += p[i] != byte_at(at + i);
    return wrong;
}

static void clear(u8 *p, u64 size)
{
    for (u64 i = 0; i < size; i++)
        p[i] = 0x5a;
}

/* The driver starts while the root is mounted, so its nodes may come later. */
static int open_node(const char *path)
{
    long fd = -1;

    for (int tries = 0; tries < 300 && (fd = t0_open(path, 2, 0)) < 0; tries++)
        rest(100000);
    check(path, fd >= 0, 1);
    return (int)fd;
}

static u64 ask(int fd, long command)
{
    u64 value = 0;
    long error = trap(SYS_ioctl, fd, command, P(&value), 0, 0, 0);

    return error == 0 ? value : (u64)error;
}

static void describe(int whole, int part, int other)
{
    check("the size of a block", (long long)ask(whole, GET_BLOCK_SIZE), SECTOR);
    check("the blocks of the disk", (long long)ask(whole, GET_BLOCK_COUNT), DISK_SECTORS);
    check("those of the first partition", (long long)ask(part, GET_BLOCK_COUNT), PART1_SECTORS);
    check("and of the second", (long long)ask(other, GET_BLOCK_COUNT), PART2_SECTORS);
    check("it can be written", (long long)ask(part, IS_WRITABLE), 1);
    check("it can trim", (long long)(ask(part, GET_FEATURES) & FEATURE_UNMAP), FEATURE_UNMAP);
    check("the alignment it asks for", (long long)ask(part, GET_ALIGNMENT), 4);
    say("disk: up to ");
    say_number((long long)ask(part, GET_MAX_READ) / 1024);
    say(" KiB in a request\n");
}

static void rate(const char *what, u64 amount, u64 since, const char *unit)
{
    u64 us = microseconds() - since;

    say("disk: ");
    say(what);
    say(" ");
    say_number((long long)(amount * 1000000 / (us ? us : 1)));
    say(unit);
}

static void read_stream(int fd)
{
    u64 wrong = 0, short_ones = 0, spent = 0;

    for (u64 at = 0; at < STREAM_SIZE; at += MIB) {
        u64 from = microseconds();

        short_ones += read_at(fd, buffer, MIB, STREAM_AT + at) != (long)MIB;
        spent += microseconds() - from;
        wrong += differences(buffer, STREAM_AT + at, MIB);
    }
    check("read 32 MiB", (long long)short_ones, 0);
    check("as they were written", (long long)wrong, 0);
    rate("reads", STREAM_SIZE / MIB, microseconds() - spent, " MiB/s\n");
}

static void write_stream(int fd)
{
    u64 short_ones = 0, spent = 0;

    for (u64 at = 0; at < STREAM_SIZE; at += MIB) {
        u64 from;

        fill(buffer, STREAM_AT + at, MIB);
        from = microseconds();
        short_ones += write_at(fd, buffer, MIB, STREAM_AT + at) != (long)MIB;
        spent += microseconds() - from;
    }
    check("write 32 MiB", (long long)short_ones, 0);
    rate("writes", STREAM_SIZE / MIB, microseconds() - spent, " MiB/s\n");
}

/*
 * Eight processes at once, each with every eighth block, in an order of its
 * own: many commands in flight, answered in any order.
 */
#define WORKERS 8u
#define RANDOM_BLOCKS (RANDOM_SIZE / 4096)

enum { VERIFY, WRITE, ONLY_READ };

static int work(int fd, u32 me, int how)
{
    const u32 mine = RANDOM_BLOCKS / WORKERS;
    int wrong = 0;

    for (u32 i = 0; i < mine; i++) {
        /* An odd factor visits each block once, for `mine` is a power of two. */
        const u64 at = RANDOM_AT + 4096ull * (WORKERS * (i * 77 % mine) + me);

        if (how == ONLY_READ) {
            wrong += read_at(fd, buffer, 4096, at) != 4096;
            continue;
        }
        if (how == WRITE) {
            fill(buffer, at, 4096);
            wrong += write_at(fd, buffer, 4096, at) != 4096;
        }
        clear(buffer, 4096);
        wrong += read_at(fd, buffer, 4096, at) != 4096 || differences(buffer, at, 4096) != 0;
    }
    return wrong > 100 ? 100 : wrong;
}

static void at_random(int fd, int how)
{
    const u64 from = microseconds();
    long wrong = 0, ended = 0;

    for (u32 i = 0; i < WORKERS; i++) {
        long pid = trap(SYS_fork, 0, 0, 0, 0, 0, 0);

        if (trap(SYS_getpid, 0, 0, 0, 0, 0, 0) != 1) {
            trap(SYS_exit, work(fd, i, how), 0, 0, 0, 0, 0);
            __builtin_trap();
        }
        wrong += pid < 0;
    }
    for (u32 i = 0; i < WORKERS; i++) {
        int status = 0;

        ended += trap(SYS_wait4, -1, P(&status), 0, 0, 0, 0) > 0;
        wrong += status;
    }
    if (how == ONLY_READ)
        rate("eight processes do", RANDOM_BLOCKS, from, " reads of 4 KiB/s\n");
    check("eight processes at once", ended, WORKERS);
    check("each block is its own", wrong, 0);
}

/* What a request costs when there is no other. */
static void one_by_one(int fd)
{
    const u64 from = microseconds();
    const u32 count = RANDOM_BLOCKS / 2;
    long wrong = 0;

    for (u32 i = 0; i < count; i++)
        wrong += read_at(fd, buffer, 4096, RANDOM_AT + 4096ull * (i * 77 % RANDOM_BLOCKS)) != 4096;
    rate("one process does", count, from, " reads of 4 KiB/s\n");
    check("one after the other", wrong, 0);
}

/* Memory that begins anywhere, which the controller cannot be told of. */
static void uneven(int fd, int writes)
{
    long short_ones = 0;
    u64 wrong = 0, at = UNEVEN_AT;

    for (u32 i = 0; i < 16; i++, at += 65536) {
        u8 *odd = buffer + 2 * i + 1;

        if (writes) {
            fill(odd, at, 65536);
            short_ones += write_at(fd, odd, 65536, at) != 65536;
        }
        clear(buffer, 65536 + 64);
        short_ones += read_at(fd, odd, 65536, at) != 65536;
        wrong += differences(odd, at, 65536);
        wrong += odd[-1] != 0x5a || odd[65536] != 0x5a;
    }
    check("memory at odd addresses", short_ones, 0);
    check("nothing beside it is touched", (long long)wrong, 0);
}

static void buffered(int fd, int writes)
{
    long short_ones = 0;
    u64 wrong = 0;

    for (u64 at = 0; writes && at < BUFFERED_SIZE;) {
        u64 size = 7777;

        if (size > BUFFERED_SIZE - at)
            size = BUFFERED_SIZE - at;
        fill(buffer, BUFFERED_AT + at, size);
        short_ones += write_at(fd, buffer, size, BUFFERED_AT + at) != (long)size;
        at += size;
    }
    if (writes)
        check("fsync", trap(SYS_fsync, fd, 0, 0, 0, 0, 0), 0);
    short_ones += read_at(fd, buffer, BUFFERED_SIZE, BUFFERED_AT) != (long)BUFFERED_SIZE;
    wrong = differences(buffer, BUFFERED_AT, BUFFERED_SIZE);
    check("bytes through the buffer cache", short_ones, 0);
    check("come back", (long long)wrong, 0);
}

static void edges(int fd)
{
    const u64 end = PART1_SECTORS * SECTOR;

    check("the last block", read_at(fd, buffer, SECTOR, end - SECTOR), SECTOR);
    check("a read at the end", read_at(fd, buffer, SECTOR, end), 0);
    check("a write past the end", write_at(fd, buffer, SECTOR, end + SECTOR), -IO);
    check("a part of a block", read_at(fd, buffer, 100, 0), -INVAL);
}

static void trim(int fd, int writes)
{
    struct extent extent = {TRIMMED_AT + 4096, TRIMMED_SIZE - 8192};
    struct unmap unmap = {&extent, 1, 0};
    u64 wrong = 0;

    if (writes) {
        fill(buffer, TRIMMED_AT, TRIMMED_SIZE);
        check("write what is trimmed", write_at(fd, buffer, TRIMMED_SIZE, TRIMMED_AT),
              TRIMMED_SIZE);
        check("trim", trap(SYS_ioctl, fd, UNMAP, P(&unmap), 0, 0, 0), 0);
    }
    check("read around it", read_at(fd, buffer, TRIMMED_SIZE, TRIMMED_AT), TRIMMED_SIZE);
    wrong = differences(buffer, TRIMMED_AT, 4096) +
            differences(buffer + TRIMMED_SIZE - 4096, TRIMMED_AT + TRIMMED_SIZE - 4096, 4096);
    check("its neighbours stay", (long long)wrong, 0);
}

int t0_main(long *stack)
{
    struct synchronize all = {0, 0, 0, 0};
    u64 *mark = (u64 *)(void *)buffer;
    int whole, part, other, block, first;

    (void)stack;
    if (t0_open("/dev/console", 2, 0) != 0 || t0_open("/dev/console", 2, 0) != 1 ||
        t0_open("/dev/console", 2, 0) != 2)
        return 43;
    say("disk: begin\n");
    part = open_node("/dev/rdisk0s1");
    other = open_node("/dev/rdisk0s2");
    block = open_node("/dev/disk0s1");
    if (part < 0 || other < 0 || block < 0)
        return 44;
    /* The whole disk is in use by its partitions: it can only be read. */
    whole = (int)t0_open("/dev/rdisk0", 0, 0);
    describe(whole, part, other);

    check("read the mark", read_at(part, buffer, 4096, MARK_AT), 4096);
    first = *mark != MARK;
    say(first ? "disk: the first start\n" : "disk: a later start, the disk has its mark\n");
    if (first)
        write_stream(part);
    read_stream(part);
    at_random(part, first ? WRITE : VERIFY);
    one_by_one(part);
    at_random(part, ONLY_READ);
    uneven(part, first);
    buffered(block, first);
    trim(part, first);
    edges(part);
    if (first) {
        clear(buffer, 4096);
        *mark = MARK;
        check("write the mark", write_at(part, buffer, 4096, MARK_AT), 4096);
    }
    check("flush", trap(SYS_ioctl, part, SYNCHRONIZE_CACHE, 0, 0, 0, 0), 0);
    check("and in the newer way", trap(SYS_ioctl, part, SYNCHRONIZE, P(&all), 0, 0, 0), 0);
    say(failures == 0 ? "disk: all checks passed\n" : "disk: some checks failed\n");
    say("disk: done\n");
    if (!first && failures == 0)
        trap(SYS_reboot, 0, 0, 0, 0, 0, 0);
    return failures == 0 ? 42 : 44;
}
