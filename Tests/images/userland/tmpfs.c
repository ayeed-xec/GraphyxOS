/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* tmpfs: what a program can do with files, on a volume of its own and on a small one. */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach_debug/mach_debug.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/clonefile.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include <uuid/uuid.h>

#include "check.h"

#define FAILS(call, code) CHECK((call) == -1 && errno == (code))

extern char **environ;

static char page[65536];

static void fill(char *at, size_t length, unsigned seed)
{
    for (size_t i = 0; i < length; i++)
        at[i] = (char)((i * 31 + (i >> 8) * 7 + seed) & 0xff);
}

static int run(const char *program, const char *a, const char *b, const char *c, const char *d,
               const char *e, const char *f)
{
    char *const arguments[] = {(char *)(uintptr_t)program, (char *)(uintptr_t)a,
                               (char *)(uintptr_t)b,       (char *)(uintptr_t)c,
                               (char *)(uintptr_t)d,       (char *)(uintptr_t)e,
                               (char *)(uintptr_t)f,       NULL};
    pid_t child;
    int status;

    fflush(stdout);
    if (posix_spawn(&child, program, NULL, NULL, arguments, environ) != 0)
        return -1;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

static int make(const char *path, const char *text)
{
    const int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    const ssize_t length = (ssize_t)strlen(text);
    int ok;

    if (fd < 0)
        return 0;
    ok = write(fd, text, (size_t)length) == length;
    return close(fd) == 0 && ok;
}

static int holds(const char *path, const char *text)
{
    char got[256];
    const int fd = open(path, O_RDONLY);
    ssize_t n;

    if (fd < 0)
        return 0;
    n = read(fd, got, sizeof(got));
    close(fd);
    return n == (ssize_t)strlen(text) && memcmp(got, text, (size_t)n) == 0;
}

static ino_t number_of(const char *path)
{
    struct stat st;

    return lstat(path, &st) == 0 ? st.st_ino : 0;
}

static int count(const char *path)
{
    DIR *d = opendir(path);
    int n = 0;

    if (d == NULL)
        return -1;
    while (readdir(d) != NULL)
        n++;
    closedir(d);
    return n;
}

static void mounting(void)
{
    struct statfs fs;
    struct stat st;

    CHECK(run("/sbin/mount_tmpfs", "-x", NULL, NULL, NULL, NULL, NULL) == 64);
    CHECK(run("/sbin/mount_tmpfs", "/missing", NULL, NULL, NULL, NULL, NULL) != 0);
    CHECK(run("/sbin/mount_tmpfs", "-s", "1", "/tmp", NULL, NULL, NULL) != 0);
    CHECK(run("/sbin/mount_tmpfs", "/tmp", NULL, NULL, NULL, NULL, NULL) == 0);
    CHECK(statfs("/tmp", &fs) == 0);
    CHECK(strcmp(fs.f_fstypename, "tmpfs") == 0);
    CHECK(strcmp(fs.f_mntfromname, "tmpfs") == 0);
    CHECK(strcmp(fs.f_mntonname, "/private/tmp") == 0);
    CHECK((fs.f_flags & (MNT_LOCAL | MNT_RDONLY)) == MNT_LOCAL);
    CHECK(fs.f_blocks != 0 && fs.f_bfree <= fs.f_blocks && fs.f_ffree < fs.f_files);
    CHECK(stat("/tmp", &st) == 0 && st.st_mode == (S_IFDIR | 01777) && st.st_nlink == 2);
    CHECK(chdir("/tmp") == 0);
}

static void files(void)
{
    char got[sizeof(page)];
    struct timeval times[2] = {{1000, 0}, {2000, 0}};
    struct stat st;
    int fd;
    int other;

    fill(page, sizeof(page), 1);
    fd = open("file", O_CREAT | O_EXCL | O_RDWR, 0640);
    CHECK(fd >= 0);
    FAILS(open("file", O_CREAT | O_EXCL | O_RDWR, 0640), EEXIST);
    CHECK(write(fd, page, 5000) == 5000);
    CHECK(pwrite(fd, page + 5000, sizeof(page) - 5000, 5000) == (ssize_t)sizeof(page) - 5000);
    CHECK(pread(fd, got, sizeof(got), 0) == (ssize_t)sizeof(got));
    CHECK(memcmp(got, page, sizeof(page)) == 0);
    CHECK(pread(fd, got, sizeof(got), (off_t)sizeof(page) - 3) == 3);
    CHECK(pread(fd, got, 1, (off_t)sizeof(page)) == 0);
    CHECK(pwrite(fd, "middle", 6, 16381) == 6);
    CHECK(pread(fd, got, 8, 16380) == 8 && memcmp(got + 1, "middle", 6) == 0 &&
          got[0] == page[16380] && got[7] == page[16387]);
    CHECK(fstat(fd, &st) == 0 && st.st_size == (off_t)sizeof(page) && st.st_nlink == 1 &&
          st.st_mode == (S_IFREG | 0640) && st.st_blocks == (blkcnt_t)(sizeof(page) / 512));

    /* What a shorter file had must not come back. */
    CHECK(ftruncate(fd, 100) == 0 && ftruncate(fd, 40000) == 0);
    CHECK(pread(fd, got, sizeof(got), 0) == 40000);
    CHECK(memcmp(got, page, 100) == 0);
    for (other = 100; other < 40000 && got[other] == 0; other++)
        continue;
    CHECK(other == 40000);
    FAILS(ftruncate(fd, -1), EINVAL);

    other = open("file", O_WRONLY | O_APPEND);
    CHECK(other >= 0 && write(other, "end", 3) == 3 && close(other) == 0);
    CHECK(pread(fd, got, 10, 40000) == 3 && memcmp(got, "end", 3) == 0);
    CHECK(fsync(fd) == 0 && fcntl(fd, F_FULLFSYNC) == 0);

    /* The pages go to the store and come back from there. */
    CHECK(pwrite(fd, page, sizeof(page), 0) == (ssize_t)sizeof(page));
    {
        char *map = mmap(NULL, sizeof(page), PROT_READ, MAP_SHARED, fd, 0);

        CHECK(map != MAP_FAILED);
        CHECK(msync(map, sizeof(page), MS_SYNC | MS_INVALIDATE) == 0);
        CHECK(memcmp(map, page, sizeof(page)) == 0);
        CHECK(msync(map, sizeof(page), MS_SYNC | MS_INVALIDATE) == 0);
        CHECK(munmap(map, sizeof(page)) == 0);
    }
    CHECK(pread(fd, got, sizeof(got), 0) == (ssize_t)sizeof(got) &&
          memcmp(got, page, sizeof(page)) == 0);

    /* A file without a name lives as long as it is open. */
    CHECK(unlink("file") == 0);
    FAILS(open("file", O_RDONLY), ENOENT);
    CHECK(fstat(fd, &st) == 0 && st.st_nlink == 0);
    CHECK(pread(fd, got, 10, 7) == 10 && memcmp(got, page + 7, 10) == 0);
    CHECK(close(fd) == 0);

    CHECK(make("file", "text"));
    CHECK(chmod("file", 0400) == 0 && chown("file", 501, 20) == 0 && utimes("file", times) == 0);
    CHECK(stat("file", &st) == 0 && st.st_mode == (S_IFREG | 0400) && st.st_uid == 501 &&
          st.st_gid == 20 && st.st_atimespec.tv_sec == 1000 && st.st_mtimespec.tv_sec == 2000);
    CHECK(chflags("file", UF_IMMUTABLE) == 0);
    FAILS(unlink("file"), EPERM);
    CHECK(chflags("file", 0) == 0 && unlink("file") == 0);
}

static void names(void)
{
    char longest[1024];
    char name[32];
    char path[MAXPATHLEN];
    struct dirent *e;
    int entries = 0;
    DIR *d;
    int fd;

    CHECK(make("Name", "a"));
    CHECK(holds("nAME", "a"));
    FAILS(open("NAME", O_CREAT | O_EXCL | O_WRONLY, 0644), EEXIST);
    fd = open("NAME", O_RDONLY);
    CHECK(fcntl(fd, F_GETPATH, path) == 0 && strcmp(path, "/private/tmp/Name") == 0);
    close(fd);
    CHECK(rename("Name", "NAME") == 0);
    fd = open("name", O_RDONLY);
    CHECK(fcntl(fd, F_GETPATH, path) == 0 && strcmp(path, "/private/tmp/NAME") == 0);
    close(fd);
    CHECK(pathconf("NAME", _PC_CASE_SENSITIVE) == 0 && pathconf("NAME", _PC_NAME_MAX) == 255);
    CHECK(unlink("name") == 0);

    /* One letter, written as one character and as two. */
    CHECK(make("caf\xc3\xa9", "b") && holds("CAFE\xcc\x81", "b") && unlink("cafe\xcc\x81") == 0);
    FAILS(open("bad\xff", O_CREAT | O_WRONLY, 0644), EILSEQ);
    memset(longest, 'x', sizeof(longest));
    longest[255] = 0;
    CHECK(make(longest, "c") && unlink(longest) == 0);
    longest[255] = 'x';
    longest[256] = 0;
    FAILS(open(longest, O_CREAT | O_WRONLY, 0644), ENAMETOOLONG);

    /* Every name once, while the names that were read go away. */
    CHECK(mkdir("many", 0755) == 0);
    for (int i = 0; i < 1000; i++) {
        snprintf(name, sizeof(name), "many/%d", i);
        if (!make(name, ""))
            break;
        entries++;
    }
    CHECK(entries == 1000 && count("many") == 1002);
    FAILS(rmdir("many"), ENOTEMPTY);
    d = opendir("many");
    entries = 0;
    while (d != NULL && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "many/%s", e->d_name);
        if (e->d_type != DT_REG || e->d_ino != number_of(path) || unlink(path) != 0)
            break;
        entries++;
    }
    CHECK(entries == 1000);
    CHECK(d != NULL && closedir(d) == 0 && count("many") == 2);
    CHECK(rmdir("many") == 0);
}

static void directories(void)
{
    char path[MAXPATHLEN];
    struct stat st;

    CHECK(mkdir("a", 0755) == 0 && mkdir("a/b", 0755) == 0 && mkdir("c", 0755) == 0);
    CHECK(stat("a", &st) == 0 && st.st_nlink == 3);
    CHECK(make("a/b/one", "1"));
    FAILS(rename("a", "a/b/a"), EINVAL);
    FAILS(rename("a", "a/a"), EINVAL);
    CHECK(chdir("a/b") == 0);
    CHECK(rename("/tmp/a/b", "/tmp/c/d") == 0);
    CHECK(getcwd(path, sizeof(path)) != NULL && strcmp(path, "/private/tmp/c/d") == 0);
    CHECK(number_of("..") == number_of("/tmp/c") && holds("one", "1"));
    FAILS(rename("/tmp/c/d", "/tmp/c"), ENOTEMPTY);
    CHECK(chdir("/tmp") == 0);

    CHECK(rename("c/d", "a") == 0); /* in place of an empty one */
    CHECK(holds("a/one", "1") && count("c") == 2);
    CHECK(make("file", "f"));
    FAILS(rename("a", "file"), ENOTDIR);
    FAILS(rename("file", "c"), EISDIR);
    CHECK(rename("file", "a/one") == 0 && holds("a/one", "f"));
    FAILS(open("file", O_RDONLY), ENOENT);
    CHECK(make("other", "o"));
    FAILS(renamex_np("other", "a/one", RENAME_EXCL), EEXIST);
    CHECK(renamex_np("other", "a/one", RENAME_SWAP) == 0);
    CHECK(holds("a/one", "o") && holds("other", "f"));
    CHECK(renamex_np("a", "c", RENAME_SWAP) == 0 && holds("c/one", "o") && count("a") == 2);
    CHECK(renamex_np("other", "new", RENAME_EXCL) == 0 && holds("new", "f"));

    /* A working directory that was removed. */
    CHECK(chdir("a") == 0 && rmdir("/tmp/a") == 0);
    FAILS(open("x", O_CREAT | O_WRONLY, 0644), ENOENT);
    CHECK(chdir("/tmp") == 0);
    CHECK(unlink("c/one") == 0 && rmdir("c") == 0 && unlink("new") == 0);
    CHECK(count(".") == 2);
}

static void links(void)
{
    char target[64];
    struct stat st;
    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "socket"};
    int server;
    int client;
    int fd;

    CHECK(make("one", "text") && mkdir("dir", 0755) == 0);
    CHECK(link("one", "dir/two") == 0);
    CHECK(stat("dir/two", &st) == 0 && st.st_nlink == 2 && st.st_ino == number_of("one"));
    FAILS(link("dir", "three"), EPERM);
    FAILS(link("one", "dir/two"), EEXIST);
    CHECK(rename("one", "dir/two") == 0 && holds("one", "text")); /* one file: nothing to do */
    CHECK(unlink("one") == 0 && holds("dir/two", "text"));
    CHECK(stat("dir/two", &st) == 0 && st.st_nlink == 1);

    CHECK(symlink("dir/two", "soft") == 0);
    CHECK(lstat("soft", &st) == 0 && S_ISLNK(st.st_mode) && st.st_size == 7);
    CHECK(readlink("soft", target, sizeof(target)) == 7 && memcmp(target, "dir/two", 7) == 0);
    CHECK(holds("soft", "text"));
    CHECK(unlink("soft") == 0 && unlink("dir/two") == 0 && rmdir("dir") == 0);

    CHECK(mkfifo("fifo", 0600) == 0);
    fd = open("fifo", O_RDWR);
    CHECK(fd >= 0 && write(fd, "ab", 2) == 2 && read(fd, target, 2) == 2 && target[1] == 'b');
    CHECK(close(fd) == 0 && unlink("fifo") == 0);

    server = socket(AF_UNIX, SOCK_STREAM, 0);
    client = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(server, (struct sockaddr *)&address, sizeof(address)) == 0);
    CHECK(listen(server, 1) == 0);
    CHECK(connect(client, (struct sockaddr *)&address, sizeof(address)) == 0);
    CHECK(close(client) == 0 && close(server) == 0 && unlink("socket") == 0);

    CHECK(make("lock", ""));
    server = open("lock", O_RDWR);
    client = open("lock", O_RDWR);
    CHECK(flock(server, LOCK_EX) == 0);
    FAILS(flock(client, LOCK_EX | LOCK_NB), EWOULDBLOCK);
    CHECK(close(server) == 0 && flock(client, LOCK_EX | LOCK_NB) == 0 && close(client) == 0);
    CHECK(unlink("lock") == 0);
}

static void attributes(void)
{
    char got[64];

    CHECK(make("file", ""));
    CHECK(setxattr("file", "user.a", "value", 5, 0, XATTR_CREATE) == 0);
    FAILS(setxattr("file", "user.a", "value", 5, 0, XATTR_CREATE), EEXIST);
    FAILS(setxattr("file", "user.b", "value", 5, 0, XATTR_REPLACE), ENOATTR);
    CHECK(getxattr("file", "user.a", NULL, 0, 0, 0) == 5);
    CHECK(getxattr("file", "user.a", got, sizeof(got), 0, 0) == 5 && memcmp(got, "value", 5) == 0);
    FAILS(getxattr("file", "user.a", got, 2, 0, 0), ERANGE);
    CHECK(setxattr("file", "user.a", "xy", 2, 0, 0) == 0);
    CHECK(getxattr("file", "user.a", got, sizeof(got), 0, 0) == 2 && memcmp(got, "xy", 2) == 0);
    CHECK(setxattr("file", XATTR_RESOURCEFORK_NAME, "resource", 8, 0, 0) == 0);
    CHECK(setxattr("file", XATTR_RESOURCEFORK_NAME, "fork", 4, 8, 0) == 0);
    CHECK(getxattr("file", XATTR_RESOURCEFORK_NAME, got, sizeof(got), 4, 0) == 8 &&
          memcmp(got, "urcefork", 8) == 0);
    CHECK(listxattr("file", NULL, 0, 0) == 7 + (ssize_t)sizeof(XATTR_RESOURCEFORK_NAME));
    CHECK(removexattr("file", XATTR_RESOURCEFORK_NAME, 0) == 0);
    CHECK(removexattr("file", "user.a", 0) == 0);
    FAILS(getxattr("file", "user.a", got, sizeof(got), 0, 0), ENOATTR);
    CHECK(listxattr("file", NULL, 0, 0) == 0);
    CHECK(unlink("file") == 0);
}

static void mappings(void)
{
    const size_t size = 4 * (size_t)getpagesize();
    char *map;
    char c;
    int fd;

    fd = open("map", O_CREAT | O_RDWR, 0644);
    CHECK(ftruncate(fd, (off_t)size - 100) == 0);
    map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED);
    strcpy(map + 10, "through the map");
    CHECK(pread(fd, page, 16, 10) == 16 && strcmp(page, "through the map") == 0);
    CHECK(pwrite(fd, "written", 8, (off_t)size / 2) == 8 && strcmp(map + size / 2, "written") == 0);

    /* What a map puts behind the end is not in the file when it grows. */
    map[size - 50] = 'x';
    CHECK(ftruncate(fd, (off_t)size) == 0);
    CHECK(pread(fd, &c, 1, (off_t)size - 50) == 1 && c == 0);

    /* A file read into and written from its own pages. */
    CHECK(pread(fd, map + size / 4, 64, 0) == 64 && strcmp(map + size / 4 + 10, map + 10) == 0);
    CHECK(pwrite(fd, map, size / 4, (off_t)(size / 4 * 3)) == (ssize_t)(size / 4) &&
          memcmp(map, map + size / 4 * 3, size / 4) == 0);

    CHECK(close(fd) == 0 && unlink("map") == 0);
    CHECK(strcmp(map + 10, "through the map") == 0);
    CHECK(munmap(map, size) == 0);
}

static void holes(void)
{
    const off_t unit = getpagesize();
    fpunchhole_t punch = {.fp_offset = 2 * unit, .fp_length = unit};
    fstore_t store = {F_ALLOCATEALL, F_PEOFPOSMODE, 0, 4 * unit, 0};
    struct stat st;
    char c = 1;
    int fd;

    fd = open("holes", O_CREAT | O_RDWR, 0644);
    CHECK(pwrite(fd, "x", 1, 1000 * unit) == 1);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 1000 * unit + 1 && st.st_blocks == unit / 512);
    CHECK(lseek(fd, 0, SEEK_DATA) == 1000 * unit && lseek(fd, 0, SEEK_HOLE) == 0);
    CHECK(pread(fd, &c, 1, 500 * unit) == 1 && c == 0);
    CHECK(ftruncate(fd, 0) == 0);
    fill(page, sizeof(page), 3);
    CHECK(write(fd, page, 4 * (size_t)unit) == 4 * unit || unit * 4 > (off_t)sizeof(page));
    CHECK(fcntl(fd, F_PUNCHHOLE, &punch) == 0);
    CHECK(pread(fd, &c, 1, 2 * unit + 5) == 1 && c == 0);
    CHECK(lseek(fd, 0, SEEK_HOLE) == 2 * unit && lseek(fd, 2 * unit, SEEK_DATA) == 3 * unit);
    CHECK(pread(fd, &c, 1, 3 * unit) == 1 && c == page[3 * unit]);
    CHECK(fcntl(fd, F_PREALLOCATE, &store) == 0 && store.fst_bytesalloc >= 4 * unit);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 4 * unit && st.st_blocks >= 7 * unit / 512);
    CHECK(close(fd) == 0 && unlink("holes") == 0);
}

static int copy(const char *from, const char *to, mode_t mode)
{
    const int in = open(from, O_RDONLY);
    const int out = open(to, O_CREAT | O_WRONLY, mode);
    ssize_t n;

    while ((n = read(in, page, sizeof(page))) > 0) {
        if (write(out, page, (size_t)n) != n)
            break;
    }
    close(in);
    return close(out) == 0 && n == 0;
}

static void programs(void)
{
    pid_t child;
    int status = -1;

    CHECK(copy("/bin/hello", "program", 0755));
    CHECK(run("/tmp/program", "x", NULL, NULL, NULL, NULL, NULL) == 0);
    CHECK(unlink("program") == 0);

    CHECK(make("secret", "s") && chmod("secret", 0600) == 0);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        int bad = setuid(501) != 0;

        bad |= open("secret", O_RDONLY) != -1 || errno != EACCES;
        /* The directory is sticky, so only the owner may take a name out of it. */
        bad |= unlink("secret") != -1 || (errno != EACCES && errno != EPERM);
        bad |= !make("mine", "m") || unlink("mine") != 0;
        bad |= mount("tmpfs", "/private/var/tmp", 0, NULL) != -1;
        _exit(bad);
    }
    CHECK(waitpid(child, &status, 0) == child && status == 0);
    CHECK(unlink("secret") == 0);
}

/* ---- Many at once ---- */

#define WORKERS 4
#define ROUNDS 300

static void *worker(void *argument)
{
    const int id = (int)(intptr_t)argument;
    char mine[32];
    char path[64];
    intptr_t bad = 0;

    snprintf(mine, sizeof(mine), "w%d", id);
    for (int i = 0; i < ROUNDS; i++) {
        /* Its own file, through both directories, among the others. */
        snprintf(path, sizeof(path), "%s/%s", i & 1 ? "left" : "right", mine);
        if (!make(path, mine) || !holds(path, mine)) {
            bad++;
        }
        else {
            char next[64];

            snprintf(next, sizeof(next), "%s/%s.moved", i & 1 ? "right" : "left", mine);
            bad += rename(path, next) != 0 || !holds(next, mine) || unlink(next) != 0;
        }
        /* And one that all of them make, move and remove. */
        close(open("left/shared", O_CREAT | O_RDWR, 0644));
        rename("left/shared", "right/shared");
        if (unlink("right/shared") != 0 && errno != ENOENT)
            bad++;
        /* Directories that change places. */
        rename("left/sub", "right/sub");
        rename("right/sub", "left/sub");
    }
    return (void *)bad;
}

static void crowds(void)
{
    pthread_t threads[WORKERS];
    intptr_t bad = 0;

    CHECK(mkdir("left", 0755) == 0 && mkdir("right", 0755) == 0 && mkdir("left/sub", 0755) == 0);
    for (int i = 0; i < WORKERS; i++)
        CHECK(pthread_create(&threads[i], NULL, worker, (void *)(intptr_t)i) == 0);
    for (int i = 0; i < WORKERS; i++) {
        void *result;

        CHECK(pthread_join(threads[i], &result) == 0);
        bad += (intptr_t)result;
    }
    CHECK(bad == 0);
    unlink("left/shared");
    unlink("right/shared");
    CHECK((rmdir("left/sub") == 0) != (rmdir("right/sub") == 0));
    CHECK(rmdir("left") == 0 && rmdir("right") == 0 && count(".") == 2);
}

/*
 * What mach_memory_info says of a counter, and the counter of the kernel's own address space.
 * <mach/vm_statistics.h> of xnu has them for the kernel and for Apple's zprint only.
 */
#ifndef VM_KERN_SITE_COUNTER
#define VM_KERN_SITE_TYPE 0x000000FF
#define VM_KERN_SITE_COUNTER 0x00000003
#define VM_KERN_COUNT_MAP_KERNEL 6
#endif

/* What the kernel's own address space has in use, or -1. */
static int64_t kernel_map_in_use(void)
{
    mach_zone_name_array_t names = NULL;
    mach_zone_info_array_t zones = NULL;
    mach_memory_info_array_t memory = NULL;
    mach_msg_type_number_t name_count = 0;
    mach_msg_type_number_t zone_count = 0;
    mach_msg_type_number_t memory_count = 0;
    int64_t in_use = -1;

    if (mach_memory_info(mach_host_self(), &names, &name_count, &zones, &zone_count, &memory,
                         &memory_count) != KERN_SUCCESS)
        return -1;
    for (mach_msg_type_number_t i = 0; i < memory_count; i++) {
        if ((memory[i].flags & VM_KERN_SITE_TYPE) == VM_KERN_SITE_COUNTER &&
            memory[i].site == VM_KERN_COUNT_MAP_KERNEL)
            in_use = (int64_t)(memory[i].size - memory[i].free);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)names, name_count * sizeof(*names));
    vm_deallocate(mach_task_self(), (vm_address_t)zones, zone_count * sizeof(*zones));
    vm_deallocate(mach_task_self(), (vm_address_t)memory, memory_count * sizeof(*memory));
    return in_use;
}

/*
 * A file of many pages far apart, all of them out of the page cache. The volume is charged for
 * what that takes of the kernel, and the kernel's own address space has none of it.
 */
static void sparse(void)
{
    enum { pages = 1024, apart = 64, cost = 1024 };
    const size_t unit = (size_t)getpagesize();
    const size_t step = apart * unit;
    const size_t size = pages * step;
    struct statfs before;
    struct statfs after;
    int64_t had;
    int64_t has;
    uint64_t taken;
    char *map;
    int bad = 0;
    int fd;

    fd = open("sparse", O_CREAT | O_RDWR, 0644);
    CHECK(ftruncate(fd, (off_t)size) == 0 && statfs(".", &before) == 0);
    map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(map != MAP_FAILED);
    had = kernel_map_in_use();
    for (size_t i = 0; i < pages; i++)
        map[i * step] = (char)(i % 127 + 1);
    CHECK(msync(map, size, MS_SYNC | MS_INVALIDATE) == 0);
    has = kernel_map_in_use();
    CHECK(had > 0 && has > 0 && has - had < (int64_t)(size / 8));
    CHECK(statfs(".", &after) == 0);
    taken = (before.f_bfree - after.f_bfree) * unit;
    CHECK(taken >= pages * unit && taken <= pages * (unit + cost) + unit);
    for (size_t i = 0; i < pages; i++)
        bad += map[i * step] != (char)(i % 127 + 1) || map[i * step + unit - 1] != 0;
    CHECK(bad == 0);
    printf("tmpfs: %d pages far apart took %lld KiB of the kernel's address space\n", (int)pages,
           (long long)((has - had) / 1024));
    CHECK(munmap(map, size) == 0 && close(fd) == 0 && unlink("sparse") == 0);
}

/* ---- A small volume, with an end ---- */

/*
 * A file with a hole larger than the volume, read through one map and then written through
 * another. Every page the page cache has of it is charged, so the writer comes to the end of the
 * space and is told with a signal: no page gets into the volume for nothing.
 */
static int holes_through_maps(void)
{
    const size_t size = 2 << 20;
    const size_t unit = (size_t)getpagesize();
    int held = open("lent", O_CREAT | O_RDWR, 0644);
    int ok = held >= 0 && ftruncate(held, (off_t)size) == 0;

    fflush(stdout);
    for (int turn = 0; turn < 2 && ok; turn++) {
        int status = 0;
        const pid_t child = fork();

        if (child == 0) {
            const int fd = open("lent", turn == 0 ? O_RDONLY : O_RDWR);
            char *map =
                mmap(NULL, size, turn == 0 ? PROT_READ : PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            int sum = 0;

            if (map == MAP_FAILED)
                _exit(1);
            for (size_t i = 0; i < size; i += unit) {
                if (turn == 0)
                    sum += map[i];
                else
                    map[i] = 1;
            }
            if (turn == 0)
                _exit(sum == 0 ? 0 : 3);
            _exit(msync(map, size, MS_SYNC) == 0 ? 2 : 3);
        }
        ok = waitpid(child, &status, 0) == child;
        if (WIFSIGNALED(status))
            ok = ok && WTERMSIG(status) == SIGBUS;
        else
            ok = ok && turn == 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    return close(held) == 0 && unlink("lent") == 0 && ok;
}

/* How many of a thousand files are still there a while after they lost their name and then
 * their last user, which is a map (ADR-276). */
static int left_by_a_map(const struct statfs *before)
{
    struct statfs after;
    int left = 0;

    for (int i = 0; i < 1000; i++) {
        int const fd = open("mapped", O_CREAT | O_RDWR, 0644);
        char *map;

        if (fd < 0 || ftruncate(fd, getpagesize()) != 0)
            return -1;
        map = mmap(NULL, (size_t)getpagesize(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED)
            return -1;
        map[0] = 1;
        close(fd);
        unlink("mapped");
        munmap(map, (size_t)getpagesize());
        for (int ms = 0; ms < 2000; ms++) {
            if (statfs(".", &after) != 0)
                return -1;
            if (after.f_ffree + (uint64_t)left == before->f_ffree)
                break;
            usleep(1000);
        }
        if (after.f_ffree + (uint64_t)left != before->f_ffree)
            left++;
        if (left == 3)
            break;
    }
    return left;
}

static void limits(void)
{
    struct statfs before;
    struct statfs after;
    char name[64];
    ssize_t n;
    off_t total = 0;
    int made = 0;
    int status = 0;
    pid_t child;
    int fd;

    CHECK(run("/sbin/mount_tmpfs", "-e", "-n", "20", "-s1m", "-onosuid,nobrowse", "/var/tmp") == 0);
    CHECK(chdir("/var/tmp") == 0 && statfs(".", &before) == 0);
    CHECK((before.f_flags & (MNT_NOSUID | MNT_DONTBROWSE)) == (MNT_NOSUID | MNT_DONTBROWSE));
    CHECK(before.f_blocks * before.f_bsize == 1048576 && before.f_files == 20);
    CHECK(make("Name", "1") && make("NAME", "2") && holds("Name", "1") && holds("NAME", "2"));
    CHECK(pathconf(".", _PC_CASE_SENSITIVE) == 1);
    CHECK(unlink("Name") == 0 && unlink("NAME") == 0);

    CHECK(left_by_a_map(&before) == 0);

    fd = open("big", O_CREAT | O_RDWR, 0644);
    while ((n = write(fd, page, sizeof(page))) > 0)
        total += n;
    CHECK(n == -1 && errno == ENOSPC && total > 900000 && total < 1048576);
    CHECK(pread(fd, name, 8, 0) == 8 && memcmp(name, page, 8) == 0);
    /* A write to a hole through a map finds no space, and that is a signal, not a lost page. */
    fflush(stdout);
    child = fork();
    if (child == 0) {
        char *map;

        ftruncate(fd, 4 << 20);
        map = mmap(NULL, 4 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED || map[(4 << 20) - 1] != 0)
            _exit(1);
        for (int i = 2 << 20; i < 4 << 20; i += getpagesize())
            map[i] = 1;
        _exit(2);
    }
    CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGBUS);
    CHECK(close(fd) == 0 && unlink("big") == 0);
    /*
     * xnu tells the parent of a process that crashed before it clears the memory of that
     * process, for the crash report, and until then the map holds the file and its space.
     * The node goes after the blocks, and is too small to show in their number.
     */
    for (int i = 0; i < 10000; i++) {
        if (statfs(".", &after) != 0 ||
            (after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree))
            break;
        usleep(1000);
    }
    CHECK(after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree);

    CHECK(holes_through_maps());
    for (int i = 0; i < 10000; i++) {
        if (statfs(".", &after) != 0 ||
            (after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree))
            break;
        usleep(1000);
    }
    CHECK(after.f_bfree == before.f_bfree && after.f_ffree == before.f_ffree);

    for (;; made++) {
        snprintf(name, sizeof(name), "n%d", made);
        if (!make(name, ""))
            break;
    }
    CHECK(errno == ENOSPC && made == 19);
    while (made-- > 0) {
        snprintf(name, sizeof(name), "n%d", made);
        unlink(name);
    }
    CHECK(count(".") == 2);

    /* It goes when nobody uses it, with all that is in it. */
    CHECK(mkdir("deep", 0755) == 0 && mkdir("deep/er", 0755) == 0 && make("deep/er/f", "x"));
    CHECK(link("deep/er/f", "deep/g") == 0 && make("h", "y"));
    fd = open("h", O_RDONLY);
    CHECK(chdir("/") == 0);
    FAILS(unmount("/private/var/tmp", 0), EBUSY);
    CHECK(close(fd) == 0 && unmount("/private/var/tmp", 0) == 0);
    CHECK(count("/var/tmp") == 2 && chdir("/tmp") == 0);

    CHECK(run("/sbin/mount_tmpfs", "/var/tmp", NULL, NULL, NULL, NULL, NULL) == 0);
    CHECK(make("/var/tmp/open", "z"));
    fd = open("/var/tmp/open", O_RDONLY);
    CHECK(unmount("/private/var/tmp", MNT_FORCE) == 0);
    CHECK(read(fd, name, 1) == -1 && close(fd) == 0);
}

/* A volume that nobody may write to. */
static void reading(void)
{
    CHECK(run("/sbin/mount_tmpfs", "-o", "rdonly", "/var/tmp", NULL, NULL, NULL) == 0);
    FAILS(open("/var/tmp/x", O_CREAT | O_WRONLY, 0644), EROFS);
    FAILS(mkdir("/var/tmp/x", 0755), EROFS);
    CHECK(count("/var/tmp") == 2 && unmount("/private/var/tmp", 0) == 0);
}

/* A file outlives its vnode: the kernel takes that for another when it has too many. */
static void recycling(void)
{
    enum { FILES = 3000 };
    char name[32];
    char text[32];
    int before = 0;
    int now = 0;
    size_t size = sizeof(int);
    int bad = 0;

    CHECK(sysctlbyname("kern.maxvnodes", &before, &size, NULL, 0) == 0);
    CHECK(sysctlbyname("kern.num_vnodes", &now, &size, NULL, 0) == 0);
    now += 500;
    CHECK(sysctlbyname("kern.maxvnodes", NULL, NULL, &now, sizeof(now)) == 0);
    CHECK(mkdir("many", 0755) == 0);
    for (int i = 0; i < FILES; i++) {
        snprintf(name, sizeof(name), "many/%d", i);
        snprintf(text, sizeof(text), "text %d", i);
        bad += !make(name, text);
    }
    CHECK(bad == 0);
    for (int i = 0; i < FILES; i++) {
        snprintf(name, sizeof(name), "many/%d", i);
        snprintf(text, sizeof(text), "text %d", i);
        bad += !holds(name, text) || unlink(name) != 0;
    }
    CHECK(bad == 0);
    CHECK(rmdir("many") == 0);
    CHECK(sysctlbyname("kern.maxvnodes", NULL, NULL, &before, sizeof(before)) == 0);
}

/* As much as the volume takes, which is more than the kernel leaves in the page cache. */
static void pressure(void)
{
    const size_t part = 1u << 20;
    unsigned *block = malloc(part);
    struct statfs fs;
    size_t parts;
    size_t bad = 0;
    int fd;

    CHECK(block != NULL && statfs(".", &fs) == 0);
    parts = (size_t)(fs.f_bavail * fs.f_bsize / part) * 9 / 10;
    fd = open("large", O_CREAT | O_RDWR, 0644);
    for (size_t i = 0; i < parts; i++) {
        for (size_t j = 0; j < part / sizeof(*block); j += 1024 / sizeof(*block))
            block[j] = (unsigned)(i * 2654435761u + j);
        bad += write(fd, block, part) != (ssize_t)part;
    }
    CHECK(bad == 0);
    CHECK(lseek(fd, 0, SEEK_SET) == 0);
    for (size_t i = 0; i < parts; i++) {
        bad += read(fd, block, part) != (ssize_t)part;
        for (size_t j = 0; j < part / sizeof(*block); j += 1024 / sizeof(*block))
            bad += block[j] != (unsigned)(i * 2654435761u + j);
    }
    CHECK(bad == 0);
    printf("tmpfs: %zu MiB written and read back\n", parts);
    CHECK(close(fd) == 0 && unlink("large") == 0);
    free(block);
}

static void lists(void)
{
    const uuid_t who = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    acl_permset_t permissions;
    acl_entry_t entry;
    acl_tag_t tag;
    acl_t list = acl_init(1);
    acl_t got;
    void *whose;

    CHECK(make("file", "") && acl_get_file("file", ACL_TYPE_EXTENDED) == NULL);
    CHECK(acl_create_entry(&list, &entry) == 0);
    CHECK(acl_set_tag_type(entry, ACL_EXTENDED_DENY) == 0);
    CHECK(acl_set_qualifier(entry, who) == 0);
    CHECK(acl_get_permset(entry, &permissions) == 0);
    CHECK(acl_add_perm(permissions, ACL_DELETE) == 0 && acl_set_permset(entry, permissions) == 0);
    CHECK(acl_set_file("file", ACL_TYPE_EXTENDED, list) == 0);
    acl_free(list);
    got = acl_get_file("file", ACL_TYPE_EXTENDED);
    CHECK(got != NULL && acl_get_entry(got, ACL_FIRST_ENTRY, &entry) == 0);
    CHECK(acl_get_tag_type(entry, &tag) == 0 && tag == ACL_EXTENDED_DENY);
    whose = acl_get_qualifier(entry);
    CHECK(whose != NULL && memcmp(whose, who, sizeof(who)) == 0);
    acl_free(whose);
    acl_free(got);
    CHECK(chmod("file", 0600) == 0 && rename("file", "FILE") == 0);
    got = acl_get_file("file", ACL_TYPE_EXTENDED);
    CHECK(got != NULL);
    acl_free(got);
    FAILS(clonefile("file", "clone", 0), ENOTSUP);
    CHECK(unlink("file") == 0);
}

/* ---- How long things take ---- */

static double now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* The middle of some times, and how far apart the least and the most of them are. */
#define TIMES 5

static int in_order(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;

    return (x > y) - (x < y);
}

static void report(const char *what, double times[TIMES], const char *after)
{
    qsort(times, TIMES, sizeof(times[0]), in_order);
    printf("%s %.1f ms (%.1f to %.1f)%s", what, times[TIMES / 2] * 1e3, times[0] * 1e3,
           times[TIMES - 1] * 1e3, after);
}

static void speed(void)
{
    const size_t size = 32u << 20;
    char *memory = malloc(size);
    char *other = malloc(size);
    double copied[TIMES], wrote[TIMES], read_[TIMES], stored[TIMES], back[TIMES], removed[TIMES];
    struct statfs before, after;
    double t[4];
    char name[32];
    char *map;
    int fd;

    CHECK(memory != NULL && other != NULL);
    memset(memory, 1, size);
    memset(other, 1, size);
    for (int i = 0; i < TIMES; i++) {
        t[0] = now();
        memcpy(other, memory, size);
        t[1] = now();
        fd = open("speed", O_CREAT | O_RDWR, 0644);
        CHECK(write(fd, memory, size) == (ssize_t)size);
        t[2] = now();
        CHECK(pread(fd, other, size, 0) == (ssize_t)size);
        t[3] = now();
        CHECK(memcmp(memory, other, size) == 0 && close(fd) == 0 && unlink("speed") == 0);
        copied[i] = t[1] - t[0];
        wrote[i] = t[2] - t[1];
        read_[i] = t[3] - t[2];
    }
    report("tmpfs: 32 MiB, the middle of 5 (least to most): copy", copied, ",");
    report(" write", wrote, ",");
    report(" read", read_, "\n");
    t[0] = now();
    for (int i = 0; i < 2000; i++) {
        snprintf(name, sizeof(name), "s%d", i);
        close(open(name, O_CREAT | O_WRONLY, 0644));
    }
    for (int i = 0; i < 2000; i++) {
        snprintf(name, sizeof(name), "s%d", i);
        unlink(name);
    }
    t[1] = now();
    for (int i = 0; i < 2000; i++)
        close(open("/bin/hello", O_RDONLY));
    t[2] = now();
    printf("tmpfs: a file made and removed in %.1f us, one of the root opened in %.1f us\n",
           (t[1] - t[0]) * 1e6 / 2000, (t[2] - t[1]) * 1e6 / 2000);
    /* Through a map, then out of the page cache and back into it. */
    CHECK(statfs(".", &before) == 0);
    for (int i = 0; i < TIMES; i++) {
        fd = open("speed", O_CREAT | O_RDWR, 0644);
        CHECK(ftruncate(fd, (off_t)size) == 0);
        map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        CHECK(map != MAP_FAILED);
        t[0] = now();
        memcpy(map, memory, size);
        t[1] = now();
        CHECK(msync(map, size, MS_SYNC | MS_INVALIDATE) == 0);
        t[2] = now();
        memset(other, 0, size);
        t[3] = now();
        memcpy(other, map, size);
        back[i] = now() - t[3];
        wrote[i] = t[1] - t[0];
        stored[i] = t[2] - t[1];
        CHECK(memcmp(memory, other, size) == 0);
        /* Out of the page cache again, so that the store has all of it when it goes. */
        CHECK(msync(map, size, MS_SYNC | MS_INVALIDATE) == 0);
        t[0] = now();
        CHECK(munmap(map, size) == 0 && close(fd) == 0 && unlink("speed") == 0);
        for (int ms = 0; ms < 10000; ms++) {
            if (statfs(".", &after) != 0 || after.f_bfree == before.f_bfree)
                break;
            usleep(100);
        }
        removed[i] = now() - t[0];
        CHECK(after.f_bfree == before.f_bfree);
    }
    report("tmpfs: 32 MiB through a map: write", wrote, ",");
    report(" to the store", stored, ",");
    report(" back", back, ",");
    report(" removed from the store", removed, "\n");
    free(memory);
    free(other);
}

int main(void)
{
    static const struct part {
        const char *name;
        void (*run)(void);
    } parts[] = {
        {"mounting", mounting},   {"files", files},
        {"names", names},         {"directories", directories},
        {"links", links},         {"attributes", attributes},
        {"mappings", mappings},   {"holes", holes},
        {"sparse", sparse},       {"programs", programs},
        {"crowds", crowds},       {"limits", limits},
        {"lists", lists},         {"reading", reading},
        {"recycling", recycling}, {"pressure", pressure},
        {"speed", speed},
    };

    umask(022);
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        printf("tmpfs: %s\n", parts[i].name);
        fflush(stdout);
        parts[i].run();
    }
    return finish("tmpfs");
}
