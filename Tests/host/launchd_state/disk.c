/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "disk.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

void disk_init(struct disk *disk)
{
    memset(disk, 0, sizeof(*disk));
    disk->mode = S_IFDIR | 0755;
    disk->uid = DISK_OWNER;
}

static int seen(const struct disk_name *name)
{
    return name->n == 0 ? NO_NODE : name->node[name->n - 1];
}

static struct disk_name *name_of(struct disk *disk, const char *text)
{
    struct disk_name *unused = NULL;

    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (disk->names[i].n != 0 && strcmp(disk->names[i].text, text) == 0) {
            return &disk->names[i];
        }
        if (disk->names[i].n == 0 && unused == NULL) {
            unused = &disk->names[i];
        }
    }
    if (unused == NULL || strlen(text) >= sizeof(unused->text)) {
        abort();
    }
    strcpy(unused->text, text);
    unused->n = 1;
    unused->node[0] = NO_NODE;
    unused->when[0] = 0;
    return unused;
}

int disk_find(const struct disk *disk, const char *name)
{
    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (disk->names[i].n != 0 && strcmp(disk->names[i].text, name) == 0) {
            return seen(&disk->names[i]);
        }
    }
    return NO_NODE;
}

int disk_synced(const struct disk *disk, const char *name)
{
    for (size_t i = 0; i < DISK_NAMES; i++) {
        if (disk->names[i].n != 0 && strcmp(disk->names[i].text, name) == 0) {
            return disk->names[i].node[0];
        }
    }
    return NO_NODE;
}

static void name_change(struct disk *disk, const char *text, int node, unsigned when)
{
    struct disk_name *name = name_of(disk, text);

    if (name->n == DISK_CHANGES) {
        abort();
    }
    name->node[name->n] = node;
    name->when[name->n++] = when;
}

/* Whether a name, now or before a sync, or an open file has the node. */
static bool referred(const struct disk *disk, int node)
{
    for (size_t i = 0; i < DISK_NAMES; i++) {
        for (size_t j = 0; j < disk->names[i].n; j++) {
            if (disk->names[i].node[j] == node) {
                return true;
            }
        }
    }
    for (size_t i = 0; i < DISK_FDS; i++) {
        if (disk->fds[i].used && disk->fds[i].node == node) {
            return true;
        }
    }
    return false;
}

static int node_new(struct disk *disk, mode_t mode)
{
    for (int i = 0; i < DISK_NODES; i++) {
        if (!disk->nodes[i].used || !referred(disk, i)) {
            memset(&disk->nodes[i], 0, sizeof(disk->nodes[i]));
            disk->nodes[i].used = true;
            disk->nodes[i].uid = DISK_OWNER;
            disk->nodes[i].mode = mode;
            return i;
        }
    }
    abort();
}

static void node_keep(struct disk_node *node)
{
    memcpy(node->kept, node->bytes, sizeof(node->kept));
    node->kept_size = node->size;
    node->kept_mode = node->mode;
    node->nchunks = 0;
}

static void names_keep(struct disk *disk)
{
    for (size_t i = 0; i < DISK_NAMES; i++) {
        struct disk_name *name = &disk->names[i];

        if (name->n != 0) {
            name->node[0] = seen(name);
            name->when[0] = 0;
            name->n = name->node[0] == NO_NODE ? 0 : 1;
        }
    }
}

int disk_put(struct disk *disk, const char *name, mode_t mode, const char *text)
{
    int node = node_new(disk, mode);

    disk->nodes[node].size = strlen(text);
    memcpy(disk->nodes[node].bytes, text, strlen(text));
    node_keep(&disk->nodes[node]);
    name_change(disk, name, node, 0);
    names_keep(disk);
    return node;
}

size_t disk_count(const struct disk *disk, const char *part)
{
    size_t count = 0;

    for (size_t i = 0; i < DISK_NAMES; i++) {
        count += seen(&disk->names[i]) != NO_NODE && strstr(disk->names[i].text, part) != NULL;
    }
    return count;
}

bool disk_open_files(const struct disk *disk)
{
    for (size_t i = 0; i < DISK_FDS; i++) {
        if (disk->fds[i].used) {
            return true;
        }
    }
    return false;
}

static nlink_t links(const struct disk *disk, int node)
{
    nlink_t count = 0;

    if (disk->nodes[node].counted != 0) {
        return disk->nodes[node].counted;
    }
    for (size_t i = 0; i < DISK_NAMES; i++) {
        count += seen(&disk->names[i]) == node;
    }
    return count;
}

/* ---- the calls ---- */

/* Whether this call fails, and in *act whether it does its work. */
static int begin(struct disk *disk, enum disk_call call, bool *act)
{
    bool fail = false;

    if ((disk->kinds & (1u << call)) != 0) {
        disk->calls++;
        fail = disk->fail_at != 0 &&
               (disk->calls == disk->fail_at || (disk->sticky && disk->calls > disk->fail_at));
    }
    if (fail) {
        disk->failed = call;
        disk->failed_kinds |= 1u << call;
    }
    *act = !fail || disk->done_also;
    return fail ? disk->error : 0;
}

static int finish(struct disk *disk, int error)
{
    struct disk_record *record = disk->record;

    if (record != NULL) {
        if (record->n == DISK_SNAPSHOTS) {
            abort();
        }
        record->at[record->n] = *disk;
        record->at[record->n++].record = NULL;
    }
    return error;
}

static int fake_open(void *ctx, int directory, const char *name, int flags, mode_t mode, int *fd)
{
    const int needed = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_OPEN, &act);
    int node;
    size_t i = 0;

    if (directory != DISK_DIRECTORY || (flags & needed) != needed ||
        ((flags & O_CREAT) != 0 && (flags & O_EXCL) == 0)) {
        disk->bad_calls++;
    }
    if (error != 0) {
        return error;
    }
    node = disk_find(disk, name);
    if ((flags & O_CREAT) != 0) {
        if (node != NO_NODE) {
            return EEXIST;
        }
        node = node_new(disk, S_IFREG | mode);
        name_change(disk, name, node, ++disk->changes);
    }
    if (node == NO_NODE) {
        return ENOENT;
    }
    if (S_ISLNK(disk->nodes[node].mode)) {
        return ELOOP;
    }
    while (disk->fds[i].used) {
        if (++i == DISK_FDS) {
            abort();
        }
    }
    disk->fds[i].used = true;
    disk->fds[i].node = node;
    disk->fds[i].at = 0;
    disk->fds[i].write = (flags & O_ACCMODE) != O_RDONLY;
    *fd = (int)i;
    return finish(disk, 0);
}

static bool fd_good(struct disk *disk, int fd)
{
    if (fd < 0 || fd >= DISK_FDS || !disk->fds[fd].used) {
        disk->bad_calls++;
        return false;
    }
    return true;
}

static void fake_close(void *ctx, int fd)
{
    struct disk *disk = ctx;

    if (fd_good(disk, fd)) {
        disk->fds[fd].used = false;
    }
}

static int fake_stat(void *ctx, int fd, struct stat *st)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_STAT, &act);

    memset(st, 0, sizeof(*st));
    if (error != 0) {
        return error;
    }
    if (fd == DISK_DIRECTORY) {
        st->st_mode = disk->mode;
        st->st_uid = disk->uid;
        return 0;
    }
    if (!fd_good(disk, fd)) {
        return EBADF;
    }
    st->st_mode = disk->nodes[disk->fds[fd].node].mode;
    st->st_uid = disk->nodes[disk->fds[fd].node].uid;
    st->st_size = (off_t)disk->nodes[disk->fds[fd].node].size + disk->more;
    st->st_nlink = links(disk, disk->fds[fd].node);
    return 0;
}

static int fake_chmod(void *ctx, int fd, mode_t mode)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_CHMOD, &act);

    if (!fd_good(disk, fd)) {
        return EBADF;
    }
    if (act) {
        disk->nodes[disk->fds[fd].node].mode = S_IFREG | mode;
    }
    return finish(disk, error);
}

static int fake_read(void *ctx, int fd, void *bytes, size_t length, size_t *done)
{
    struct disk *disk = ctx;
    const struct disk_node *node;
    bool act;
    int error = begin(disk, CALL_READ, &act);

    if (error != 0 || !fd_good(disk, fd)) {
        return error != 0 ? error : EBADF;
    }
    node = &disk->nodes[disk->fds[fd].node];
    *done = node->size - disk->fds[fd].at;
    *done = *done < length ? *done : length;
    *done = *done < 9 ? *done : 9;
    memcpy(bytes, node->bytes + disk->fds[fd].at, *done);
    disk->fds[fd].at += *done;
    return 0;
}

static int fake_write(void *ctx, int fd, const void *bytes, size_t length, size_t *done)
{
    struct disk *disk = ctx;
    struct disk_node *node;
    bool act;
    int error = begin(disk, CALL_WRITE, &act);

    if (!fd_good(disk, fd) || !disk->fds[fd].write) {
        disk->bad_calls++;
        return EBADF;
    }
    if (error != 0) {
        return error;
    }
    node = &disk->nodes[disk->fds[fd].node];
    *done = length < 7 ? length : 7;
    if (disk->fds[fd].at + *done > DISK_BYTES || node->nchunks == DISK_CHUNKS) {
        abort();
    }
    memcpy(node->bytes + disk->fds[fd].at, bytes, *done);
    node->chunks[node->nchunks].at = disk->fds[fd].at;
    node->chunks[node->nchunks++].length = *done;
    disk->fds[fd].at += *done;
    node->size = disk->fds[fd].at > node->size ? disk->fds[fd].at : node->size;
    return finish(disk, 0);
}

static void sync_now(struct disk *disk, int fd)
{
    if (fd == DISK_DIRECTORY) {
        names_keep(disk);
    }
    else if (fd_good(disk, fd) && !disk->nodes[disk->fds[fd].node].lost) {
        node_keep(&disk->nodes[disk->fds[fd].node]);
    }
}

static int sync_call(struct disk *disk, int fd, bool saves)
{
    bool act;
    int error = begin(disk, CALL_SYNC, &act);

    if (error != 0 && error != EINTR && fd != DISK_DIRECTORY && fd_good(disk, fd)) {
        disk->nodes[disk->fds[fd].node].lost = true;
    }
    if (act && saves) {
        sync_now(disk, fd);
    }
    return finish(disk, error);
}

static int fake_sync_medium(void *ctx, int fd)
{
    struct disk *disk = ctx;

    return disk->no_medium ? ENOTSUP : sync_call(disk, fd, true);
}

/* Where there is a sync of the medium this one leaves the data in the disk's cache. */
static int fake_sync(void *ctx, int fd)
{
    struct disk *disk = ctx;

    return sync_call(disk, fd, disk->no_medium);
}

static int fake_link(void *ctx, int directory, const char *from, const char *to)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_LINK, &act);
    int node = disk_find(disk, from);

    if (directory != DISK_DIRECTORY) {
        disk->bad_calls++;
    }
    if (!act) {
        return error;
    }
    if (disk->no_links) {
        return ENOTSUP;
    }
    if (node != NO_NODE && S_ISDIR(disk->nodes[node].mode)) {
        return EPERM;
    }
    if (node == NO_NODE || disk_find(disk, to) != NO_NODE) {
        return node == NO_NODE ? ENOENT : EEXIST;
    }
    name_change(disk, to, node, ++disk->changes);
    return finish(disk, error);
}

/* A directory replaces only an empty one, and nothing else replaces a directory. */
static int replace_error(const struct disk *disk, int node, int old)
{
    bool directory = S_ISDIR(disk->nodes[node].mode);

    if (old == NO_NODE || old == node) {
        return 0;
    }
    if (!S_ISDIR(disk->nodes[old].mode)) {
        return directory ? ENOTDIR : 0;
    }
    return !directory ? EISDIR : disk->nodes[old].size != 0 ? ENOTEMPTY : 0;
}

static int fake_rename(void *ctx, int directory, const char *from, const char *to)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_RENAME, &act);
    int node = disk_find(disk, from);

    if (directory != DISK_DIRECTORY) {
        disk->bad_calls++;
    }
    if (!act) {
        return error;
    }
    if (node == NO_NODE) {
        return ENOENT;
    }
    if (disk->busy != NULL && (strcmp(from, disk->busy) == 0 || strcmp(to, disk->busy) == 0)) {
        return EBUSY;
    }
    if (replace_error(disk, node, disk_find(disk, to)) != 0) {
        return replace_error(disk, node, disk_find(disk, to));
    }
    if (disk_find(disk, to) != node) {
        disk->changes++;
        name_change(disk, to, node, disk->changes);
        name_change(disk, from, NO_NODE, disk->changes);
    }
    return finish(disk, error);
}

static int fake_unlink(void *ctx, int directory, const char *name)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_UNLINK, &act);

    if (directory != DISK_DIRECTORY) {
        disk->bad_calls++;
    }
    if (!act) {
        return error;
    }
    if (disk_find(disk, name) == NO_NODE) {
        return ENOENT;
    }
    name_change(disk, name, NO_NODE, ++disk->changes);
    return finish(disk, error);
}

static int fake_list(void *ctx, int directory, bool (*callback)(void *arg, const char *name),
                     void *arg)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_LIST, &act);

    if (directory != DISK_DIRECTORY) {
        disk->bad_calls++;
    }
    for (size_t i = 0; act && i < DISK_NAMES; i++) {
        if (seen(&disk->names[i]) != NO_NODE && !callback(arg, disk->names[i].text)) {
            break;
        }
    }
    return error;
}

static int fake_random(void *ctx, void *bytes, size_t length)
{
    struct disk *disk = ctx;
    bool act;
    int error = begin(disk, CALL_RANDOM, &act);

    /* The first number comes twice, as if somebody had the name already. */
    memset(bytes, (int)(disk->random++ / 2 + 1) & 0xff, length);
    return error;
}

static void *fake_allocate(void *ctx, size_t size)
{
    return ((struct disk *)ctx)->no_memory ? NULL : malloc(size);
}

struct state_files disk_files(struct disk *disk)
{
    return (struct state_files){
        .ctx = disk,
        .owner = DISK_OWNER,
        .open = fake_open,
        .close = fake_close,
        .stat = fake_stat,
        .chmod = fake_chmod,
        .read = fake_read,
        .write = fake_write,
        .sync_medium = fake_sync_medium,
        .sync = fake_sync,
        .link = fake_link,
        .rename = fake_rename,
        .unlink = fake_unlink,
        .list = fake_list,
        .random = fake_random,
        .allocate = fake_allocate,
    };
}

/* ---- the power cut ---- */

static unsigned choose(unsigned long *index, unsigned ways)
{
    unsigned choice = (unsigned)(*index % ways);

    *index /= ways;
    return choice;
}

static void cut_node(struct disk_node *node, unsigned long *index)
{
    if (node->nchunks != 0 || node->kept_mode != node->mode) {
        for (size_t i = 0; i < node->nchunks; i++) {
            if (choose(index, 2) != 0) {
                memcpy(node->kept + node->chunks[i].at, node->bytes + node->chunks[i].at,
                       node->chunks[i].length);
            }
        }
        if (choose(index, 2) != 0) {
            node->kept_size = node->size;
        }
        if (choose(index, 2) != 0) {
            node->kept_mode = node->mode;
        }
    }
    memcpy(node->bytes, node->kept, sizeof(node->bytes));
    node->size = node->kept_size;
    node->mode = node->kept_mode;
    node->nchunks = 0;
    node->lost = false;
}

bool disk_cut(const struct disk *disk, unsigned long index, struct disk *after)
{
    unsigned until = 0;
    bool count_names;

    *after = *disk;
    memset(after->fds, 0, sizeof(after->fds));
    after->record = NULL;
    after->kinds = 0;
    count_names = choose(&index, 2) != 0;
    if (disk->ordered) {
        until = choose(&index, disk->changes + 1);
    }
    for (size_t i = 0; i < DISK_NAMES; i++) {
        struct disk_name *name = &after->names[i];
        size_t pick = 0;

        if (name->n > 1) {
            if (!disk->ordered) {
                pick = choose(&index, (unsigned)name->n);
            }
            while (disk->ordered && pick + 1 < name->n && name->when[pick + 1] <= until) {
                pick++;
            }
            name->node[name->n - 1] = name->node[pick];
        }
    }
    names_keep(after);
    for (int i = 0; i < DISK_NODES; i++) {
        struct disk_node *node = &after->nodes[i];

        /* Also for a node without a name, so that every index has the same meaning. */
        if (node->used && referred(disk, i)) {
            cut_node(node, &index);
        }
        node->counted = 0;
        node->used = node->used && links(after, i) != 0;
        /* Some file systems count the names after a crash, others trust the node. */
        node->counted = node->used && !count_names ? 1 : 0;
    }
    return index == 0;
}
