/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "files.h"

#include "check.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void post(struct files *f, int inode)
{
    for (size_t i = 0; i < f->limit; i++) {
        struct descriptor *d = &f->descriptors[i];

        if (d->used && d->armed && d->inode == inode) {
            d->armed = false;
            d->fired = true;
        }
    }
}

static int64_t tick(const struct files *f)
{
    return f->now_ns - f->now_ns % f->tick_ns;
}

static void changed(struct files *f, int inode, bool content)
{
    struct inode *node = &f->inodes[inode];

    node->version++;
    if (f->still && node->type == WATCH_FILE_DIRECTORY) {
        return;
    }
    node->changed_ns = tick(f);
    if (content) {
        node->modified_ns = tick(f);
    }
}

/* ---- names ---- */

static int over(const struct files *f, int inode)
{
    while (f->inodes[inode].mounted >= 0) {
        inode = f->inodes[inode].mounted;
    }
    return inode;
}

static int *entry_of(struct files *f, int directory, const char *name)
{
    for (size_t i = 0; i < FILES_ENTRIES; i++) {
        if (f->inodes[directory].entries[i].inode >= 0 &&
            strcmp(f->inodes[directory].entries[i].name, name) == 0) {
            return &f->inodes[directory].entries[i].inode;
        }
    }
    return NULL;
}

/* One name in a directory, links as they are. */
static int step(const struct files *f, int directory, const char *name, int *inode)
{
    const int *entry;

    if (f->inodes[directory].type != WATCH_FILE_DIRECTORY) {
        return ENOTDIR;
    }
    if ((f->inodes[directory].mode & MAY_SEARCH) == 0) {
        return EACCES;
    }
    if (strcmp(name, ".") == 0) {
        *inode = directory;
        return 0;
    }
    if (strcmp(name, "..") == 0) {
        while (f->inodes[directory].covers >= 0) {
            directory = f->inodes[directory].covers;
        }
        *inode = over(f, f->inodes[directory].parent);
        return 0;
    }
    entry = entry_of((struct files *)(uintptr_t)f, directory, name);
    if (entry == NULL) {
        return ENOENT;
    }
    *inode = over(f, *entry);
    return 0;
}

static int resolve_from(const struct files *f, int directory, const char *path, bool follow,
                        unsigned *links, int *inode)
{
    if (*path == '/') {
        directory = over(f, FILES_ROOT);
    }
    for (;;) {
        char name[1024];
        size_t length;
        const char *rest;
        bool last;
        int found = -1;
        int error;

        path += strspn(path, "/");
        if (*path == '\0') {
            *inode = directory;
            return 0;
        }
        length = strcspn(path, "/");
        memcpy(name, path, length);
        name[length] = '\0';
        path += length;
        rest = path + strspn(path, "/");
        last = *rest == '\0';
        error = step(f, directory, name, &found);
        if (error != 0) {
            return error;
        }
        if (f->inodes[found].type == WATCH_FILE_LINK && (!last || *path == '/' || follow)) {
            if (++*links > WATCH_LINKS_MAX) {
                return ELOOP;
            }
            error = resolve_from(f, directory, f->inodes[found].target, true, links, &found);
            if (error != 0) {
                return error;
            }
        }
        if (last && *path != '/') {
            *inode = found;
            return 0;
        }
        if (f->inodes[found].type != WATCH_FILE_DIRECTORY) {
            return ENOTDIR;
        }
        directory = found;
    }
}

int files_resolve(const struct files *f, const char *path, bool follow, int *inode)
{
    unsigned links = 0;

    return resolve_from(f, over(f, FILES_ROOT), path, follow, &links, inode);
}

struct files_truth files_truth(const struct files *f, const char *path)
{
    struct files_truth truth;

    memset(&truth, 0, sizeof(truth));
    truth.error = files_resolve(f, path, true, &truth.inode) != 0;
    if (truth.error != 0) {
        truth.inode = 0;
        return truth;
    }
    truth.type = f->inodes[truth.inode].type;
    truth.generation = f->inodes[truth.inode].generation;
    if (truth.type != WATCH_FILE_OTHER) {
        truth.version = f->inodes[truth.inode].version;
    }
    return truth;
}

bool files_right(const struct files *f, enum watch_kind kind, const char *path,
                 const struct heard *heard)
{
    static const unsigned char absent[WATCH_STAMP_BYTES];
    const struct files_truth truth = files_truth(f, path);
    const struct inode *inode = &f->inodes[truth.inode];
    bool stamped = memcmp(heard->stamp, absent, sizeof(absent)) != 0;
    bool there = truth.error == 0;
    bool readable = there && (inode->mode & MAY_READ) != 0;

    if (kind == WATCH_NOT_EMPTY) {
        bool full = false;

        for (size_t i = 0; i < FILES_ENTRIES && there; i++) {
            full = full || (inode->type == WATCH_FILE_DIRECTORY && inode->entries[i].inode >= 0);
        }
        return stamped == (full && readable);
    }
    if (kind == WATCH_CONTENT) {
        bool content = readable && inode->type == WATCH_FILE_REGULAR;

        if (heard->has_content != content ||
            (content &&
             (heard->length != inode->size || (inode->size != 0 && heard->fill != inode->fill)))) {
            return false;
        }
    }
    return stamped == there;
}

/* ---- changes ---- */

static int inode_new(struct files *f, enum watch_file_type type, uint32_t device)
{
    for (int i = 0; i < FILES_INODES; i++) {
        struct inode *node = &f->inodes[i];

        if (node->type == 0) {
            uint32_t generation = node->generation + 1;

            memset(node, 0, sizeof(*node));
            node->type = type;
            node->mode = MAY_READ | MAY_SEARCH;
            node->device = device;
            node->generation = generation;
            node->mounted = -1;
            node->covers = -1;
            for (size_t e = 0; e < FILES_ENTRIES; e++) {
                node->entries[e].inode = -1;
            }
            /* A file with a number that was used before is another one. */
            changed(f, i, true);
            return i;
        }
    }
    return -1;
}

static void inode_unused(struct files *f, int inode)
{
    if (f->inodes[inode].links == 0 && f->inodes[inode].opens == 0) {
        f->inodes[inode].type = 0;
    }
}

/* The directory of the path and the last name. */
static int parent_of(const struct files *f, const char *path, int *directory, const char **name)
{
    char text[1024];
    const char *slash = strrchr(path, '/');

    snprintf(text, sizeof(text), "%.*s", (int)(slash - path) + 1, path);
    *name = slash + 1;
    return files_resolve(f, text, true, directory);
}

static int entry_add(struct files *f, int directory, const char *name, int inode)
{
    for (size_t i = 0; i < FILES_ENTRIES; i++) {
        if (f->inodes[directory].entries[i].inode < 0) {
            snprintf(f->inodes[directory].entries[i].name, 4, "%s", name);
            f->inodes[directory].entries[i].inode = inode;
            return 0;
        }
    }
    return ENOSPC;
}

int files_make(struct files *f, const char *path, enum watch_file_type type, const char *target)
{
    const char *name;
    int directory;
    int inode;
    int error = parent_of(f, path, &directory, &name);

    if (error != 0 || f->inodes[directory].type != WATCH_FILE_DIRECTORY) {
        return error != 0 ? error : ENOTDIR;
    }
    if (entry_of(f, directory, name) != NULL) {
        return EEXIST;
    }
    inode = inode_new(f, type, f->inodes[directory].device);
    if (inode < 0) {
        return ENOSPC;
    }
    error = entry_add(f, directory, name, inode);
    if (error != 0) {
        f->inodes[inode].type = 0;
        return error;
    }
    f->inodes[inode].links = 1;
    f->inodes[inode].parent = directory;
    f->inodes[inode].fill = 'a';
    if (target != NULL) {
        snprintf(f->inodes[inode].target, sizeof(f->inodes[inode].target), "%s", target);
    }
    changed(f, directory, true);
    post(f, directory);
    return 0;
}

int files_write(struct files *f, const char *path, uint64_t size, unsigned char fill)
{
    int inode;
    int error = files_resolve(f, path, true, &inode);

    if (error != 0 || f->inodes[inode].type != WATCH_FILE_REGULAR) {
        return error != 0 ? error : EISDIR;
    }
    f->inodes[inode].size = size;
    f->inodes[inode].fill = fill;
    changed(f, inode, true);
    post(f, inode);
    return 0;
}

static bool is_empty(const struct files *f, int directory)
{
    for (size_t i = 0; i < FILES_ENTRIES; i++) {
        if (f->inodes[directory].entries[i].inode >= 0) {
            return false;
        }
    }
    return true;
}

static void inode_unlinked(struct files *f, int inode)
{
    f->inodes[inode].links--;
    changed(f, inode, false);
    post(f, inode);
    inode_unused(f, inode);
}

int files_remove(struct files *f, const char *path)
{
    const char *name;
    int directory;
    int *entry;
    int inode;
    int error = parent_of(f, path, &directory, &name);

    entry = error == 0 ? entry_of(f, directory, name) : NULL;
    if (entry == NULL) {
        return ENOENT;
    }
    inode = *entry;
    if (f->inodes[inode].mounted >= 0 || !is_empty(f, inode)) {
        return EBUSY;
    }
    *entry = -1;
    changed(f, directory, true);
    inode_unlinked(f, inode);
    post(f, directory);
    return 0;
}

int files_rename(struct files *f, const char *from, const char *to)
{
    const char *name_from;
    const char *name_to;
    int directory_from;
    int directory_to;
    int *source;
    int *old;
    int moved;
    int replaced = -1;
    int error = parent_of(f, from, &directory_from, &name_from);

    if (error == 0) {
        error = parent_of(f, to, &directory_to, &name_to);
    }
    source = error == 0 ? entry_of(f, directory_from, name_from) : NULL;
    if (source == NULL || f->inodes[directory_to].type != WATCH_FILE_DIRECTORY) {
        return ENOENT;
    }
    moved = *source;
    old = entry_of(f, directory_to, name_to);
    if (f->inodes[directory_from].device != f->inodes[directory_to].device ||
        (old != NULL && *old == moved)) {
        return EINVAL;
    }
    /* Not into itself. */
    for (int up = directory_to; f->inodes[moved].type == WATCH_FILE_DIRECTORY;) {
        if (up == moved) {
            return EINVAL;
        }
        if (up == FILES_ROOT || f->inodes[up].covers >= 0) {
            break;
        }
        up = f->inodes[up].parent;
    }
    if (old != NULL) {
        if (f->inodes[*old].mounted >= 0 || !is_empty(f, *old) ||
            (f->inodes[*old].type == WATCH_FILE_DIRECTORY) !=
                (f->inodes[moved].type == WATCH_FILE_DIRECTORY)) {
            return ENOTEMPTY;
        }
        replaced = *old;
        *old = moved;
    }
    else if (entry_add(f, directory_to, name_to, moved) != 0) {
        return ENOSPC;
    }
    *source = -1;
    if (f->inodes[moved].type == WATCH_FILE_DIRECTORY) {
        f->inodes[moved].parent = directory_to;
    }
    changed(f, moved, false);
    changed(f, directory_from, true);
    changed(f, directory_to, true);
    if (replaced >= 0) {
        inode_unlinked(f, replaced);
    }
    post(f, directory_from);
    post(f, directory_to);
    post(f, moved);
    return 0;
}

int files_hard_link(struct files *f, const char *from, const char *to)
{
    const char *name;
    int directory;
    int inode;
    int error = files_resolve(f, from, false, &inode);

    if (error == 0) {
        error = parent_of(f, to, &directory, &name);
    }
    if (error != 0) {
        return error;
    }
    if (f->inodes[inode].type != WATCH_FILE_REGULAR ||
        f->inodes[directory].type != WATCH_FILE_DIRECTORY ||
        f->inodes[inode].device != f->inodes[directory].device) {
        return EXDEV;
    }
    if (entry_of(f, directory, name) != NULL || entry_add(f, directory, name, inode) != 0) {
        return EEXIST;
    }
    f->inodes[inode].links++;
    changed(f, inode, false);
    changed(f, directory, true);
    post(f, inode);
    post(f, directory);
    return 0;
}

int files_mode(struct files *f, const char *path, uint32_t mode)
{
    int inode;
    int error = files_resolve(f, path, true, &inode);

    if (error == 0) {
        f->inodes[inode].mode = mode;
        changed(f, inode, false);
        post(f, inode);
    }
    return error;
}

int files_old_time(struct files *f, const char *path)
{
    int inode;
    int error = files_resolve(f, path, true, &inode);

    if (error == 0) {
        changed(f, inode, false);
        f->inodes[inode].modified_ns = 1000000000;
        post(f, inode);
    }
    return error;
}

int files_mount(struct files *f, const char *path)
{
    int inode;
    int root;
    int file;
    int error = files_resolve(f, path, true, &inode);

    if (error != 0 || f->inodes[inode].type != WATCH_FILE_DIRECTORY || inode == FILES_ROOT) {
        return EINVAL;
    }
    root = inode_new(f, WATCH_FILE_DIRECTORY, ++f->next_device);
    file = root >= 0 ? inode_new(f, WATCH_FILE_REGULAR, f->next_device) : -1;
    if (file < 0) {
        if (root >= 0) {
            f->inodes[root].type = 0;
        }
        return ENOSPC;
    }
    f->inodes[root].links = 1;
    f->inodes[file].links = 1;
    (void)entry_add(f, root, "b", file);
    f->inodes[root].covers = inode;
    f->inodes[inode].mounted = root;
    while (f->inodes[inode].covers >= 0) {
        inode = f->inodes[inode].covers;
    }
    post(f, over(f, f->inodes[inode].parent));
    return 0;
}

int files_unmount(struct files *f, const char *path)
{
    int root;
    int covered;
    uint32_t device;
    int error = files_resolve(f, path, true, &root);

    if (error != 0) {
        return error;
    }
    device = f->inodes[root].device;
    for (root = 0; root < FILES_INODES; root++) {
        if (f->inodes[root].type != 0 && f->inodes[root].device == device) {
            if (f->inodes[root].mounted >= 0) {
                return EBUSY;
            }
        }
    }
    for (root = 0; root < FILES_INODES; root++) {
        if (f->inodes[root].type != 0 && f->inodes[root].device == device &&
            f->inodes[root].covers >= 0) {
            break;
        }
    }
    if (root == FILES_INODES) {
        return EINVAL;
    }
    covered = f->inodes[root].covers;
    f->inodes[covered].mounted = -1;
    for (int i = 0; i < FILES_INODES; i++) {
        if (f->inodes[i].type == 0 || f->inodes[i].device != device) {
            continue;
        }
        post(f, i);
        for (size_t d = 0; d < f->limit; d++) {
            if (f->descriptors[d].used && f->descriptors[d].inode == i) {
                f->descriptors[d].dead = true;
            }
        }
        f->inodes[i].type = 0;
        f->inodes[i].opens = 0;
    }
    while (f->inodes[covered].covers >= 0) {
        covered = f->inodes[covered].covers;
    }
    post(f, over(f, f->inodes[covered].parent));
    return 0;
}

static void some_path(struct files *f, char *path)
{
    static const char *const names[] = {"a", "b", "c"};
    size_t depth = 1 + next_random(&f->seed) % 4;

    path[0] = '\0';
    while (depth-- != 0) {
        strcat(path, "/");
        strcat(path, names[next_random(&f->seed) % 3]);
    }
}

void files_change_something(struct files *f)
{
    static const char *const targets[] = {"a", "b", "../a", "/a/b", "/c", "c/..", "/", "../b/c"};
    char path[32];
    char other[32];
    uint32_t dice = next_random(&f->seed) % 40;

    f->changes++;
    some_path(f, path);
    some_path(f, other);
    if (dice < 8) {
        (void)files_make(f, path, WATCH_FILE_DIRECTORY, NULL);
    }
    else if (dice < 13) {
        (void)files_make(f, path, WATCH_FILE_REGULAR, NULL);
    }
    else if (dice < 16) {
        (void)files_make(f, path, WATCH_FILE_LINK, targets[next_random(&f->seed) % 8]);
    }
    else if (dice < 17) {
        (void)files_make(f, path, WATCH_FILE_OTHER, NULL);
    }
    else if (dice < 22) {
        (void)files_write(f, path, next_random(&f->seed) % 3, (unsigned char)f->seed);
    }
    else if (dice < 26) {
        (void)files_remove(f, path);
    }
    else if (dice < 32) {
        (void)files_rename(f, path, other);
    }
    else if (dice < 33) {
        (void)files_hard_link(f, path, other);
    }
    else if (dice < 36) {
        int inode;

        /*
         * Not twice in one tick: rights that were others while the file was opened, and are
         * the old ones again with the old times, cannot be seen by anybody.
         */
        if (files_resolve(f, path, true, &inode) == 0 && f->inodes[inode].changed_ns != tick(f)) {
            /* Mostly all rights, or soon nothing is to be seen. */
            (void)files_mode(f, path, dice == 33 ? next_random(&f->seed) % 8 : 5);
        }
    }
    else if (dice < 37) {
        (void)files_old_time(f, path);
    }
    else if (dice < 38) {
        (void)files_mount(f, path);
    }
    else {
        (void)files_unmount(f, path);
    }
}

/* ---- the operations of the program ---- */

static void between(struct files *f)
{
    f->now_ns += 3000;
    if (f->change_one_in != 0 && next_random(&f->seed) % f->change_one_in == 0) {
        files_change_something(f);
    }
    if (f->between != NULL) {
        f->between(f);
    }
}

static void show(const struct files *f, int inode, struct watch_file *file)
{
    const struct inode *node = &f->inodes[inode];

    memset(file, 0, sizeof(*file));
    file->type = node->type;
    file->mode = node->mode;
    file->device = node->device;
    file->inode = (uint64_t)inode;
    file->size = node->size;
    file->modified_s = node->modified_ns / 1000000000;
    file->modified_ns = (uint32_t)(node->modified_ns % 1000000000);
    file->changed_s = node->changed_ns / 1000000000;
    file->changed_ns = (uint32_t)(node->changed_ns % 1000000000);
}

static struct descriptor *descriptor_at(struct files *f, int fd)
{
    if (fd < 0 || (size_t)fd >= f->limit || !f->descriptors[fd].used) {
        abort();
    }
    return &f->descriptors[fd];
}

static int lookup(struct files *f, int directory, const char *path, bool follow, int *inode)
{
    unsigned links = 0;

    if (directory < 0) {
        if (*path != '/') {
            abort();
        }
        return files_resolve(f, path, follow, inode);
    }
    if (descriptor_at(f, directory)->dead) {
        return ENOENT;
    }
    return resolve_from(f, f->descriptors[directory].inode, path, follow, &links, inode);
}

static int op_stat_at(void *ctx, int directory, const char *path, bool follow,
                      struct watch_file *file)
{
    struct files *f = ctx;
    int inode;
    int error;

    between(f);
    error = f->fault != 0 ? f->fault : lookup(f, directory, path, follow, &inode);
    if (error == 0) {
        show(f, inode, file);
    }
    return error;
}

static int op_stat_open(void *ctx, int fd, struct watch_file *file)
{
    struct files *f = ctx;
    const struct descriptor *d;

    between(f);
    d = descriptor_at(f, fd);
    if (d->dead) {
        return EBADF;
    }
    f->looks[d->inode]++;
    show(f, d->inode, file);
    return 0;
}

static int op_read_link(void *ctx, int directory, const char *name, char *to, size_t cap,
                        size_t *length)
{
    struct files *f = ctx;
    int inode;
    int error;

    between(f);
    error = lookup(f, directory, name, false, &inode);
    if (error != 0) {
        return error;
    }
    if (f->inodes[inode].type != WATCH_FILE_LINK) {
        return EINVAL;
    }
    *length = strlen(f->inodes[inode].target);
    if (*length > cap) {
        *length = cap;
    }
    memcpy(to, f->inodes[inode].target, *length);
    return 0;
}

static int op_open(void *ctx, int directory, const char *path, enum watch_file_type type,
                   bool follow, int *fd)
{
    struct files *f = ctx;
    const struct inode *node;
    int inode;
    int error;

    between(f);
    error = lookup(f, directory, path, follow, &inode);
    if (error != 0) {
        return error;
    }
    node = &f->inodes[inode];
    if (node->type == WATCH_FILE_LINK) {
        return ELOOP;
    }
    if (type == WATCH_FILE_DIRECTORY && node->type != WATCH_FILE_DIRECTORY) {
        return ENOTDIR;
    }
    if (node->type == WATCH_FILE_OTHER) {
        f->specials_opened++;
    }
    if ((node->mode & MAY_READ) == 0 &&
        (type != WATCH_FILE_DIRECTORY || (node->mode & MAY_SEARCH) == 0)) {
        return EACCES;
    }
    for (size_t i = 0; i < f->limit; i++) {
        struct descriptor *d = &f->descriptors[i];

        if (!d->used) {
            memset(d, 0, sizeof(*d));
            d->used = true;
            d->inode = inode;
            d->readable = (node->mode & MAY_READ) != 0;
            f->inodes[inode].opens++;
            *fd = (int)i;
            if (++f->nopen > f->most_open) {
                f->most_open = f->nopen;
            }
            return 0;
        }
    }
    return EMFILE;
}

static void op_close(void *ctx, int fd)
{
    struct files *f = ctx;
    struct descriptor *d = descriptor_at(f, fd);

    d->used = false;
    f->nopen--;
    if (!d->dead) {
        f->inodes[d->inode].opens--;
        inode_unused(f, d->inode);
    }
}

static int op_arm(void *ctx, int fd)
{
    struct files *f = ctx;
    struct descriptor *d;

    between(f);
    d = descriptor_at(f, fd);
    if (d->dead) {
        return ENOENT;
    }
    CHECK(!d->armed && !d->fired);
    d->armed = true;
    return 0;
}

static bool op_remote(void *ctx, int fd)
{
    (void)fd;
    return ((struct files *)ctx)->remote;
}

static int op_read(void *ctx, int fd, unsigned char *bytes, size_t cap, size_t *length)
{
    struct files *f = ctx;
    const struct descriptor *d;

    between(f);
    d = descriptor_at(f, fd);
    if (f->fault != 0 || d->dead || !d->readable) {
        return f->fault != 0 ? f->fault : EBADF;
    }
    *length = f->inodes[d->inode].size < cap ? (size_t)f->inodes[d->inode].size : cap;
    memset(bytes, f->inodes[d->inode].fill, *length);
    return 0;
}

static int op_list(void *ctx, int fd, size_t max, void (*each)(void *arg, const char *name),
                   void *arg)
{
    struct files *f = ctx;
    const struct descriptor *d;

    between(f);
    d = descriptor_at(f, fd);
    if (f->fault != 0 || d->dead || !d->readable) {
        return f->fault != 0 ? f->fault : EBADF;
    }
    for (size_t i = 0; i < FILES_ENTRIES && max != 0; i++) {
        if (f->inodes[d->inode].entries[i].inode >= 0) {
            each(arg, f->inodes[d->inode].entries[i].name);
            max--;
        }
    }
    return 0;
}

static void hear(struct files *f, const unsigned char *bytes, size_t length)
{
    uint32_t type = watch_wire_get(bytes + 4);
    uint32_t id = watch_wire_get(bytes + 8);
    struct heard *heard;

    if (id == 0 || id >= FILES_IDS || watch_wire_get(bytes) != length - 4) {
        abort();
    }
    heard = &f->heard[id];
    CHECK(heard->forgotten == 0);
    switch (type) {
    case WATCH_WIRE_STATE:
    case WATCH_WIRE_CONTENT:
        CHECK(type == WATCH_WIRE_CONTENT || length == WATCH_WIRE_STATE_BYTES);
        CHECK(heard->count == 0 ||
              memcmp(heard->stamp, bytes + WATCH_WIRE_HEADER, WATCH_STAMP_BYTES) != 0);
        heard->count++;
        heard->absences += bytes[WATCH_WIRE_HEADER] == 0;
        memcpy(heard->stamp, bytes + WATCH_WIRE_HEADER, WATCH_STAMP_BYTES);
        heard->has_content = type == WATCH_WIRE_CONTENT;
        heard->length = length - WATCH_WIRE_STATE_BYTES;
        heard->fill = heard->length != 0 ? bytes[WATCH_WIRE_STATE_BYTES] : 0;
        break;
    case WATCH_WIRE_LOOKED:
        /* Also when it is what was said before. */
        CHECK(length == WATCH_WIRE_STATE_BYTES);
        heard->looked++;
        heard->looked_there = bytes[WATCH_WIRE_HEADER] != 0;
        heard->absences +=
            bytes[WATCH_WIRE_HEADER] == 0 && (heard->count == 0 || heard->stamp[0] != 0);
        memcpy(heard->stamp, bytes + WATCH_WIRE_HEADER, WATCH_STAMP_BYTES);
        heard->has_content = false;
        heard->length = 0;
        break;
    case WATCH_WIRE_FORGOTTEN:
        heard->forgotten++;
        break;
    case WATCH_WIRE_NOTE:
        heard->notes[watch_wire_get(bytes + WATCH_WIRE_HEADER)]++;
        break;
    default:
        abort();
    }
}

static int op_say(void *ctx, const unsigned char *bytes, size_t length)
{
    struct files *f = ctx;

    between(f);
    if (f->say_error != 0) {
        return f->say_error;
    }
    if (f->said != NULL) {
        f->said(f, bytes, length);
    }
    else {
        hear(f, bytes, length);
    }
    return 0;
}

static uint64_t op_clock(void *ctx)
{
    return (uint64_t)((struct files *)ctx)->now_ns / 1000000;
}

static void op_clock_real(void *ctx, int64_t *seconds, uint32_t *nanoseconds)
{
    const struct files *f = ctx;

    *seconds = f->now_ns / 1000000000;
    *nanoseconds = (uint32_t)(f->now_ns % 1000000000);
}

static bool memory_fails(struct files *f)
{
    return f->fail_at > 0 && --f->fail_at == 0;
}

static void *op_alloc(void *ctx, size_t size)
{
    struct files *f = ctx;
    void *memory = memory_fails(f) ? NULL : malloc(size);

    f->live += memory != NULL;
    return memory;
}

static void *op_realloc(void *ctx, void *memory, size_t size)
{
    struct files *f = ctx;
    void *grown = memory_fails(f) ? NULL : realloc(memory, size);

    f->live += memory == NULL && grown != NULL;
    return grown;
}

static void op_free(void *ctx, void *memory)
{
    ((struct files *)ctx)->live -= memory != NULL;
    free(memory);
}

/* ---- the program ---- */

struct files *files_new(int64_t tick_ns, size_t limit)
{
    struct files *f = calloc(1, sizeof(*f));

    if (f == NULL || limit > FILES_DESCRIPTORS) {
        abort();
    }
    f->limit = limit;
    f->tick_ns = tick_ns;
    f->now_ns = 1700000000123456789;
    f->next_device = 1;
    f->ops = (struct watch_ops){
        .ctx = f,
        .mem = {f, op_alloc, op_realloc, op_free},
        .clock_ms = op_clock,
        .clock_real = op_clock_real,
        .stat_at = op_stat_at,
        .stat_open = op_stat_open,
        .read_link = op_read_link,
        .open = op_open,
        .close = op_close,
        .arm = op_arm,
        .remote = op_remote,
        .read = op_read,
        .list = op_list,
        .say = op_say,
    };
    if (inode_new(f, WATCH_FILE_DIRECTORY, 1) != FILES_ROOT) {
        abort();
    }
    f->inodes[FILES_ROOT].links = 1;
    f->paths = watch_paths_make(&f->ops, limit);
    return f;
}

void files_restart(struct files *f)
{
    if (f->paths != NULL) {
        watch_paths_free(f->paths);
    }
    CHECK_INT(f->nopen, 0);
    CHECK_INT(f->live, 0);
    memset(f->heard, 0, sizeof(f->heard));
    f->paths = watch_paths_make(&f->ops, f->limit);
}

void files_free(struct files *f)
{
    if (f->paths != NULL) {
        watch_paths_free(f->paths);
    }
    CHECK_INT(f->nopen, 0);
    CHECK_INT(f->live, 0);
    free(f);
}

int files_ask(struct files *f, uint32_t id, enum watch_kind kind, const char *path)
{
    unsigned char message[WATCH_WIRE_REQUEST_MAX];
    size_t size = WATCH_WIRE_HEADER + 4 + strlen(path);

    watch_wire_header(message, (uint32_t)size, WATCH_WIRE_WATCH, id);
    watch_wire_put(message + WATCH_WIRE_HEADER, kind);
    memcpy(message + WATCH_WIRE_HEADER + 4, path, strlen(path));
    return watch_paths_take(f->paths, message, size);
}

int files_forget(struct files *f, uint32_t id)
{
    unsigned char message[WATCH_WIRE_HEADER];

    watch_wire_header(message, sizeof(message), WATCH_WIRE_FORGET, id);
    return watch_paths_take(f->paths, message, sizeof(message));
}

int files_look(struct files *f, uint32_t id)
{
    unsigned char message[WATCH_WIRE_HEADER];

    watch_wire_header(message, sizeof(message), WATCH_WIRE_LOOK, id);
    return watch_paths_take(f->paths, message, sizeof(message));
}

void files_pass(struct files *f, uint64_t ms)
{
    f->now_ns += (int64_t)ms * 1000000;
}

int files_run(struct files *f, uint64_t ms)
{
    int64_t end_ns = f->now_ns + (int64_t)ms * 1000000;

    for (;;) {
        int wait_ms = 0;
        int error;

        for (size_t i = 0; i < f->limit; i++) {
            struct descriptor *d = &f->descriptors[i];

            if (d->used && d->fired) {
                d->fired = false;
                watch_paths_event(f->paths, (int)i);
            }
        }
        error = watch_paths_turn(f->paths, &wait_ms);
        if (error != 0) {
            return error;
        }
        between(f);
        for (size_t i = 0; i < f->limit && wait_ms != 0; i++) {
            if (f->descriptors[i].used && f->descriptors[i].fired) {
                wait_ms = 0;
            }
        }
        if (wait_ms != 0 && (wait_ms < 0 || f->now_ns + (int64_t)wait_ms * 1000000 > end_ns)) {
            f->now_ns = end_ns > f->now_ns ? end_ns : f->now_ns;
            return 0;
        }
        if (wait_ms > 0) {
            files_pass(f, (uint64_t)wait_ms);
        }
        if (f->now_ns > end_ns) {
            return 0;
        }
    }
}
