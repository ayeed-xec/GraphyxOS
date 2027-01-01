/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "unmount_plan.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define MOUNTS_FEW 16 /* that are seen without memory */
#define MOUNTS_MORE 8 /* that may come between two calls */
#define MOUNTS_MAX 65536
#define LIST_TRIES 5
#define PASSES 3 /* a mount can hold another, and the last pass is with force */
/*
 * mount(2) takes away each of these that an update does not name, and refuses one without
 * MNT_CPROTECT when the mount has that. MNT_UNION is not here: with it, "/" would get a new
 * mount instead of an update.
 */
#define FLAGS_TO_KEEP                                                                              \
    ((uint32_t)MNT_SYNCHRONOUS | MNT_NOEXEC | MNT_NOSUID | MNT_NODEV | MNT_ASYNC | MNT_CPROTECT |  \
     MNT_REMOVABLE | MNT_QUARANTINE | MNT_DONTBROWSE | MNT_IGNORE_OWNERSHIP | MNT_AUTOMOUNTED |    \
     MNT_DEFWRITE | MNT_NOATIME | MNT_STRICTATIME)

struct outcome {
    int error; /* of the last try */
    bool gone;
    bool kept; /* it is not ours to unmount: the kernel does that in reboot(2) */
};

struct table {
    mount_entry *mounts;
    struct outcome *outcomes; /* in the same memory */
    int count;
    bool whole; /* else a newer mount that is not here may be on one that is */
    mount_entry few[MOUNTS_FEW];
    struct outcome few_outcomes[MOUNTS_FEW];
};

struct work {
    const struct unmount_ops *ops;
    int list_error;
    bool failed;
    bool have_disk; /* "/" is on /dev/disk<boot_disk> */
    unsigned boot_disk;
};

static void say(const struct work *w, int what, int error, const char *path)
{
    unsigned char record[UNMOUNT_RECORD_BYTES];
    int32_t numbers[2] = {what, error};
    size_t length = strlen(path);

    memset(record, 0, sizeof(record));
    memcpy(record, numbers, sizeof(numbers));
    memcpy(record + sizeof(numbers), path,
           length < UNMOUNT_PATH_BYTES ? length : UNMOUNT_PATH_BYTES - 1);
    w->ops->say(w->ops->ctx, record);
}

static void write_all(const struct work *w)
{
    say(w, UNMOUNT_AT, 0, "");
    w->ops->sync(w->ops->ctx);
}

/* ---- the list ---- */

static void table_drop(const struct work *w, struct table *t)
{
    if (t->mounts != NULL && t->mounts != t->few) {
        w->ops->free(w->ops->ctx, t->mounts);
    }
    t->mounts = NULL;
    t->outcomes = NULL;
    t->count = 0;
}

static void table_room(const struct work *w, struct table *t, int *room)
{
    size_t each = sizeof(mount_entry) + sizeof(struct outcome);

    t->mounts = w->ops->alloc(w->ops->ctx, (size_t)*room * each);
    if (t->mounts != NULL) {
        t->outcomes = (struct outcome *)(void *)(t->mounts + *room);
        return;
    }
    t->mounts = t->few;
    t->outcomes = t->few_outcomes;
    *room = MOUNTS_FEW;
}

/* 0 when these are all mounts. */
static int table_fill(const struct work *w, struct table *t)
{
    int room = w->ops->list(w->ops->ctx, NULL, 0);

    if (room < 0) {
        return -room;
    }
    for (int i = 0; i < LIST_TRIES; i++) {
        int count;

        table_drop(w, t);
        room = room < MOUNTS_MAX - MOUNTS_MORE ? room + MOUNTS_MORE : MOUNTS_MAX;
        table_room(w, t, &room);
        count = w->ops->list(w->ops->ctx, t->mounts, room);
        if (count < 0) {
            return -count;
        }
        t->count = count < room ? count : room;
        if (count < room) {
            return 0;
        }
        /* A full list does not say whether there is more. */
        if (t->mounts == t->few) {
            return ENOMEM;
        }
        if (room == MOUNTS_MAX) {
            break;
        }
        room = room < MOUNTS_MAX / 2 ? room * 2 : MOUNTS_MAX;
    }
    return EOVERFLOW;
}

static const struct outcome *outcome_of(const struct table *t, const mount_entry *m)
{
    for (int i = t->count - 1; i >= 0; i--) {
        if (memcmp(&t->mounts[i].f_fsid, &m->f_fsid, sizeof(m->f_fsid)) == 0 &&
            strcmp(t->mounts[i].f_mntonname, m->f_mntonname) == 0) {
            return &t->outcomes[i];
        }
    }
    return NULL;
}

/* The mounts now, with what became of each of them before. */
static void table_take(struct work *w, struct table *t, const struct table *before)
{
    int error;

    table_drop(w, t);
    error = table_fill(w, t);
    for (int i = 0; i < t->count; i++) {
        mount_entry *m = &t->mounts[i];
        const struct outcome *old;

        m->f_mntonname[sizeof(m->f_mntonname) - 1] = '\0';
        m->f_mntfromname[sizeof(m->f_mntfromname) - 1] = '\0';
        m->f_fstypename[sizeof(m->f_fstypename) - 1] = '\0';
        old = outcome_of(before, m);
        t->outcomes[i] = old != NULL ? *old : (struct outcome){0};
        /* The place was free, and something is there again. */
        t->outcomes[i].gone = false;
    }
    t->whole = error == 0;
    if (error != 0) {
        w->failed = true;
        if (error != w->list_error) {
            say(w, UNMOUNT_LIST, error, "");
        }
        w->list_error = error;
    }
}

/* ---- which mounts ---- */

static bool is_root(const mount_entry *m)
{
    return ((uint32_t)m->f_flags & MNT_ROOTFS) != 0 || strcmp(m->f_mntonname, "/") == 0;
}

static bool is_devfs(const mount_entry *m)
{
    return strcmp(m->f_fstypename, "devfs") == 0;
}

/* The device; a snapshot has its name and an @ before that. */
static const char *device_of(const mount_entry *m)
{
    const char *at = strrchr(m->f_mntfromname, '@');
    const char *device = at != NULL ? at + 1 : m->f_mntfromname;

    return strncmp(device, "/dev/", 5) == 0 ? device : NULL;
}

/* The number of the whole disk; the volumes of an APFS container have one in common. */
static bool disk_of(const mount_entry *m, unsigned *disk)
{
    static const char start[] = "/dev/disk";
    const char *device = device_of(m);
    const char *digit;
    unsigned value = 0;

    if (device == NULL || strncmp(device, start, sizeof(start) - 1) != 0) {
        return false;
    }
    digit = device + sizeof(start) - 1;
    for (; *digit >= '0' && *digit <= '9'; digit++) {
        value = value * 10 + (unsigned)(*digit - '0');
    }
    *disk = value;
    return digit != device + sizeof(start) - 1;
}

static void find_boot_disk(struct work *w, const struct table *t)
{
    for (int i = 0; i < t->count && !w->have_disk; i++) {
        if (is_root(&t->mounts[i])) {
            w->have_disk = disk_of(&t->mounts[i], &w->boot_disk);
        }
    }
}

/*
 * Force takes the pages of a file from the processes that have it mapped, and process 1 still
 * runs: it dies when one of its libraries is on another volume of the system. In reboot(2)
 * the kernel does the same when process 1 does not run any more.
 */
static bool is_on_boot_disk(const struct work *w, const mount_entry *m)
{
    unsigned disk;

    return w->have_disk && disk_of(m, &disk) && disk == w->boot_disk;
}

static bool is_at_or_in(const char *path, const char *directory)
{
    size_t length = strlen(directory);

    return strncmp(path, directory, length) == 0 && (path[length] == '\0' || path[length] == '/');
}

/*
 * A newer mount that is still there. In the same place, it would be the one that goes. In a
 * directory, it makes this one busy, and force would take it along without asking whether
 * the kernel needs it: dounmount_submounts() does not look.
 */
static bool holds_another(const struct table *t, int index)
{
    for (int i = index + 1; i < t->count; i++) {
        if (!t->outcomes[i].gone && !is_devfs(&t->mounts[i]) &&
            is_at_or_in(t->mounts[i].f_mntonname, t->mounts[index].f_mntonname)) {
            return true;
        }
    }
    return false;
}

/* Its path leads to a newer mount. */
static bool is_covered(const struct table *t, int index)
{
    for (int i = index + 1; i < t->count; i++) {
        if (strcmp(t->mounts[i].f_mntonname, t->mounts[index].f_mntonname) == 0) {
            return true;
        }
    }
    return false;
}

/* ---- the work ---- */

static void try_one(const struct work *w, struct table *t, int index, bool force)
{
    const char *path = t->mounts[index].f_mntonname;
    struct outcome *o = &t->outcomes[index];
    /* MNT_NOBLOCK: a file server that is gone must not look like a disk that hangs. */
    int flags = MNT_NOBLOCK | (force ? MNT_FORCE : 0);
    int error;

    if (force && (!t->whole || is_on_boot_disk(w, &t->mounts[index]))) {
        o->kept = t->whole;
        return;
    }
    if (holds_another(t, index)) {
        o->error = o->error != 0 ? o->error : EBUSY;
        return;
    }
    say(w, UNMOUNT_AT, 0, path);
    error = w->ops->unmount(w->ops->ctx, path, flags);
    if (error == 0 && force) {
        say(w, UNMOUNT_FORCED, o->error, path);
    }
    o->gone = error == 0;
    if (error != 0) {
        /* Also when it went by itself: the next list does not have it. */
        o->error = error;
        /* Nothing is too busy for force: the kernel wants to keep it. */
        o->kept = force && error == EBUSY;
    }
}

/* True when there is still something to do. */
static bool pass(const struct work *w, struct table *t, bool force)
{
    bool left = false;

    for (int i = t->count - 1; i >= 0; i--) {
        if (is_root(&t->mounts[i]) || is_devfs(&t->mounts[i]) || t->outcomes[i].gone) {
            continue;
        }
        try_one(w, t, i, force);
        left = left || !t->outcomes[i].gone;
    }
    return left;
}

/* What is still mounted is made read-only, which writes it. */
static void settle(struct work *w, const struct table *t, int index)
{
    const mount_entry *m = &t->mounts[index];
    const struct outcome *o = &t->outcomes[index];
    bool kept = is_root(m) || is_on_boot_disk(w, m) || o->kept;
    int error = kept ? 0 : o->error != 0 ? o->error : EBUSY;

    if (((uint32_t)m->f_flags & MNT_RDONLY) == 0 && device_of(m) != NULL) {
        uint32_t flags = ((uint32_t)m->f_flags & FLAGS_TO_KEEP) | MNT_UPDATE | MNT_RDONLY;
        int update_error = EBUSY;

        if (is_root(m) || (t->whole && !is_covered(t, index))) {
            say(w, UNMOUNT_AT, 0, m->f_mntonname);
            update_error = w->ops->update(w->ops->ctx, m, (int)flags);
        }
        error = error != 0 ? error : update_error;
    }
    if (error != 0) {
        w->failed = true;
        say(w, UNMOUNT_FAILED, error, m->f_mntonname);
    }
}

static void settle_all(struct work *w, const struct table *t)
{
    for (int i = t->count - 1; i >= 0; i--) {
        if (!is_root(&t->mounts[i]) && !is_devfs(&t->mounts[i])) {
            settle(w, t, i);
        }
    }
    for (int i = t->count - 1; i >= 0; i--) {
        if (is_root(&t->mounts[i])) {
            settle(w, t, i);
        }
    }
}

int unmount_everything(const struct unmount_ops *ops)
{
    /* Too large for a stack. */
    static struct table tables[2];
    struct table *now = &tables[0];
    struct table *before = &tables[1];
    struct work w = {.ops = ops};

    write_all(&w);
    for (int i = 0; i < PASSES; i++) {
        bool force = i == PASSES - 1;
        struct table *swap = before;

        if (force) {
            /* Force does not write everything first. */
            write_all(&w);
        }
        before = now;
        now = swap;
        table_take(&w, now, before);
        find_boot_disk(&w, now);
        if (!pass(&w, now, force) && now->whole) {
            break;
        }
    }
    table_take(&w, before, now);
    settle_all(&w, before);
    write_all(&w);
    table_drop(&w, now);
    table_drop(&w, before);
    return w.failed ? EBUSY : 0;
}
