/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The contents of a file. They are in the page cache once, and get their blocks when the pages are
 * written out; until then the file has a reservation for them (read-write.md, sections 6 and 7).
 */

#include <sys/param.h>

#include <sys/buf.h>
#include <sys/csr.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/fsctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/xattr.h>

#include <vfs/vfs_support.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

/* What a read of a compressed file unpacks at a time: four of the chunks it is stored in. */
#define UNPACK_SIZE 262144
/* With more pieces than this waiting, all of them are written. */
#define DIRTY_PIECES 512u

/* ---- Compressed files ---- */

/* Unpacks a part of a compressed file into memory of the kernel, and zeros what is past its end. */
static int unpack(struct apfs_node *node, uint64_t offset, uint8_t *into, size_t length)
{
    struct apfs_mounted *m = node->mounted;
    size_t want = 0;
    size_t done = 0;
    int error = APFS_ERR_OK;

    if (offset < node->size)
        want = (size_t)MIN((uint64_t)length, node->size - offset);
    while (error == APFS_ERR_OK && done < want) {
        size_t got = 0;

        lck_mtx_lock(m->core_lock);
        error =
            apfs_volume_read(&m->volume, node->ino, offset + done, into + done, want - done, &got);
        lck_mtx_unlock(m->core_lock);
        if (error == APFS_ERR_OK && got == 0)
            error = APFS_ERR_CORRUPT;
        done += got;
    }
    memset(into + done, 0, length - done);
    return apfs_errno(error);
}

/* The end of the run of pages from this one that are all valid, or all not. */
static int pages_run(upl_page_info_t *pages, int from, int length, bool *valid)
{
    int to = from + PAGE_SIZE;

    *valid = upl_valid_page(pages, from / PAGE_SIZE);
    while (to < length && (bool)upl_valid_page(pages, to / PAGE_SIZE) == *valid)
        to += PAGE_SIZE;
    return to;
}

/* What the kernel put into pages through a mapping of its own is not a change of the file. */
#define UNPACKED (UPL_COMMIT_CLEAR_DIRTY | UPL_COMMIT_WRITTEN_BY_KERNEL | UPL_COMMIT_FREE_ON_EMPTY)

/*
 * Brings pages of a compressed file into the cache. Those that are there stay as they are, but are
 * committed with the others: on arm64 a page counts as modified once it is mapped for writing.
 */
static int unpack_pages(vnode_t vp, off_t offset, int length)
{
    struct apfs_node *node = apfs_node_of(vp);
    upl_page_info_t *pages = NULL;
    vm_offset_t memory = 0;
    upl_t upl = NULL;
    bool valid;
    int error = 0;

    if (ubc_create_upl(vp, offset, length, &upl, &pages, UPL_FILE_IO | UPL_SET_LITE) !=
            KERN_SUCCESS ||
        upl == NULL)
        return ENOMEM;
    if (ubc_upl_map(upl, &memory) != KERN_SUCCESS) {
        ubc_upl_abort(upl, 0);
        return ENOMEM;
    }
    for (int from = 0, to; from < length && error == 0; from = to) {
        to = pages_run(pages, from, length, &valid);
        if (!valid)
            error = unpack(node, (uint64_t)(offset + from), (uint8_t *)memory + from,
                           (size_t)(to - from));
    }
    ubc_upl_unmap(upl);
    if (error == 0) {
        ubc_upl_commit_range(upl, 0, (upl_size_t)length, UNPACKED | UPL_COMMIT_SPECULATE);
        return 0;
    }
    /* The pages that were valid keep their contents; the others are given up. */
    for (int at = 0; at < length; at += PAGE_SIZE) {
        if (upl_valid_page(pages, at / PAGE_SIZE))
            ubc_upl_commit_range(upl, (upl_offset_t)at, PAGE_SIZE, UNPACKED);
        else
            ubc_upl_abort_range(upl, (upl_offset_t)at, PAGE_SIZE,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
    }
    return error;
}

static int read_compressed(vnode_t vp, uio_t uio)
{
    const off_t size = (off_t)apfs_node_of(vp)->size;
    int error = 0;

    while (error == 0 && uio_resid(uio) > 0 && uio_offset(uio) < size) {
        const off_t offset = uio_offset(uio);
        const off_t from = trunc_page_64(offset);
        const int span = (int)MIN((off_t)UNPACK_SIZE, (off_t)round_page_64(size) - from);
        const int want = (int)MIN(MIN(uio_resid(uio), (user_ssize_t)(size - offset)),
                                  (user_ssize_t)(span - (offset - from)));
        int left = want;

        /* Copies while the pages are there, and says how much it did not. */
        error = cluster_copy_ubc_data(vp, uio, &left, 0);
        if (error == 0 && left == want) {
            /* The page may be taken back before the copy, so that is tried again, not assumed. */
            error = unpack_pages(vp, from, span);
        }
    }
    return error;
}

int apfs_file_expand(struct apfs_node *node)
{
    struct apfs_expansion state = {0, 0};
    struct apfs_mounted *m = node->mounted;
    int error = 0;
    int rc;

    if (!apfs_node_compressed(node))
        return 0;
    /* Part by part, with a turn for others after each. */
    do {
        error = apfs_change_begin(m);
        if (error != 0)
            return error; /* what there is of it goes with the next mount */
        do
            rc = apfs_volume_expand(&m->volume, node->ino, &state, apfs_now());
        while (apfs_change_again(m, &rc));
        if (rc == APFS_ERR_OK && state.hidden == 0)
            rc = apfs_node_refresh(node);
        error = apfs_change_end(m, rc);
    } while (error == 0 && state.hidden != 0);
    return error;
}

/* ---- What a file has and what it was promised ---- */

/* The run at an offset, up to an end, that needs no more blocks, or that needs them all. */
static int run_covered(struct apfs_node *node, uint64_t at, uint64_t end, uint64_t *run,
                       bool *covered)
{
    struct apfs_extent x;
    int error;

    lck_mtx_lock(node->leaf);
    *run = apfs_ranges_run(&node->reserved, at, end, covered);
    lck_mtx_unlock(node->leaf);
    if (*covered)
        return 0;
    error = apfs_node_extent_locked(node, at, &x);
    if (error == APFS_ERR_OK) {
        *covered = x.paddr != 0;
        *run = MIN(*run, x.offset + x.length - at);
    }
    return error;
}

/* Whether a write to a part of the file could need blocks. With `data` held in any way. */
static bool all_covered(struct apfs_node *node, uint64_t at, uint64_t end)
{
    struct apfs_mounted *m = node->mounted;
    bool covered = true;
    uint64_t run;

    /* Mostly it is one run, which is known without the core. */
    lck_mtx_lock(node->leaf);
    if (at >= node->extent.offset && end - node->extent.offset <= node->extent.length &&
        node->extent.paddr != 0) {
        lck_mtx_unlock(node->leaf);
        return true;
    }
    lck_mtx_unlock(node->leaf);
    lck_mtx_lock(m->core_lock);
    while (covered && at < end) {
        if (run_covered(node, at, end, &run, &covered) != APFS_ERR_OK)
            covered = false;
        at += run;
    }
    lck_mtx_unlock(m->core_lock);
    return covered;
}

/*
 * Promises blocks for the range, which is of whole blocks, all or none. `added` gets the parts
 * that had none, for a caller that may have to give them back. With `data` held exclusive.
 */
static int reserve(struct apfs_node *node, uint64_t start, uint64_t end, struct apfs_ranges *added)
{
    struct apfs_mounted *m = node->mounted;
    const uint64_t before = added->bytes;
    uint64_t run;
    bool covered;
    int rc = APFS_ERR_OK;
    int error = apfs_change_begin(m);

    if (error != 0)
        return error;
    for (uint64_t at = start; at < end && rc == APFS_ERR_OK; at += run) {
        rc = run_covered(node, at, end, &run, &covered);
        if (rc == APFS_ERR_OK && !covered)
            apfs_ranges_add(added, at, at + run);
    }
    if (rc == APFS_ERR_OK && added->bytes != before)
        rc = apfs_volume_reserve(&m->volume, (added->bytes - before) / m->block_size);
    if (rc == APFS_ERR_OK) {
        uint64_t to;

        lck_mtx_lock(node->leaf);
        for (uint64_t at = start; apfs_ranges_next(added, at, &at, &to) && at < end; at = to)
            apfs_ranges_add(&node->reserved, at, MIN(to, end));
        lck_mtx_unlock(node->leaf);
    }
    else {
        apfs_ranges_remove(added, start, end);
    }
    return apfs_change_end(m, rc);
}

/* With core_lock held. */
static void unreserve_locked(struct apfs_node *node, uint64_t start, uint64_t end)
{
    struct apfs_mounted *m = node->mounted;
    uint64_t bytes;

    lck_mtx_lock(node->leaf);
    bytes = node->reserved.bytes;
    apfs_ranges_remove(&node->reserved, start, end);
    bytes -= node->reserved.bytes;
    lck_mtx_unlock(node->leaf);
    if (bytes != 0 && m->writer != NULL)
        apfs_volume_unreserve(&m->volume, bytes / m->block_size);
}

void apfs_file_unreserve(struct apfs_node *node, uint64_t start, uint64_t end)
{
    bool any;

    lck_mtx_lock(node->leaf);
    any = node->reserved.count != 0;
    lck_mtx_unlock(node->leaf);
    if (!any)
        return;
    lck_mtx_lock(node->mounted->core_lock);
    unreserve_locked(node, start, end);
    lck_mtx_unlock(node->mounted->core_lock);
}

/* Whether the tree has blocks behind the end that it has for the file. */
static int blocks_behind(struct apfs_node *node, bool *are)
{
    struct apfs_extent x;
    const int error = apfs_node_extent(node, apfs_block_up(node->mounted, node->disk_size), &x);

    *are = error == 0 && x.paddr != 0;
    return error;
}

/* ---- Pages on their way out ---- */

/* Always after the pages are dirty: whoever sends them on their way forgets them here first. */
static void dirty_add(struct apfs_node *node, uint64_t start, uint64_t end)
{
    lck_mtx_lock(node->leaf);
    apfs_ranges_add(&node->dirty, trunc_page_64(start), round_page_64(end));
    lck_mtx_unlock(node->leaf);
    apfs_node_queue(node);
}

/* The pages of a file have to come once more, for no fault of their own. */
static void turned_away(struct apfs_node *node)
{
    atomic_fetch_add(&node->turned_away, 1);
    atomic_fetch_add(&node->mounted->turned_away, 1);
}

/*
 * Sends the pages of a range that are dirty. The pager gives them their blocks. Until it has seen
 * all of them they count as on their way, for nothing else tells of them to somebody who waits.
 */
static void push_range(struct apfs_node *node, uint64_t start, uint64_t end)
{
    lck_mtx_lock(node->leaf);
    apfs_write_begin(node);
    apfs_ranges_remove(&node->dirty, start, end);
    lck_mtx_unlock(node->leaf);
    (void)ubc_msync(node->vp, (off_t)start, (off_t)end, NULL, UBC_PUSHDIRTY);
    apfs_write_end(node, 0);
}

static void push_dirty(struct apfs_node *node)
{
    const uint64_t end = round_page_64(node->size);
    uint64_t start = 0;
    uint64_t to = 0;
    bool more = true;

    apfs_write_begin(node);
    if (atomic_exchange(&node->all_dirty, false) || ubc_is_mapped_writable(node->vp)) {
        push_range(node, 0, end);
        more = false;
    }
    for (uint64_t at = 0; more; at = to) {
        lck_mtx_lock(node->leaf);
        more = apfs_ranges_next(&node->dirty, at, &start, &to);
        lck_mtx_unlock(node->leaf);
        if (more)
            push_range(node, start, to);
    }
    apfs_write_end(node, 0);
}

/*
 * The same, until all that was dirty is on the disk or has failed. Pages that came before those in
 * front of them were turned away, and need another round, which gets further. So does one after
 * `mount -u` is done with the flags of the mount.
 */
static int push_wait(struct apfs_node *node)
{
    for (;;) {
        const unsigned before = atomic_load(&node->turned_away);
        int error;

        apfs_write_again(node);
        push_dirty(node);
        apfs_write_wait(node);
        error = atomic_load(&node->write_error);
        if (error != 0 || atomic_load(&node->turned_away) == before)
            return error;
        /* What turned them away ends by itself, so this does not give up: pages in front of
         * them have their blocks now, a hole is made, or `mount -u` is over soon. */
        if (vfs_isrdonly(node->mounted->mp))
            IOSleep(APFS_PUSH_SLEEP);
    }
}

/* The size on the disk is that of the file once all of it is there. A write that failed, or a hole
 * at the end that a mapping never filled, can leave it behind. */
static int size_settle(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;
    int error;
    int rc;

    if (node->disk_size >= node->size || atomic_load(&node->write_error) != 0)
        return 0;
    error = apfs_change_begin(m);
    if (error != 0)
        return error;
    do
        rc = apfs_volume_truncate(&m->volume, node->ino, node->size, 0);
    while (apfs_change_again(m, &rc));
    if (rc == APFS_ERR_OK) {
        lck_mtx_lock(node->leaf);
        node->disk_size = MAX(node->disk_size, node->size);
        node->extent.length = 0;
        lck_mtx_unlock(node->leaf);
        apfs_node_stale(node);
    }
    return apfs_change_end(m, rc);
}

/* With `data` held, so that neither the size changes nor a hole is being made. */
int apfs_file_push(struct apfs_node *node, bool wait)
{
    int error;

    if (node->size == 0 || apfs_node_compressed(node))
        return wait ? atomic_exchange(&node->write_error, 0) : 0;
    if (!wait) {
        push_dirty(node);
        return 0;
    }
    (void)push_wait(node);
    error = atomic_exchange(&node->write_error, 0);
    return error != 0 ? error : size_settle(node);
}

/*
 * One run of blocks for pages that are about to be written. With core_lock held and inside the
 * gate. The file grows on the disk with them, but never over blocks that hold anything.
 */
static int run_allocate(struct apfs_node *node, uint64_t at, uint64_t end, uint64_t size,
                        uint64_t *got, struct apfs_ranges *added)
{
    struct apfs_mounted *m = node->mounted;
    const uint64_t disk_end = apfs_block_up(m, node->disk_size);
    struct apfs_extent x;
    bool reserved;
    int fresh = 0;
    int rc;

    if (at > disk_end) {
        rc = apfs_node_extent_locked(node, disk_end, &x);
        if (rc != APFS_ERR_OK)
            return rc;
        if (x.paddr != 0 && x.offset + x.length > disk_end)
            return APFS_ERR_EXIST; /* those come first */
    }
    lck_mtx_lock(node->leaf);
    end = at + apfs_ranges_run(&node->reserved, at, end, &reserved);
    lck_mtx_unlock(node->leaf);
    rc = apfs_volume_allocate(&m->volume, node->ino, at, end - at, size, reserved, &x, &fresh);
    if (rc != APFS_ERR_OK)
        return rc;
    lck_mtx_lock(node->leaf);
    if (reserved && fresh)
        apfs_ranges_remove(&node->reserved, at, at + x.length);
    node->disk_size = MAX(node->disk_size, MIN(size, at + x.length));
    node->extent = x;
    node->stale |= fresh != 0;
    lck_mtx_unlock(node->leaf);
    if (reserved && !fresh)
        unreserve_locked(node, at, at + x.length); /* it had them after all */
    if (fresh)
        apfs_ranges_add(added, at, at + x.length);
    *got = x.length;
    return APFS_ERR_OK;
}

/*
 * The cluster layer turned the pages away because `mount -u` was setting the flags of the mount.
 * No commit may find the blocks they were for in the file, with whatever these held before. Inside
 * the gate, so that none can come first. Without room for that the pages follow in the next round.
 */
static void run_undo(struct apfs_node *node, const struct apfs_ranges *added)
{
    struct apfs_mounted *m = node->mounted;
    uint64_t from;
    uint64_t to;

    if (apfs_change_begin(m) != 0)
        return;
    for (uint64_t at = 0; apfs_ranges_next(added, at, &from, &to); at = to)
        (void)apfs_volume_punch(&m->volume, node->ino, from, to - from);
    lck_mtx_lock(node->leaf);
    node->extent.length = 0;
    node->stale = true;
    lck_mtx_unlock(node->leaf);
    (void)apfs_change_end(m, APFS_ERR_OK);
}

int apfs_vnop_pageout(struct vnop_pageout_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    const bool commit = (ap->a_flags & UPL_NOCOMMIT) == 0;
    const uint64_t start = (uint64_t)ap->a_f_offset;
    const uint64_t asked = start + ap->a_size;
    uint64_t at = start;
    uint64_t limit;
    uint64_t size;
    uint64_t end;
    bool wanted;
    bool past;
    bool held;
    struct apfs_ranges added;
    int error = 0;

    apfs_ranges_init(&added);
    if (ap->a_pl == NULL || ap->a_size == 0)
        return EINVAL;
    if (!vnode_isreg(ap->a_vp))
        return err_pageout(ap);
    if (apfs_node_compressed(node)) {
        /* It is expanded before anybody can change it, so the pages only look modified: the
         * kernel had them in a mapping of its own, as a ramdisk does. */
        if (commit)
            ubc_upl_commit_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)ap->a_size, UNPACKED);
        return 0;
    }
    lck_mtx_lock(node->leaf);
    size = node->size;
    end = MIN(asked, round_page_64(size));
    past = start >= size || node->gone;
    wanted = !past && m->writer != NULL;
    /* Its blocks are being given back. The pages wait until that is done. */
    held = wanted && node->hole_end > start && node->hole_start < end;
    if (wanted && !held)
        apfs_ranges_remove(&node->dirty, start, end);
    apfs_write_begin(node);
    lck_mtx_unlock(node->leaf);
    if (!wanted || held)
        end = start;
    limit = MIN(end, apfs_block_up(m, size));
    if (commit && end < asked)
        ubc_upl_abort_range(
            ap->a_pl, ap->a_pl_offset + (upl_offset_t)(end - start), (upl_size_t)(asked - end),
            UPL_ABORT_FREE_ON_EMPTY | (held || (!wanted && !past) ? 0 : UPL_ABORT_DUMP_PAGES));
    if (held) {
        dirty_add(node, start, asked);
        turned_away(node);
        error = EAGAIN;
    }
    else if (!wanted && !past) {
        error = EROFS;
    }

    while (at < end) {
        uint64_t upto = at;
        uint64_t whole;
        bool refused = false;
        int rc = APFS_ERR_OK;

        apfs_gate_enter(m);
        lck_mtx_lock(m->core_lock);
        if (m->writer == NULL || atomic_load(&m->stopped))
            rc = APFS_ERR_IO;
        else if (m->frozen || vfs_isrdonly(m->mp))
            rc = APFS_ERR_EXIST; /* the pages would be turned away, and the blocks stay as is */
        while (rc == APFS_ERR_OK && upto < limit) {
            uint64_t got = 0;

            rc = run_allocate(node, upto, limit, size, &got, &added);
            upto += got;
        }
        if (apfs_change_end(m, APFS_ERR_OK) != 0 || atomic_load(&m->stopped))
            rc = APFS_ERR_IO;
        whole = upto >= limit ? end : trunc_page_64(upto);
        if (whole > at) {
            /* Its errors come through apfs_vnop_strategy, or the first is this one. */
            const int failed =
                cluster_pageout(ap->a_vp, ap->a_pl, ap->a_pl_offset + (upl_offset_t)(at - start),
                                (off_t)at, (int)(whole - at), (off_t)size, ap->a_flags);

            refused = failed == EROFS;
            if (failed != 0)
                error = !refused ? failed : error == 0 ? EAGAIN : error;
        }
        if (rc != APFS_ERR_OK && upto > whole) {
            /* Blocks of a part of the page are the file's already, and a commit comes first. */
            const int failed = cluster_pageout(
                ap->a_vp, ap->a_pl, ap->a_pl_offset + (upl_offset_t)(whole - start), (off_t)whole,
                PAGE_SIZE, (off_t)upto, ap->a_flags | UPL_NOCOMMIT | UPL_IOSYNC);

            refused |= failed == EROFS;
            if (failed != 0)
                error = failed != EROFS ? failed : error == 0 ? EAGAIN : error;
        }
        if (refused) {
            run_undo(node, &added);
            dirty_add(node, at, end);
            turned_away(node);
        }
        apfs_ranges_remove(&added, 0, UINT64_MAX);
        apfs_gate_leave(m);
        at = whole;
        if (rc == APFS_ERR_AGAIN)
            rc = apfs_commit(m, false) == 0 ? APFS_ERR_OK : APFS_ERR_IO;
        if (rc != APFS_ERR_OK) {
            /* The pages stay dirty, and are tried again with the next sync. */
            if (commit)
                ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset + (upl_offset_t)(at - start),
                                    (upl_size_t)(end - at), UPL_ABORT_FREE_ON_EMPTY);
            dirty_add(node, at, end);
            if (rc == APFS_ERR_EXIST) {
                turned_away(node);
                error = error == 0 ? EAGAIN : error;
                break;
            }
            error = apfs_errno(rc);
            break;
        }
    }
    /* Nobody else saw a mapping being written to. */
    if (error == 0 && wanted && ubc_is_mapped_writable(ap->a_vp))
        apfs_node_modified(node);
    apfs_write_end(node, error == EAGAIN ? 0 : error);
    return error;
}

int apfs_vnop_pagein(struct vnop_pagein_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const off_t size = (off_t)node->size;
    const bool commit = (ap->a_flags & UPL_NOCOMMIT) == 0;
    vm_offset_t memory = 0;
    size_t length;
    int error;

    if (!apfs_node_compressed(node))
        return cluster_pagein(ap->a_vp, ap->a_pl, ap->a_pl_offset, ap->a_f_offset, (int)ap->a_size,
                              size, ap->a_flags);
    if (ap->a_f_offset < 0 || ap->a_f_offset >= size || (ap->a_f_offset & PAGE_MASK_64) ||
        (ap->a_size & PAGE_MASK) || (ap->a_pl_offset & PAGE_MASK)) {
        if (commit)
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)ap->a_size,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
        return EINVAL;
    }
    length = (size_t)MIN((off_t)ap->a_size, (off_t)round_page_64(size) - ap->a_f_offset);
    error = ubc_upl_map(ap->a_pl, &memory) == KERN_SUCCESS ? 0 : ENOMEM;
    if (error == 0) {
        error = unpack(node, (uint64_t)ap->a_f_offset, (uint8_t *)memory + ap->a_pl_offset, length);
        ubc_upl_unmap(ap->a_pl);
    }
    if (commit) {
        if (length < ap->a_size)
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset + (upl_offset_t)length,
                                (upl_size_t)(ap->a_size - length),
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
        if (error == 0)
            ubc_upl_commit_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)length, UNPACKED);
        else
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)length,
                                UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
    }
    return error;
}

/* What a mapping wrote to is found by looking at every page. */
int apfs_vnop_mnomap(struct vnop_mnomap_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);

    if (vnode_isreg(ap->a_vp) && ubc_is_mapped_writable(ap->a_vp) &&
        node->mounted->writer != NULL) {
        atomic_store(&node->all_dirty, true);
        apfs_node_modified(node);
    }
    return 0;
}

int apfs_vnop_mmap(struct vnop_mmap_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);

    if (vnode_isreg(ap->a_vp) && (ap->a_fflags & PROT_WRITE) && node->mounted->writer != NULL) {
        apfs_node_queue(node);
        apfs_work(node->mounted, APFS_WORK_MAPPED);
    }
    return 0;
}

/*
 * Where the disk has an offset. What the tree does not know of the file yet reads as a hole, and
 * so does a hole that is being made. The pager asks for blocks to write to, and has given the
 * file those before.
 */
int apfs_vnop_blockmap(struct vnop_blockmap_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const struct apfs_mounted *m = node->mounted;
    const uint64_t offset = (uint64_t)ap->a_foffset;
    uint64_t run = ap->a_size;
    struct apfs_extent extent;
    bool hole = false;
    int error;

    if (ap->a_bpn == NULL)
        return 0;
    if (!vnode_isreg(ap->a_vp) || apfs_node_compressed(node))
        return ENOTSUP;
    if (ap->a_foffset < 0)
        return EINVAL;
    if ((ap->a_flags & VNODE_WRITE) == 0) {
        uint64_t end;

        lck_mtx_lock(node->leaf);
        end = apfs_block_up(m, node->disk_size);
        if (offset >= end) {
            hole = true;
        }
        else {
            run = MIN(run, end - offset);
            if (offset >= node->hole_start && offset < node->hole_end) {
                hole = true;
                run = MIN(run, node->hole_end - offset);
            }
            else if (offset < node->hole_start && node->hole_end != 0) {
                run = MIN(run, node->hole_start - offset);
            }
        }
        lck_mtx_unlock(node->leaf);
    }
    if (hole) {
        *ap->a_bpn = -1;
    }
    else {
        uint64_t into;

        error = apfs_node_extent(node, offset, &extent);
        if (error != 0)
            return error;
        into = offset - extent.offset;
        run = MIN(run, extent.length - into);
        *ap->a_bpn = extent.paddr == 0
                         ? -1
                         : (daddr64_t)((extent.paddr * m->block_size + into) / m->device_block);
    }
    if (ap->a_run != NULL)
        *ap->a_run = (size_t)run;
    if (ap->a_poff != NULL)
        *(int *)ap->a_poff = 0;
    return 0;
}

int apfs_vnop_blktooff(struct vnop_blktooff_args *ap)
{
    *ap->a_offset = (off_t)ap->a_lblkno * apfs_node_of(ap->a_vp)->mounted->block_size;
    return 0;
}

int apfs_vnop_offtoblk(struct vnop_offtoblk_args *ap)
{
    *ap->a_lblkno = (daddr64_t)(ap->a_offset / apfs_node_of(ap->a_vp)->mounted->block_size);
    return 0;
}

/*
 * The end of a transfer to the disk. It stands before the one that the cluster layer waits for or
 * has set, which is all there is to remember. The page lets go of the vnode in there, but not
 * while the file still counts this one.
 */
static void transfer_done(buf_t bp, void *next)
{
    struct apfs_node *node = apfs_node_of(buf_vnode(bp));
    /* A transfer that ends early is one that failed, as the cluster layer sees it too. */
    const int error = buf_error(bp) != 0 ? buf_error(bp) : buf_resid(bp) != 0 ? EIO : 0;

    if (next != NULL)
        ((void (*)(buf_t, void *))next)(bp, NULL);
    apfs_transfer_end(node, error);
}

int apfs_vnop_strategy(struct vnop_strategy_args *ap)
{
    struct apfs_node *node = apfs_node_of(buf_vnode(ap->a_bp));

    if ((buf_flags(ap->a_bp) & B_READ) == 0) {
        void (*next)(buf_t, void *) = NULL;
        void *argument = NULL;

        apfs_transfer_begin(node);
        buf_setfilter(ap->a_bp, transfer_done, NULL, &next, &argument);
        /* No caller of cluster_pageout here gives it a callback, so there is no argument. */
        assert(argument == NULL);
        buf_setfilter(ap->a_bp, transfer_done, (void *)next, NULL, NULL);
    }
    return buf_strategy(node->mounted->device, ap);
}

/* ---- Reading and writing ---- */

int apfs_vnop_open(struct vnop_open_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    const bool writes = (ap->a_mode & FWRITE) != 0;
    int error = 0;

    if (node->data == NULL)
        return 0;
    if (writes && atomic_load(&node->mounted->closing))
        return EROFS;
    /* Until the end of the file's removal, if one is under way. */
    lck_rw_lock_shared(node->data);
    if (node->gone)
        error = EREDRIVEOPEN; /* its name may have another file by now: the VFS looks again */
    else
        atomic_store(&node->opened, true);
    lck_rw_unlock_shared(node->data);
    if (error == 0 && writes && apfs_node_compressed(node)) {
        lck_rw_lock_exclusive(node->data);
        error = apfs_file_expand(node);
        lck_rw_unlock_exclusive(node->data);
    }
    return error;
}

int apfs_vnop_read(struct vnop_read_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    uio_t uio = ap->a_uio;
    int error = 0;

    if (!vnode_isreg(ap->a_vp))
        return vnode_isdir(ap->a_vp) ? EISDIR : EPERM;
    if (uio_offset(uio) < 0)
        return EINVAL;
    if (uio_resid(uio) == 0)
        return 0;
    lck_rw_lock_shared(node->data);
    if ((uint64_t)uio_offset(uio) < node->size) {
        error = apfs_node_compressed(node)
                    ? read_compressed(ap->a_vp, uio)
                    : cluster_read(ap->a_vp, uio, (off_t)node->size, ap->a_ioflag);
    }
    lck_rw_unlock_shared(node->data);
    if (!vfs_ctx_skipatime(ap->a_context))
        apfs_node_accessed(node);
    return error;
}

/*
 * Memory between the pages of a mapped file and the caller. The caller's memory may be those very
 * pages, and a fault on them would wait for the one who holds them, who is the same thread.
 */
struct bounce {
    uint8_t *memory;
    uio_t uio;
};

static int bounce_new(struct bounce *b)
{
    b->memory = IOMallocZeroData(APFS_SPAN);
    b->uio = uio_create(1, 0, UIO_SYSSPACE, UIO_WRITE);
    return b->memory == NULL || b->uio == NULL ? ENOMEM : 0;
}

static void bounce_free(struct bounce *b)
{
    if (b->uio != NULL)
        uio_free(b->uio);
    if (b->memory != NULL)
        IOFreeData(b->memory, APFS_SPAN);
}

/* Gives a page that a write covers in part the rest of its contents. */
static int page_fill(struct apfs_node *node, upl_t upl, upl_offset_t at, uint64_t offset)
{
    if (offset >= node->disk_size) {
        /* What the file has there is in the cache, or it is a hole. */
        cluster_zero(upl, at, PAGE_SIZE, NULL);
        return 0;
    }
    return cluster_pagein(node->vp, upl, at, (off_t)offset, PAGE_SIZE, (off_t)node->disk_size,
                          UPL_NOCOMMIT | UPL_IOSYNC);
}

/*
 * Zeros a part of one page, in the cache and so on the disk. A page that is a hole stays one. With
 * `data` held exclusive.
 */
static int page_zero(struct apfs_node *node, uint64_t from, uint64_t to)
{
    struct apfs_mounted *m = node->mounted;
    const uint64_t page = trunc_page_64(from);
    const uint64_t end = MIN(page + PAGE_SIZE, apfs_block_up(m, node->size));
    upl_page_info_t *pages = NULL;
    bool has = false;
    upl_t upl = NULL;
    uint64_t run;
    int error = 0;

    if (from >= to)
        return 0;
    lck_mtx_lock(m->core_lock);
    for (uint64_t at = page; at < end && !has && error == 0; at += run)
        error = apfs_errno(run_covered(node, at, end, &run, &has));
    lck_mtx_unlock(m->core_lock);
    if (error != 0)
        return error;
    if (ubc_create_upl(node->vp, (off_t)page, PAGE_SIZE, &upl, &pages,
                       UPL_SET_LITE | UPL_WILL_MODIFY) != KERN_SUCCESS)
        return ENOMEM;
    if (!upl_valid_page(pages, 0) && has)
        error = page_fill(node, upl, 0, page);
    if (error == 0 && (has || upl_valid_page(pages, 0)))
        cluster_zero(upl, (upl_offset_t)(from - page), (int)(to - from), NULL);
    if (error != 0 || !has) {
        ubc_upl_abort_range(upl, 0, PAGE_SIZE, UPL_ABORT_FREE_ON_EMPTY);
        return error;
    }
    ubc_upl_commit_range(upl, 0, PAGE_SIZE, UPL_COMMIT_SET_DIRTY | UPL_COMMIT_FREE_ON_EMPTY);
    dirty_add(node, page, page + PAGE_SIZE);
    return 0;
}

/*
 * What a file has behind its end can be anything, and becomes a part of it when it grows to an
 * offset. On the disk that part is clean before the size there can pass it: a write brings the
 * page along with the size, but `alone` the size goes first.
 */
static int tail_clear(struct apfs_node *node, uint64_t to, bool alone)
{
    const uint64_t end = node->size;
    const uint64_t page_end = round_page_64(end);
    int error;

    if (page_end == end)
        return 0;
    error = page_zero(node, end, page_end);
    if (error == 0 && (alone || to > page_end)) {
        push_range(node, page_end - PAGE_SIZE, page_end);
        apfs_write_wait(node);
        error = atomic_load(&node->write_error); /* the next fsync tells of it as well */
    }
    return error;
}

/*
 * Writes a span, or a part of it when the caller's memory ends early. It has its blocks or the
 * promise of them, and the size grows with what was written.
 */
static int write_some(struct apfs_node *node, uio_t uio, uint32_t length)
{
    const uint64_t offset = (uint64_t)uio_offset(uio);
    const uint64_t first = trunc_page_64(offset);
    const uint32_t bytes = (uint32_t)(round_page_64(offset + length) - first);
    const uint32_t last = bytes / PAGE_SIZE - 1;
    const uint32_t from = (uint32_t)(offset - first);
    upl_page_info_t *pages = NULL;
    vnode_t vp = node->vp;
    upl_t upl = NULL;
    uint32_t done;
    int left = (int)length;
    int error = 0;

    /* Pages that are all in the cache take the least. */
    if (offset + length <= node->size) {
        error = cluster_copy_ubc_data(vp, uio, &left, 1);
        if (left != (int)length)
            dirty_add(node, offset, (uint64_t)uio_offset(uio));
        if (error != 0 || left != (int)length)
            return error;
    }

    if (ubc_create_upl(vp, (off_t)first, (int)bytes, &upl, &pages,
                       UPL_SET_LITE | UPL_WILL_MODIFY) != KERN_SUCCESS)
        return ENOMEM;
    /* The first page and the last keep what the write leaves of them. */
    if (from != 0 && !upl_valid_page(pages, 0))
        error = page_fill(node, upl, 0, first);
    if (error == 0 && ((from + length) & PAGE_MASK) != 0 && (last > 0 || from == 0) &&
        !upl_valid_page(pages, last))
        error = page_fill(node, upl, last * PAGE_SIZE, first + (uint64_t)last * PAGE_SIZE);
    if (error != 0) {
        ubc_upl_abort_range(upl, 0, bytes, UPL_ABORT_FREE_ON_EMPTY);
        return error;
    }

    error = cluster_copy_upl_data(uio, upl, (int)from, &left);
    done = (uint32_t)((uint64_t)uio_offset(uio) - offset);
    if (error != 0) {
        /* A page may have been reached in part, and holds anything after that. */
        const uint32_t reached = from + done;
        const uint32_t whole = (uint32_t)round_page_32(reached);
        const uint32_t page = trunc_page_32(reached) / PAGE_SIZE;
        const bool filled =
            (page == 0 && from != 0) || (page == last && ((from + length) & PAGE_MASK) != 0);

        if (done != 0 && whole != reached && !filled && !upl_valid_page(pages, page)) {
            /* The rest of it is what the file had there. */
            uint8_t *kept = IOMallocZeroData(PAGE_SIZE);
            const uint32_t part = reached - page * PAGE_SIZE;
            vm_offset_t memory = 0;
            int failed = kept == NULL ? ENOMEM : 0;

            if (failed == 0 &&
                ubc_upl_map_range(upl, page * PAGE_SIZE, PAGE_SIZE, VM_PROT_READ | VM_PROT_WRITE,
                                  &memory) != KERN_SUCCESS)
                failed = ENOMEM;
            if (failed == 0) {
                memcpy(kept, (const void *)memory, part);
                failed = page_fill(node, upl, page * PAGE_SIZE, first + (uint64_t)page * PAGE_SIZE);
                if (failed == 0)
                    memcpy((void *)memory, kept, part);
                ubc_upl_unmap_range(upl, page * PAGE_SIZE, PAGE_SIZE);
            }
            if (kept != NULL)
                IOFreeData(kept, PAGE_SIZE);
            if (failed != 0) {
                /* Then it was not written, nor was anything after it. */
                const uint32_t lost = MIN(part, done);

                uio_setoffset(uio, uio_offset(uio) - (off_t)lost);
                uio_setresid(uio, uio_resid(uio) + (user_ssize_t)lost);
                done -= lost;
            }
        }
        {
            const uint32_t at = done == 0 ? 0 : (uint32_t)round_page_32(from + done);

            /* Those that were not reached are as they were. */
            if (at < bytes)
                ubc_upl_abort_range(upl, at, bytes - at, UPL_ABORT_FREE_ON_EMPTY);
        }
        if (done == 0)
            return error;
    }
    /* The pager drops what is past the size, so the size grows while the pages are still held. */
    if (offset + done > node->size) {
        lck_mtx_lock(node->leaf);
        node->size = offset + done;
        lck_mtx_unlock(node->leaf);
        ubc_setsize(vp, (off_t)(offset + done));
    }
    ubc_upl_commit_range(upl, 0, (upl_size_t)round_page_32(from + done),
                         UPL_COMMIT_SET_DIRTY | UPL_COMMIT_FREE_ON_EMPTY);
    dirty_add(node, offset, offset + done);
    return error;
}

/* Gets a file ready for a write past what it has: `data` is held exclusive. */
static int write_prepare(struct apfs_node *node, uint64_t start, uint64_t end,
                         struct apfs_ranges *added)
{
    struct apfs_mounted *m = node->mounted;
    const uint64_t size = MAX(end, node->size);
    const uint64_t block_end = apfs_block_up(m, size);
    uint64_t from = trunc_page_64(start);
    bool behind;
    int error;

    if (start > node->size) {
        error = blocks_behind(node, &behind);
        /* Those would become a part of the file without anybody having written them. */
        if (error == 0)
            error = behind ? apfs_file_set_size(node, start) : tail_clear(node, start, false);
        if (error != 0)
            return error;
    }
    /* The page that holds the old end is written whole if it still has to be, and has more blocks
     * in it now. Nobody would come for the blocks if it did not. */
    if (size > node->size && (node->size & PAGE_MASK_64) != 0 &&
        apfs_block_up(m, node->size) < round_page_64(node->size)) {
        const uint64_t page = trunc_page_64(node->size);
        bool waits;

        lck_mtx_lock(node->leaf);
        (void)apfs_ranges_run(&node->dirty, page, page + PAGE_SIZE, &waits);
        lck_mtx_unlock(node->leaf);
        if (page < from && waits) {
            error = reserve(node, page, MIN(page + PAGE_SIZE, block_end), added);
            if (error != 0)
                return error;
        }
    }
    return reserve(node, from, MIN(round_page_64(end), block_end), added);
}

/* Gives back all that is in `added`, and empties it. */
static void write_unpromise(struct apfs_node *node, struct apfs_ranges *added)
{
    uint64_t from;
    uint64_t to;

    for (uint64_t at = 0; apfs_ranges_next(added, at, &from, &to); at = to)
        apfs_file_unreserve(node, from, to);
    apfs_ranges_remove(added, 0, UINT64_MAX);
}

/* Sends whole spans that a sequential writer is done with, and all when there are many pieces. */
static void write_behind(struct apfs_node *node, uint64_t before, uint64_t now)
{
    const uint64_t from = before / APFS_SPAN * APFS_SPAN;
    const uint64_t to = now / APFS_SPAN * APFS_SPAN;
    uint32_t pieces;

    if (to > from)
        push_range(node, from, to);
    lck_mtx_lock(node->leaf);
    pieces = node->dirty.count;
    lck_mtx_unlock(node->leaf);
    if (pieces > DIRTY_PIECES)
        (void)apfs_file_push(node, false);
}

int apfs_vnop_write(struct vnop_write_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    struct bounce b = {NULL, NULL};
    struct apfs_ranges added;
    uio_t uio = ap->a_uio;
    vnode_t vp = ap->a_vp;
    const user_ssize_t asked = uio_resid(uio);
    struct apfs_file_info info;
    bool exclusive;
    bool written;
    uint64_t before;
    uint64_t start;
    uint64_t end;
    int error = 0;

    if (!vnode_isreg(vp))
        return vnode_isdir(vp) ? EISDIR : EPERM;
    if (asked < 0 || uio_offset(uio) < 0)
        return EINVAL;
    if (asked == 0)
        return 0;
    if (m->writer == NULL || atomic_load(&m->stopped))
        return EROFS;
    apfs_ranges_init(&added);

    /* Most writes that are not at the end go where the file has blocks, side by side. */
    exclusive = (ap->a_ioflag & IO_APPEND) != 0;
    if (!exclusive) {
        lck_rw_lock_shared(node->data);
        start = (uint64_t)uio_offset(uio);
        end = start + (uint64_t)asked;
        if (end > node->size || apfs_node_compressed(node) ||
            !all_covered(node, trunc_page_64(start),
                         MIN(round_page_64(end), apfs_block_up(m, node->size)))) {
            lck_rw_unlock_shared(node->data);
            exclusive = true;
        }
    }
    if (exclusive)
        lck_rw_lock_exclusive(node->data);
    before = node->size;
    if (ap->a_ioflag & IO_APPEND)
        uio_setoffset(uio, (off_t)before);
    start = (uint64_t)uio_offset(uio);
    apfs_node_info(node, &info);
    if ((info.bsd_flags & (UF_APPEND | SF_APPEND)) && start != before)
        error = EPERM;
    else if (start >= APFS_MAX_FILE || (uint64_t)asked > APFS_MAX_FILE - start)
        error = EFBIG;
    else if (node->gone)
        error = EIO;
    end = start + (uint64_t)asked;
    if (error == 0 && exclusive)
        error = apfs_file_expand(node);
    if (error == 0 && exclusive) {
        error = write_prepare(node, start, end, &added);
        if (error != 0) {
            write_unpromise(node, &added);
            if (node->size > before)
                (void)apfs_file_set_size(node, before);
        }
    }
    if (error != 0) {
        if (exclusive)
            lck_rw_unlock_exclusive(node->data);
        else
            lck_rw_unlock_shared(node->data);
        return error;
    }

    while (error == 0 && uio_resid(uio) > 0) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const uint32_t length =
            (uint32_t)MIN((uint64_t)uio_resid(uio), APFS_SPAN - offset % APFS_SPAN);

        if (b.memory == NULL && !ubc_is_mapped(vp, NULL)) {
            error = write_some(node, uio, length);
        }
        else {
            if (b.memory == NULL)
                error = bounce_new(&b);
            if (error == 0)
                error = uiomove((char *)b.memory, (int)length, uio);
            if (error == 0) {
                uio_reset(b.uio, (off_t)offset, UIO_SYSSPACE, UIO_WRITE);
                uio_addiov(b.uio, CAST_USER_ADDR_T(b.memory), length);
                while (error == 0 && uio_resid(b.uio) > 0)
                    error = write_some(node, b.uio, (uint32_t)uio_resid(b.uio));
            }
            if (error != 0) {
                /* The caller hears how much arrived, not how much was fetched. */
                const off_t reached = b.uio != NULL && uio_offset(b.uio) > (off_t)offset
                                          ? uio_offset(b.uio)
                                          : (off_t)offset;

                uio_setresid(uio, asked - (user_ssize_t)(reached - (off_t)start));
                uio_setoffset(uio, reached);
            }
        }
        write_behind(node, offset, (uint64_t)uio_offset(uio));
    }

    if (error != 0 && added.count != 0) {
        /* What was promised and never written. The page of the old end was, if the file grew. */
        if ((uint64_t)uio_offset(uio) > start)
            apfs_ranges_remove(&added, trunc_page_64(start), round_page_64(uio_offset(uio)));
        if (node->size > before)
            apfs_ranges_remove(&added, trunc_page_64(before), round_page_64(before));
        write_unpromise(node, &added);
    }
    /* The caller of a write that is all or nothing hears of nothing, but what it reached inside the
     * file is different now. */
    written = uio_resid(uio) != asked;
    if (error != 0 && (ap->a_ioflag & IO_UNIT)) {
        if (node->size > before)
            (void)apfs_file_set_size(node, before);
        uio_setoffset(uio, (off_t)start);
        uio_setresid(uio, asked);
    }
    apfs_ranges_remove(&added, 0, UINT64_MAX);
    if (written) {
        apfs_node_modified(node);
        /* A program that somebody else has written to does not run as its owner any more. */
        if ((info.mode & (S_ISUID | S_ISGID)) != 0 && !vfs_context_issuser(ap->a_context)) {
            const struct apfs_file_change change = {
                .set = APFS_SET_MODE,
                .mode = info.mode & ALLPERMS & ~(S_ISUID | S_ISGID),
            };

            apfs_node_pend(node, &change);
        }
    }
    if (error == 0 && ((ap->a_ioflag & (IO_NOCACHE | IO_SYNC)) != 0 || vnode_isnocache(vp))) {
        /* No page stays that the caller does not want kept, and one who waits for the disk does. */
        if ((ap->a_ioflag & IO_NOCACHE) || vnode_isnocache(vp))
            (void)ubc_msync(vp, (off_t)start, uio_offset(uio), NULL,
                            UBC_PUSHDIRTY | UBC_INVALIDATE | UBC_SYNC);
        if (ap->a_ioflag & IO_SYNC)
            error = apfs_file_push(node, true);
    }
    if (exclusive)
        lck_rw_unlock_exclusive(node->data);
    else
        lck_rw_unlock_shared(node->data);
    bounce_free(&b);
    return error;
}

/* ---- Sizes, holes, and blocks beforehand ---- */

/* The tree's side of a new size. */
static int tree_truncate(struct apfs_node *node, uint64_t size)
{
    struct apfs_mounted *m = node->mounted;
    int error = apfs_change_begin(m);
    int rc;

    if (error != 0)
        return error;
    do
        rc = apfs_volume_truncate(&m->volume, node->ino, size, apfs_now());
    while (apfs_change_again(m, &rc));
    lck_mtx_lock(node->leaf);
    node->extent.length = 0;
    if (rc == APFS_ERR_OK)
        node->disk_size = size;
    lck_mtx_unlock(node->leaf);
    apfs_node_stale(node);
    return apfs_change_end(m, rc);
}

int apfs_file_set_size(struct apfs_node *node, uint64_t size)
{
    bool behind;
    int error;

    if (size > APFS_MAX_FILE)
        return EFBIG;
    error = apfs_file_expand(node);
    if (error != 0)
        return error;
    if (size == node->size) {
        apfs_node_modified(node);
        return 0;
    }
    /* Blocks behind the end go with a new size, and the pages in the cache may count on them. */
    error = blocks_behind(node, &behind);
    if (error == 0 && behind)
        error = apfs_file_push(node, true);
    if (error != 0)
        return error;
    if (size > node->size) {
        error = tail_clear(node, size, true);
        /* Pages of the file that wait to be written keep the promise of their blocks. */
        if (error == 0)
            error = tree_truncate(node, size);
        if (error != 0)
            return error;
        lck_mtx_lock(node->leaf);
        node->size = size;
        lck_mtx_unlock(node->leaf);
        ubc_setsize(node->vp, (off_t)size);
        return 0;
    }
    /*
     * The size comes first: the pager writes nothing past it. Then the cache lets go of its pages,
     * and waits for those that are on their way. The blocks go last.
     */
    lck_mtx_lock(node->leaf);
    node->size = size;
    apfs_ranges_remove(&node->dirty, round_page_64(size), UINT64_MAX);
    lck_mtx_unlock(node->leaf);
    ubc_setsize(node->vp, (off_t)size);
    apfs_file_unreserve(node, apfs_block_up(node->mounted, size), UINT64_MAX);
    apfs_node_modified(node);
    return node->disk_size > size ? tree_truncate(node, size) : 0;
}

void apfs_file_discard(struct apfs_node *node)
{
    const bool there = !node->gone;
    int error;

    lck_mtx_lock(node->leaf);
    node->gone = true;
    node->size = 0;
    memset(&node->pending, 0, sizeof(node->pending));
    apfs_ranges_remove(&node->dirty, 0, UINT64_MAX);
    lck_mtx_unlock(node->leaf);
    ubc_setsize(node->vp, 0);
    apfs_write_wait(node);
    apfs_file_unreserve(node, 0, UINT64_MAX);
    if (!there)
        return;
    /* Otherwise the next mount does it. */
    error = apfs_reap(node->mounted, node->ino);
    if (error != 0 && error != ENOENT && error != EROFS)
        printf("apfs: inode %llu stays until the next mount (%d)\n", node->ino, error);
}

/* F_PREALLOCATE: more blocks behind what the file has, without a change of its size. */
int apfs_vnop_allocate(struct vnop_allocate_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    struct apfs_mounted *m = node->mounted;
    uint64_t length;
    int error;
    int rc;

    *ap->a_bytesallocated = 0;
    if (!vnode_isreg(ap->a_vp))
        return EISDIR;
    if (ap->a_length < 0 || ap->a_offset != 0 || (ap->a_flags & ALLOCATEFROMPEOF) == 0)
        return EINVAL;
    if (ap->a_length == 0)
        return 0;
    if ((uint64_t)ap->a_length > APFS_MAX_FILE)
        return ENOSPC;
    length = apfs_block_up(m, (uint64_t)ap->a_length);
    lck_rw_lock_exclusive(node->data);
    error = apfs_file_expand(node);
    /* So that what comes is behind all that the file has. */
    if (error == 0)
        error = apfs_file_push(node, true);
    if (error == 0)
        error = apfs_change_begin(m);
    if (error == 0) {
        do
            rc = apfs_volume_preallocate(&m->volume, node->ino, length,
                                         (ap->a_flags & ALLOCATEPERSIST) != 0);
        while (apfs_change_again(m, &rc));
        lck_mtx_lock(node->leaf);
        node->extent.length = 0;
        lck_mtx_unlock(node->leaf);
        /* No page counts on a promise any more, and none may stand beside blocks. */
        unreserve_locked(node, 0, UINT64_MAX);
        apfs_node_stale(node);
        error = apfs_change_end(m, rc);
        if (error == 0)
            *ap->a_bytesallocated = (off_t)length;
    }
    lck_rw_unlock_exclusive(node->data);
    return error;
}

static int punch(struct apfs_node *node, const struct fpunchhole *hole)
{
    struct apfs_mounted *m = node->mounted;
    uint64_t start = (uint64_t)hole->fp_offset;
    uint64_t end;
    uint64_t inner_start;
    uint64_t inner_end;
    int error;
    int rc;

    if (hole->fp_flags != 0)
        return EPERM;
    if (hole->reserved != 0 || hole->fp_offset < 0 || hole->fp_length < 0 ||
        ((uint64_t)hole->fp_offset | (uint64_t)hole->fp_length) % m->block_size != 0)
        return EINVAL;
    lck_rw_lock_exclusive(node->data);
    error = apfs_file_expand(node);
    end = MIN(apfs_block_up(m, node->size), start + (uint64_t)hole->fp_length);
    if (error == 0 && start < end)
        error = apfs_file_push(node, true);
    if (error != 0 || start >= end) {
        lck_rw_unlock_exclusive(node->data);
        return error;
    }
    /* The cache lets go of whole pages only. Of others a part is cleared, and keeps its blocks. */
    inner_start = round_page_64(start);
    inner_end = end == apfs_block_up(m, node->size) ? round_page_64(end) : trunc_page_64(end);
    if (inner_start != start)
        error = page_zero(node, start, MIN(end, inner_start));
    if (error == 0 && inner_end < end && inner_end >= inner_start)
        error = page_zero(node, inner_end, end);
    if (error == 0 && inner_start < inner_end) {
        /* From here on it is a hole for whoever brings a page in, and nothing is written there. */
        lck_mtx_lock(node->leaf);
        node->hole_start = inner_start;
        node->hole_end = inner_end;
        apfs_ranges_remove(&node->dirty, inner_start, inner_end);
        lck_mtx_unlock(node->leaf);
        (void)ubc_msync(node->vp, (off_t)inner_start, (off_t)inner_end, NULL, UBC_INVALIDATE);
        apfs_write_wait(node);
        apfs_file_unreserve(node, inner_start, inner_end);
        error = apfs_change_begin(m);
        if (error == 0) {
            do
                rc = apfs_volume_punch(&m->volume, node->ino, inner_start,
                                       MIN(inner_end, end) - inner_start);
            while (apfs_change_again(m, &rc));
            apfs_node_stale(node);
            error = apfs_change_end(m, rc);
        }
        lck_mtx_lock(node->leaf);
        node->extent.length = 0;
        node->hole_start = 0;
        node->hole_end = 0;
        lck_mtx_unlock(node->leaf);
    }
    if (error == 0)
        apfs_node_modified(node);
    lck_rw_unlock_exclusive(node->data);
    return error;
}

/* The next hole, or the next data, at or after an offset. A file ends in a hole. */
static int seek_run(struct apfs_node *node, off_t *offset, bool hole)
{
    uint64_t at = (uint64_t)*offset;
    int error = 0;

    lck_rw_lock_shared(node->data);
    if (*offset < 0 || at >= node->size) {
        error = ENXIO;
    }
    else if (apfs_node_compressed(node)) {
        if (hole)
            *offset = (off_t)node->size;
    }
    else {
        /* What is only in memory gets its blocks, and then the tree tells everything. */
        if (node->mounted->writer != NULL)
            error = push_wait(node);
        while (error == 0 && at < node->size) {
            struct apfs_extent extent;

            error = apfs_node_extent(node, at, &extent);
            if (error == 0 && (extent.paddr == 0) == hole)
                break;
            if (error == 0)
                at = extent.offset + extent.length;
        }
        if (error == 0 && at >= node->size && !hole)
            error = ENXIO;
        if (error == 0)
            *offset = (off_t)MIN(at, node->size);
    }
    lck_rw_unlock_shared(node->data);
    return error;
}

/* ---- Getting it to the disk ---- */

int apfs_vnop_fsync(struct vnop_fsync_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    int error;

    if (!vnode_isreg(ap->a_vp) || node->mounted->writer == NULL)
        return 0;
    lck_rw_lock_shared(node->data);
    error = apfs_file_push(node, ap->a_waitfor == MNT_WAIT);
    lck_rw_unlock_shared(node->data);
    /* What was written before that may be in blocks that no checkpoint knows of. */
    if (error == 0 && atomic_load(&node->mounted->stopped))
        error = EIO;
    /* The VFS asks too before it takes a vnode away, and does not hand the answer on. */
    if (error != 0 && vnode_isrecycled(ap->a_vp))
        atomic_store(&node->write_error, error);
    return error;
}

static int sync_fully(struct apfs_node *node)
{
    int error = 0;
    int settled;

    if (node->mounted->writer == NULL)
        return 0;
    if (node->data != NULL) {
        lck_rw_lock_shared(node->data);
        error = apfs_file_push(node, true);
        lck_rw_unlock_shared(node->data);
    }
    settled = apfs_node_settle(node);
    if (error == 0)
        error = settled;
    settled = apfs_commit(node->mounted, true);
    return error == 0 ? settled : error;
}

int apfs_vnop_ioctl(struct vnop_ioctl_args *ap)
{
    struct apfs_node *node = apfs_node_of(ap->a_vp);
    unsigned round = 0;
    int error;

    switch (ap->a_command) {
    case FSIOC_FIOSEEKHOLE:
    case FSIOC_FIOSEEKDATA:
        if (!vnode_isreg(ap->a_vp))
            return ENOTTY;
        return seek_run(node, (off_t *)(void *)ap->a_data, ap->a_command == FSIOC_FIOSEEKHOLE);
    case F_PUNCHHOLE:
        if (!vnode_isreg(ap->a_vp))
            return EINVAL;
        if (node->mounted->writer == NULL)
            return EROFS;
        do
            error = punch(node, (const struct fpunchhole *)(const void *)ap->a_data);
        while (apfs_room_make(node->mounted, error, &round));
        return error;
    case F_FULLFSYNC:
        /* The end of fsync_volume_np(3), and the only part whose error the VFS hands on. */
        if (node->ino == APFS_ROOT_INODE)
            return apfs_sync_volume(node->mounted);
        return sync_fully(node);
    case F_BARRIERFSYNC:
        return sync_fully(node);
    case APFSIOC_NEXT_LINK:
        if (!vfs_context_issuser(ap->a_context))
            return EACCES;
        return apfs_next_link(node->mounted, (uint64_t *)(void *)ap->a_data);
    case SPOTLIGHT_IOC_GET_MOUNT_TIME:
        *(uint32_t *)(void *)ap->a_data = node->mounted->mount_time;
        return 0;
    case FSIOC_KERNEL_ROOTAUTH:
        /* No volume with a seal is mounted yet, so none can be vouched for. Whether the system
         * starts from it all the same is for the boot policy to say. */
        return csr_check(CSR_ALLOW_UNAUTHENTICATED_ROOT) == 0 ? 0 : ENOTSUP;
    default:
        return ENOTTY;
    }
}
