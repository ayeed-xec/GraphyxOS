/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What a program without a library needs of the kernel: the numbers of its calls, its structures,
 * and a few lines to print with. The calls return the result, or the errno value negated.
 */

#ifndef SYSTEM_H
#define SYSTEM_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

extern long trap(long number, long a, long b, long c, long d, long e, long f);
extern long t0_write(int fd, const void *buf, unsigned long len);
extern long t0_open(const char *path, int flags, int mode);

/* bsd/kern/syscalls.master */
enum {
    SYS_exit = 1,
    SYS_fork = 2,
    SYS_read = 3,
    SYS_close = 6,
    SYS_wait4 = 7,
    SYS_link = 9,
    SYS_unlink = 10,
    SYS_mknod = 14,
    SYS_chmod = 15,
    SYS_chown = 16,
    SYS_getpid = 20,
    SYS_setuid = 23,
    SYS_chflags = 34,
    SYS_sync = 36,
    SYS_reboot = 55,
    SYS_symlink = 57,
    SYS_readlink = 58,
    SYS_msync = 65,
    SYS_munmap = 73,
    SYS_madvise = 75,
    SYS_fcntl = 92,
    SYS_select = 93,
    SYS_fsync = 95,
    SYS_gettimeofday = 116,
    SYS_rename = 128,
    SYS_mkfifo = 132,
    SYS_mkdir = 136,
    SYS_rmdir = 137,
    SYS_utimes = 138,
    SYS_pread = 153,
    SYS_pwrite = 154,
    SYS_unmount = 159,
    SYS_mount = 167,
    SYS_mmap = 197,
    SYS_lseek = 199,
    SYS_truncate = 200,
    SYS_ftruncate = 201,
    SYS_getattrlist = 220,
    SYS_fgetattrlist = 228,
    SYS_getxattr = 234,
    SYS_setxattr = 236,
    SYS_removexattr = 238,
    SYS_listxattr = 240,
    SYS_fsctl = 242,
    SYS_sysctlbyname = 274,
    SYS_stat64 = 338,
    SYS_fstat64 = 339,
    SYS_lstat64 = 340,
    SYS_getdirentries64 = 344,
    SYS_statfs64 = 345,
    SYS_fsgetpath = 427,
    SYS_renameatx_np = 488,
};

/* errno(2) */
enum {
    NOTPERMITTED = 1,
    NOENT = 2,
    IOFAILED = 5,
    NXIO = 6,
    BADF = 9,
    ACCES = 13,
    FAULT = 14,
    BUSY = 16,
    EXIST = 17,
    NOTDIR = 20,
    ISDIR = 21,
    INVAL = 22,
    NOSPC = 28,
    ROFS = 30,
    NAMETOOLONG = 63,
    NOTEMPTY = 66,
    ILSEQ = 92,
    NOATTR = 93,
};

/* open(2), fcntl(2), rename(2), mount(2), mmap(2), chflags(2) */
enum {
    O_RDONLY = 0,
    O_WRONLY = 1,
    O_RDWR = 2,
    O_APPEND = 8,
    O_CREAT = 0x200,
    O_TRUNC = 0x400,
    O_EXCL = 0x800,
    F_PREALLOCATE = 42,
    F_NOCACHE = 48,
    F_FULLFSYNC = 51,
    F_BARRIERFSYNC = 85,
    F_PUNCHHOLE = 99,
    FSCTL_SYNC_FULLSYNC = 1,
    FSCTL_SYNC_WAIT = 2,
    RENAME_SWAP = 2,
    RENAME_EXCL = 4,
    MNT_RDONLY = 1,
    MNT_UPDATE = 0x10000,
    MNT_FORCE = 0x80000,
    PROT_READ = 1,
    PROT_WRITE = 2,
    MAP_SHARED = 1,
    MAP_PRIVATE = 2,
    MAP_ANON = 0x1000,
    SEEK_HOLE = 3,
    MADV_RANDOM = 1,
    MS_INVALIDATE = 2,
    MS_ASYNC = 0x1,
    MS_SYNC = 0x10,
    UF_IMMUTABLE = 2,
    UF_COMPRESSED = 0x20,
    UF_HIDDEN = 0x8000,
};

#define FSCTL_SYNC_VOLUME 0x80044101l /* fsctl(2) */
#define FSCTL_NEXT_LINK 0xc0084a0al   /* as bsd/vfs/vfs_fsevents.c has it */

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

/* getattrlist(2): what is asked for, and the answer to just that. */
struct attribute_list {
    u16 count, reserved;
    u32 common, volume, directory, file, extended;
};

struct link_answer {
    u32 length, returned[5];
    int name_at;
    u32 name_length, object[2];
    u64 file, parent, link;
    char text[1024];
} __attribute__((packed));

struct preallocation {
    u32 flags;
    int mode;
    long long offset, length, allocated;
};

struct hole {
    u32 flags, reserved;
    long long offset, length;
};

#define P(x) ((long)(x))
#define MIB 0x100000ull

#endif
