/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The whole program launchd_unmount, but its system calls: those are here, with a list of
 * mounts that behaves as xnu's does (bsd/vfs/vfs_syscalls.c). Nothing of this machine is
 * touched. The test has the other end of the program's descriptor 3.
 */

#include "check.h"

#include "unmount_plan.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CHANNEL 3
#define MOUNTS_MAX 4000
#define RECORDS_MAX 8192
#define ALWAYS 1000000

int launchd_unmount_main(int argc, char **argv);
int system_mounts(mount_entry *mounts, int bytes, int flags);
int system_unmount(const char *path, int flags);
int system_mount(const char *type, const char *path, int flags, void *data);
void system_sync(void);
void *test_malloc(size_t size);
void test_free(void *memory);

struct mounted {
    bool there;
    int32_t id;
    char path[1100];
    char from[64];
    char type[16];
    uint32_t flags;
    bool system;     /* MNTK_SYSTEM or MNTK_BACKS_ROOT: EBUSY whatever the flags are */
    bool leaves;     /* by itself, right before it is unmounted */
    int busy;        /* so many times */
    int error;       /* of unmount(2) without force, instead of EBUSY */
    int force_error; /* of one with it */
    int update_error;
    int32_t needs_gone; /* it is a file on this one, which is busy until then; 0: none */
};

struct record {
    int32_t what;
    int32_t error;
    char path[UNMOUNT_PATH_BYTES];
};

static struct mounted mounts[MOUNTS_MAX];
static int nmounts;
static struct record records[RECORDS_MAX];
static int nrecords;
static int far_end = -1;
static int calls; /* of all system calls */
static int syncs;
static int unmounts;
static int forced;
static int lists;
static int list_error;
static int list_error_at;   /* the call that fails, from 1; 0: none */
static int malloc_fails_at; /* and all after it; 0: none */
static int mallocs;
static long live;
static void (*between)(void); /* before each list */
static bool synced_last;

/* ---- memory ---- */

void *test_malloc(size_t size)
{
    mallocs++;
    if (malloc_fails_at != 0 && mallocs >= malloc_fails_at) {
        return NULL;
    }
    live++;
    return malloc(size);
}

void test_free(void *memory)
{
    live -= memory != NULL;
    free(memory);
}

/* ---- what the program says ---- */

static void take_records(void)
{
    struct record r;

    while (far_end >= 0) {
        ssize_t n = recv(far_end, &r, sizeof(r), MSG_DONTWAIT | MSG_WAITALL);

        if (n <= 0) {
            return;
        }
        CHECK_INT(n, UNMOUNT_RECORD_BYTES);
        CHECK(memchr(r.path, '\0', sizeof(r.path)) != NULL);
        CHECK(r.what >= UNMOUNT_FAILED && r.what <= UNMOUNT_AT);
        if (nrecords < RECORDS_MAX) {
            records[nrecords++] = r;
        }
    }
}

/* The place comes before the call that may hang there. */
static void check_place(const char *path)
{
    char start[UNMOUNT_PATH_BYTES] = "";

    calls++;
    CHECK(strlen(path) < 1024);
    take_records();
    if (far_end < 0) {
        return;
    }
    memcpy(start, path,
           strlen(path) < sizeof(start) ? strlen(path) : (size_t)UNMOUNT_PATH_BYTES - 1);
    CHECK(nrecords != 0 && records[nrecords - 1].what == UNMOUNT_AT &&
          strcmp(records[nrecords - 1].path, start) == 0);
}

static int said(int what, const char *path)
{
    int n = 0;

    for (int i = 0; i < nrecords; i++) {
        n += records[i].what == what && strcmp(records[i].path, path) == 0;
    }
    return n;
}

static int said_error(int what, const char *path)
{
    for (int i = 0; i < nrecords; i++) {
        if (records[i].what == what && strcmp(records[i].path, path) == 0) {
            return records[i].error;
        }
    }
    return -1;
}

static int said_all(int what)
{
    int n = 0;

    for (int i = 0; i < nrecords; i++) {
        n += records[i].what == what;
    }
    return n;
}

/* ---- the kernel ---- */

static struct mounted *top_at(const char *path)
{
    for (int i = nmounts - 1; i >= 0; i--) {
        if (mounts[i].there && strcmp(mounts[i].path, path) == 0) {
            return &mounts[i];
        }
    }
    return NULL;
}

/* A newer mount in that place or below it. */
static struct mounted *inside(const struct mounted *m)
{
    size_t length = strlen(m->path);

    for (int i = nmounts - 1; &mounts[i] > m; i--) {
        if (mounts[i].there && strncmp(mounts[i].path, m->path, length) == 0 &&
            (mounts[i].path[length] == '/' || mounts[i].path[length] == '\0')) {
            return &mounts[i];
        }
    }
    return NULL;
}

int system_mounts(mount_entry *list, int bytes, int flags)
{
    int room = bytes / (int)sizeof(*list);
    int n = 0;

    CHECK_INT(flags, MNT_NOWAIT);
    calls++;
    synced_last = false;
    if (between != NULL) {
        between();
    }
    if (++lists == list_error_at) {
        errno = list_error;
        return -1;
    }
    for (int i = 0; i < nmounts; i++) {
        if (!mounts[i].there) {
            continue;
        }
        if (list != NULL && n == room) {
            return n;
        }
        if (list != NULL) {
            mount_entry *e = &list[n];

            /* Text without an end must not matter. */
            memset(e, 0x55, sizeof(*e));
            e->f_fsid.val[0] = mounts[i].id;
            e->f_fsid.val[1] = 7;
            e->f_flags = mounts[i].flags;
            memcpy(e->f_fstypename, mounts[i].type, strlen(mounts[i].type) + 1);
            memcpy(e->f_mntfromname, mounts[i].from, strlen(mounts[i].from) + 1);
            memcpy(e->f_mntonname, mounts[i].path,
                   strlen(mounts[i].path) < 1024 ? strlen(mounts[i].path) + 1 : 1024);
        }
        n++;
    }
    return n;
}

int system_unmount(const char *path, int flags)
{
    struct mounted *m = top_at(path);
    bool force = (flags & MNT_FORCE) != 0;
    struct mounted *in;

    check_place(path);
    unmounts++;
    forced += force;
    synced_last = false;
    CHECK_INT(flags & ~MNT_FORCE, MNT_NOBLOCK);
    CHECK(strcmp(path, "/") != 0);
    if (m != NULL && m->leaves) {
        m->there = false;
        m = top_at(path);
    }
    if (m == NULL) {
        errno = EINVAL;
        return -1;
    }
    CHECK(strcmp(m->type, "devfs") != 0);
    /* The libraries of process 1 may be there. */
    CHECK(!force || strncmp(m->from, "/dev/disk3s", 11) != 0);
    /* dounmount_submounts() takes these along, also one that the kernel needs. */
    in = inside(m);
    CHECK(in == NULL || !force || strcmp(in->type, "devfs") == 0);
    errno = EBUSY;
    if ((m->flags & MNT_ROOTFS) != 0 || m->system) {
        return -1;
    }
    if (force) {
        if (m->force_error != 0) {
            errno = m->force_error;
            return -1;
        }
        while ((in = inside(m)) != NULL) {
            in->there = false;
        }
    }
    else {
        if (in != NULL) {
            return -1;
        }
        if (m->busy > 0) {
            m->busy--;
            errno = m->error != 0 ? m->error : EBUSY;
            return -1;
        }
        for (int i = 0; i < nmounts; i++) {
            if (mounts[i].there && mounts[i].needs_gone == m->id) {
                return -1;
            }
        }
    }
    m->there = false;
    return 0;
}

int system_mount(const char *type, const char *path, int flags, void *data)
{
    struct mounted *m = top_at(path);
    const unsigned char *bytes = data;

    check_place(path);
    synced_last = false;
    CHECK((flags & (MNT_UPDATE | MNT_RDONLY)) == (MNT_UPDATE | MNT_RDONLY));
    CHECK_INT(flags & (MNT_UNION | MNT_ROOTFS | MNT_FORCE), 0);
    for (int i = 0; i < 1024; i++) {
        CHECK(bytes[i] == 0);
    }
    if (m == NULL) {
        errno = ENOENT;
        return -1;
    }
    CHECK(strcmp(type, m->type) == 0);
    CHECK((m->flags & MNT_RDONLY) == 0);
    /* mount_common() refuses an update that would take content protection away. */
    if ((m->flags & MNT_CPROTECT) != 0 && ((uint32_t)flags & MNT_CPROTECT) == 0) {
        errno = EINVAL;
        return -1;
    }
    CHECK_INT((uint32_t)flags & MNT_NOSUID, m->flags & MNT_NOSUID);
    if (m->update_error != 0) {
        errno = m->update_error;
        return -1;
    }
    m->flags |= MNT_RDONLY;
    return 0;
}

void system_sync(void)
{
    check_place("");
    CHECK(syncs != 0 || calls == 1);
    syncs++;
    synced_last = true;
}

/* ---- a run ---- */

static struct mounted *add(const char *path, const char *from, const char *type, uint32_t flags)
{
    static int32_t next_id = 100;
    struct mounted *m = &mounts[nmounts++];

    memset(m, 0, sizeof(*m));
    m->there = true;
    m->id = next_id++;
    (void)snprintf(m->path, sizeof(m->path), "%s", path);
    (void)snprintf(m->from, sizeof(m->from), "%s", from);
    (void)snprintf(m->type, sizeof(m->type), "%s", type);
    m->flags = flags;
    return m;
}

static void open_system(uint32_t root_flags)
{
    nmounts = 0;
    nrecords = 0;
    calls = 0;
    syncs = 0;
    unmounts = 0;
    forced = 0;
    lists = 0;
    list_error_at = 0;
    malloc_fails_at = 0;
    mallocs = 0;
    between = NULL;
    (void)add("/", "/dev/disk3s1s1", "apfs", MNT_ROOTFS | root_flags);
    (void)add("/dev", "devfs", "devfs", 0);
}

static int run(void)
{
    char name[] = "launchd_unmount";
    char uid[] = "0";
    char *argv[] = {name, uid, NULL};
    int status;

    synced_last = false;
    status = launchd_unmount_main(2, argv);
    take_records();
    CHECK(syncs >= 2);
    CHECK(synced_last);
    CHECK_INT(live, 0);
    return status;
}

static void open_channel(void)
{
    int ends[2];
    int room = 1 << 20;
    /* The test reads in each system call; without one the program must not wait for ever. */
    struct timeval limit = {2, 0};

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) {
        abort();
    }
    /* Out of the way of descriptor 3. */
    far_end = fcntl(ends[0], F_DUPFD, 10);
    (void)close(ends[0]);
    if (ends[1] != CHANNEL) {
        if (dup2(ends[1], CHANNEL) != CHANNEL) {
            abort();
        }
        (void)close(ends[1]);
    }
    (void)setsockopt(CHANNEL, SOL_SOCKET, SO_SNDBUF, &room, sizeof(room));
    (void)setsockopt(CHANNEL, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
}

/* ---- one thing after the other ---- */

static void test_plain(void)
{
    open_system(MNT_RDONLY);
    CHECK_INT(run(), 0);
    CHECK_INT(unmounts, 0);
    CHECK_INT(nrecords, said_all(UNMOUNT_AT));

    /* Nested ones go in the right order at once. */
    open_system(MNT_RDONLY);
    (void)add("/Volumes/A", "/dev/disk5s1", "apfs", 0);
    (void)add("/Volumes/A/b", "/dev/disk6s1", "apfs", 0);
    (void)add("/Volumes/A/b/c", "tmpfs", "tmpfs", 0);
    (void)add("/Volumes/AB", "/dev/disk7s1", "apfs", 0);
    CHECK_INT(run(), 0);
    CHECK_INT(unmounts, 4);
    CHECK_INT(forced, 0);
    CHECK_INT(nrecords, said_all(UNMOUNT_AT));
    CHECK(top_at("/dev") != NULL);

    /* "/" that can be written is made read-only, with the flags it has. */
    open_system(MNT_CPROTECT | MNT_NOSUID | MNT_UNION);
    CHECK_INT(run(), 0);
    CHECK((mounts[0].flags & MNT_RDONLY) != 0);

    /* Not one in memory. */
    open_system(0);
    (void)snprintf(mounts[0].from, sizeof(mounts[0].from), "tmpfs");
    CHECK_INT(run(), 0);
    CHECK((mounts[0].flags & MNT_RDONLY) == 0);

    open_system(0);
    mounts[0].update_error = EBUSY;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/"), EBUSY);
}

static void test_busy(void)
{
    struct mounted *disk;

    /* A disk image on a disk: the older one goes in the second pass. */
    open_system(MNT_RDONLY);
    disk = add("/Volumes/Image", "/dev/disk8s1", "apfs", 0);
    disk->needs_gone = add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0)->id;
    CHECK_INT(run(), 0);
    CHECK_INT(forced, 0);
    CHECK_INT(unmounts, 3);

    /* Busy twice: force, and why. The disks are written right before. */
    open_system(MNT_RDONLY);
    disk = add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0);
    disk->busy = ALWAYS;
    disk->error = EIO;
    CHECK_INT(run(), 0);
    CHECK_INT(unmounts, 3);
    CHECK_INT(forced, 1);
    CHECK_INT(syncs, 3);
    CHECK_INT(said_error(UNMOUNT_FORCED, "/Volumes/Disk"), EIO);
    CHECK_INT(said_all(UNMOUNT_FAILED), 0);

    /* One that never goes is made read-only, and said. */
    open_system(MNT_RDONLY);
    disk = add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0);
    disk->busy = ALWAYS;
    disk->force_error = ENXIO;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/Volumes/Disk"), ENXIO);
    CHECK_INT(said_all(UNMOUNT_FORCED), 0);
    CHECK((disk->flags & MNT_RDONLY) != 0);

    /* It keeps what holds it, which is not taken by force either. */
    open_system(MNT_RDONLY);
    (void)add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0);
    disk = add("/Volumes/Disk/in", "/dev/disk6s1", "apfs", 0);
    disk->busy = ALWAYS;
    disk->force_error = ENXIO;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(forced, 1);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/Volumes/Disk"), EBUSY);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/Volumes/Disk/in"), ENXIO);
}

static void test_kept(void)
{
    struct mounted *data;
    struct mounted *other;
    struct mounted *image;

    /*
     * The volumes of the system: the kernel says no to one, and the program does not force
     * the other, which is busy. Both are written, so nothing went wrong.
     */
    open_system(MNT_RDONLY);
    data = add("/System/Volumes/Data", "/dev/disk3s5", "apfs", MNT_CPROTECT);
    data->system = true;
    other = add("/System/Volumes/Preboot", "/dev/disk3s2", "apfs", 0);
    other->busy = ALWAYS;
    CHECK_INT(run(), 0);
    CHECK_INT(forced, 0);
    CHECK((data->flags & MNT_RDONLY) != 0 && (other->flags & MNT_RDONLY) != 0);
    CHECK_INT(nrecords, said_all(UNMOUNT_AT));

    /* disk30 is not disk3. */
    open_system(MNT_RDONLY);
    other = add("/Volumes/Disk", "/dev/disk30s1", "apfs", 0);
    other->busy = ALWAYS;
    CHECK_INT(run(), 0);
    CHECK_INT(forced, 1);

    /* "/" is a snapshot, or an image on a disk that the kernel keeps. */
    open_system(MNT_RDONLY);
    (void)snprintf(mounts[0].from, sizeof(mounts[0].from), "some.name@/dev/disk3s1");
    data = add("/System/Volumes/Data", "/dev/disk3s5", "apfs", 0);
    data->busy = ALWAYS;
    image = add("/Volumes/Images", "/dev/disk0s2", "apfs", 0);
    image->system = true;
    image->update_error = ENOTSUP;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(forced, 1);
    CHECK((data->flags & MNT_RDONLY) != 0);
    CHECK_INT(said_all(UNMOUNT_FAILED), 1);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/Volumes/Images"), ENOTSUP);

    /* Force on a disk never takes along what the kernel keeps in it. */
    open_system(MNT_RDONLY);
    (void)add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0);
    add("/Volumes/Disk/vm", "/dev/disk4s4", "apfs", 0)->system = true;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said_all(UNMOUNT_FAILED), 1);
    CHECK_INT(said(UNMOUNT_FAILED, "/Volumes/Disk"), 1);
}

static void test_same_place(void)
{
    struct mounted *upper;

    open_system(MNT_RDONLY);
    (void)add("/mnt", "/dev/disk5s1", "apfs", 0);
    (void)add("/mnt", "/dev/disk6s1", "apfs", 0);
    CHECK_INT(run(), 0);
    CHECK_INT(unmounts, 2);

    open_system(MNT_RDONLY);
    (void)add("/mnt", "/dev/disk5s1", "apfs", 0);
    upper = add("/mnt", "/dev/disk6s1", "apfs", 0);
    upper->busy = ALWAYS;
    upper->force_error = EIO;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said(UNMOUNT_FAILED, "/mnt"), 2);
}

static void one_more_once(void)
{
    if (lists == 2) {
        (void)add("/late", "/dev/disk9s1", "apfs", 0);
    }
}

static void one_more_each_time(void)
{
    for (int i = nmounts + 40; i > 0 && nmounts < MOUNTS_MAX; i--) {
        (void)add("/more", "tmpfs", "tmpfs", MNT_RDONLY);
    }
}

static void test_changes(void)
{
    struct mounted *disk;

    /* It comes between the first pass and the second. */
    open_system(MNT_RDONLY);
    add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0)->busy = 1;
    between = one_more_once;
    CHECK_INT(run(), 0);
    CHECK(top_at("/late") == NULL);

    /* It comes when all is done: it is written, and said. */
    open_system(MNT_RDONLY);
    between = one_more_once;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said_error(UNMOUNT_FAILED, "/late"), EBUSY);
    CHECK((top_at("/late")->flags & MNT_RDONLY) != 0);

    /* It goes between the list and its turn, and held the other. */
    open_system(MNT_RDONLY);
    disk = add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0);
    add("/Volumes/Disk/in", "/dev/disk6s1", "apfs", 0)->leaves = true;
    CHECK_INT(run(), 0);
    CHECK_INT(unmounts, 2);
    CHECK(!disk->there);

    /* More come than any room there is. The program ends, and says so. */
    open_system(MNT_RDONLY);
    between = one_more_each_time;
    CHECK_INT(run(), EBUSY);
    CHECK_INT(said_error(UNMOUNT_LIST, ""), EOVERFLOW);
    CHECK_INT(said_all(UNMOUNT_LIST), 1);
}

static void test_list_fails(void)
{
    for (int at = 1; at <= 9; at++) {
        open_system(0);
        add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0)->busy = ALWAYS;
        list_error_at = at;
        list_error = EPERM;
        if (at <= 8) {
            CHECK_INT(run(), EBUSY);
            CHECK_INT(said_error(UNMOUNT_LIST, ""), EPERM);
        }
        else {
            /* There are only four lists, two calls each. */
            CHECK_INT(run(), 0);
            CHECK_INT(lists, 8);
        }
    }
}

static void test_no_memory(void)
{
    for (int at = 1; at <= 4; at++) {
        /* A few mounts need none. */
        open_system(0);
        add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0)->busy = ALWAYS;
        malloc_fails_at = at;
        CHECK_INT(run(), 0);
        CHECK_INT(forced, 1);

        /* Many do: what is known goes, and that is said once. */
        open_system(0);
        for (int i = 0; i < 40; i++) {
            char path[32];

            (void)snprintf(path, sizeof(path), "/Volumes/%d", i);
            (void)add(path, "/dev/disk5s1", "apfs", 0);
        }
        malloc_fails_at = at;
        CHECK_INT(run(), at <= 1 ? EBUSY : 0);
        CHECK_INT(said_all(UNMOUNT_LIST), at <= 1);
        CHECK(unmounts >= 14);
        CHECK((mounts[0].flags & MNT_RDONLY) != 0);
    }
}

static void test_long_path(void)
{
    char path[1100];

    memset(path, 'x', sizeof(path));
    path[0] = '/';
    path[1023] = '\0';
    open_system(MNT_RDONLY);
    add(path, "/dev/disk5s1", "apfs", 0)->busy = ALWAYS;
    CHECK_INT(run(), 0);
    path[UNMOUNT_PATH_BYTES - 1] = '\0';
    CHECK_INT(said(UNMOUNT_FORCED, path), 1);

    /* A list whose text has no end: nothing is there under the name that is left. */
    memset(path, 'x', sizeof(path));
    path[0] = '/';
    path[sizeof(path) - 1] = '\0';
    open_system(MNT_RDONLY);
    (void)add(path, "/dev/disk5s1", "apfs", 0);
    CHECK_INT(run(), EBUSY);
}

static void test_arguments(void)
{
    char name[] = "launchd_unmount";
    char uid[] = "501";
    char zero[] = "0";
    char *none[] = {name, NULL};
    char *user[] = {name, uid, NULL};
    char *good[] = {name, zero, NULL};

    open_system(0);
    CHECK_INT(launchd_unmount_main(1, none), EINVAL);
    CHECK_INT(launchd_unmount_main(2, user), EINVAL);
    (void)close(far_end);
    (void)close(CHANNEL);
    far_end = -1;
    /* Without a channel nobody of ours started it. */
    CHECK_INT(launchd_unmount_main(2, good), EINVAL);
    CHECK_INT(calls, 0);

    /* launchd has closed its end: the work is done all the same. */
    open_channel();
    (void)close(far_end);
    far_end = -1;
    open_system(0);
    add("/Volumes/Disk", "/dev/disk5s1", "apfs", 0)->busy = ALWAYS;
    CHECK_INT(run(), 0);
    CHECK(top_at("/Volumes/Disk") == NULL);
    CHECK((mounts[0].flags & MNT_RDONLY) != 0);
    (void)close(CHANNEL);
    open_channel();
}

/* ---- by chance ---- */

static void random_system(void)
{
    static const int errors[] = {EBUSY, EIO, ENXIO, EINVAL};
    int status;
    int bad = 0;
    int n = (int)random_below(random_below(20) == 0 ? 60 : 9);

    open_system(random_below(2) != 0 ? MNT_RDONLY : MNT_CPROTECT);
    for (int i = 0; i < n; i++) {
        char path[1100];
        char from[64];
        struct mounted *in = &mounts[random_below((uint32_t)nmounts)];
        struct mounted *m;
        const char *base = in == &mounts[0] || in == &mounts[1] ? "" : in->path;

        if (random_below(12) == 0 && base[0] != '\0') {
            (void)snprintf(path, sizeof(path), "%s", base);
        }
        else {
            (void)snprintf(path, sizeof(path), "%.900s/%u", base, random_below(30));
        }
        (void)snprintf(from, sizeof(from), "/dev/disk%us%u", random_below(6) + 1,
                       random_below(9) + 1);
        m = random_below(5) == 0
                ? add(path, "server:/export", "nfs", 0)
                : add(path, from, "apfs", random_below(3) == 0 ? MNT_RDONLY : MNT_NOSUID);
        m->system = random_below(10) == 0;
        m->busy = random_below(3) == 0 ? (int)random_below(4) : 0;
        m->error = errors[random_below(4)];
        m->force_error = random_below(8) == 0 ? errors[1 + random_below(3)] : 0;
        m->update_error = random_below(12) == 0 ? EROFS : 0;
    }
    malloc_fails_at = random_below(10) == 0 ? 1 + (int)random_below(4) : 0;
    status = run();
    for (int i = 0; i < nmounts; i++) {
        struct mounted *m = &mounts[i];
        bool written = (m->flags & MNT_RDONLY) != 0 || strncmp(m->from, "/dev/", 5) != 0;
        bool ours = !m->system && strncmp(m->from, "/dev/disk3s", 11) != 0;

        if (m->there && strcmp(m->type, "devfs") != 0) {
            /* What stays without a word is written and not ours. */
            bad += ours || !written;
        }
    }
    if (malloc_fails_at == 0 || nmounts < 16) {
        CHECK(bad == 0 || status == EBUSY);
        CHECK_INT(status == 0, said_all(UNMOUNT_FAILED) == 0);
        CHECK(said_all(UNMOUNT_FAILED) >= bad);
        CHECK_INT(said_all(UNMOUNT_LIST), 0);
    }
    CHECK(unmounts <= 3 * nmounts);
}

int main(void)
{
    open_channel();
    test_plain();
    test_busy();
    test_kept();
    test_same_place();
    test_changes();
    test_list_fails();
    test_no_memory();
    test_long_path();
    test_arguments();
    for (int i = 0; i < 20000; i++) {
        random_system();
    }
    printf("unmount: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
