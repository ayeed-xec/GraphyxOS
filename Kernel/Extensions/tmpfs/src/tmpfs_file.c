/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The contents of a file: read(2), write(2), the pager, and its size. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/fsctl.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/systm.h>
#include <sys/uio.h>

#include <IOKit/IOLib.h>

#include "tmpfs_vfs.h"

static const uint8_t zeros[4096];

/* ---- Pages ---- */

/*
 * Gives pages of a UPL that nobody else can see yet their contents: those of the store, or zeros.
 * The range is of whole pages, and of none that is valid. A page that the store has in memory is
 * copied from where it is to where it goes; only for one that is not is anything mapped.
 */
static int pages_fill(struct tmpfs_node *node, upl_t upl, upl_page_info_t *pages, upl_offset_t at,
                      uint64_t offset, uint32_t length)
{
    vm_offset_t address = 0;
    uint32_t done = 0;
    int error;

    lck_mtx_lock(node->leaf);
    for (; done < length; done += PAGE_SIZE) {
        size_t where = 0;
        void *backing = tmpfs_store_page(&node->store, offset + done, &where);

        /* A hole stays one: a page gets to the store from the page cache, and this is where it is.
         */
        if (backing == NULL)
            cluster_zero(upl, at + done, PAGE_SIZE, NULL);
        else if (!tmpfs_backing_page_out(backing, where,
                                         UPL_PHYS_PAGE(pages, (at + done) / PAGE_SIZE)))
            break;
    }
    lck_mtx_unlock(node->leaf);
    if (done == length)
        return 0;
    at += done;
    offset += done;
    length -= done;
    if (ubc_upl_map_range(upl, at, length, VM_PROT_READ | VM_PROT_WRITE, &address) != KERN_SUCCESS)
        return ENOMEM;
    lck_mtx_lock(node->leaf);
    error = tmpfs_store_read(&node->store, offset, (void *)address, length);
    lck_mtx_unlock(node->leaf);
    if (ubc_upl_unmap_range(upl, at, length) != KERN_SUCCESS && error == 0)
        error = EIO;
    return error;
}

/* The length of the run of pages from this one that are all valid, or all not. */
static uint32_t pages_run(upl_page_info_t *pages, uint32_t from, uint32_t count, bool *valid)
{
    uint32_t n = 1;

    *valid = upl_valid_page(pages, from);
    while (from + n < count && (bool)upl_valid_page(pages, from + n) == *valid)
        n++;
    return n;
}

/*
 * Zeros what a page of the cache has after the end of the file: a mapping may write there. The
 * store never has anything but zeros in that place.
 */
static int tail_zero(vnode_t vp, uint64_t end)
{
    const uint32_t within = (uint32_t)(end & PAGE_MASK_64);
    upl_page_info_t *pages = NULL;
    upl_t upl = NULL;

    if (within == 0)
        return 0;
    if (ubc_create_upl(vp, (off_t)(end - within), PAGE_SIZE, &upl, &pages,
                       UPL_SET_LITE | UPL_WILL_MODIFY) != KERN_SUCCESS)
        return EIO;
    if (upl_valid_page(pages, 0))
        cluster_zero(upl, within, (int)(PAGE_SIZE - within), NULL);
    ubc_upl_abort_range(upl, 0, PAGE_SIZE, UPL_ABORT_FREE_ON_EMPTY);
    return 0;
}

static void size_record(struct tmpfs_node *node, uint64_t size)
{
    lck_mtx_lock(node->leaf);
    node->size = size;
    lck_mtx_unlock(node->leaf);
}

int tmpfs_file_set_size(struct tmpfs_node *node, vnode_t vp, uint64_t size)
{
    int error;

    if (size > TMPFS_MAX_FILE)
        return EFBIG;
    if (size > node->size) {
        error = tail_zero(vp, node->size);
        if (error != 0)
            return error;
        size_record(node, size);
        ubc_setsize(vp, (off_t)size);
        return 0;
    }
    /*
     * The size comes first: the pager stores nothing past it. What the store has of the last page
     * ends with it, in the same step, so that the pager adds to that and never brings it back.
     * Then the cache lets go of its pages, and waits for those the pager has. What the store got
     * until then goes last.
     */
    lck_mtx_lock(node->leaf);
    error = tmpfs_store_zero(&node->store, size, round_page_64(size) - size);
    if (error == 0)
        node->size = size;
    lck_mtx_unlock(node->leaf);
    if (error != 0)
        return error;
    ubc_setsize(vp, (off_t)size);
    lck_mtx_lock(node->leaf);
    tmpfs_store_truncate(&node->store, size);
    lck_mtx_unlock(node->leaf);
    return 0;
}

void tmpfs_file_discard(struct tmpfs_node *node, vnode_t vp)
{
    (void)tmpfs_file_set_size(node, vp, 0);
    lck_mtx_lock(node->leaf);
    tmpfs_store_truncate(&node->fork, 0);
    node->fork_size = 0;
    lck_mtx_unlock(node->leaf);
}

/* ---- Reading and writing ---- */

/*
 * Memory between the pages of a mapped file and the caller. The caller's memory may be those very
 * pages, and a fault on them would wait for the one who holds them, who is the same thread.
 */
struct bounce {
    uint8_t *memory;
    uio_t uio;
};

static int bounce_new(struct bounce *b, int direction)
{
    b->memory = IOMallocZeroData(TMPFS_IO_SIZE);
    b->uio = uio_create(1, 0, UIO_SYSSPACE, direction);
    return b->memory == NULL || b->uio == NULL ? ENOMEM : 0;
}

static void bounce_free(struct bounce *b)
{
    if (b->uio != NULL)
        uio_free(b->uio);
    if (b->memory != NULL)
        IOFreeData(b->memory, TMPFS_IO_SIZE);
}

static void bounce_set(struct bounce *b, int direction, off_t offset, uint32_t length)
{
    uio_reset(b->uio, offset, UIO_SYSSPACE, direction);
    uio_addiov(b->uio, CAST_USER_ADDR_T(b->memory), length);
}

/* The part of a transfer that one UPL covers. */
static uint32_t span(uint64_t offset, uint64_t length)
{
    const uint64_t left = TMPFS_IO_SIZE - offset % TMPFS_IO_SIZE;

    return (uint32_t)MIN(left, length);
}

/* Reads a part of a span, or all of it. The file ends after it. */
static int read_some(struct tmpfs_node *node, vnode_t vp, uio_t uio, uint32_t length)
{
    const uint64_t offset = (uint64_t)uio_offset(uio);
    const uint64_t first = offset & ~PAGE_MASK_64;
    upl_page_info_t *pages = NULL;
    upl_t upl = NULL;
    uint64_t data;
    uint64_t hole;
    uint32_t bytes;
    uint32_t count;
    int left = (int)length;
    int error;

    error = cluster_copy_ubc_data(vp, uio, &left, 0);
    if (error != 0 || left != (int)length)
        return error;

    lck_mtx_lock(node->leaf);
    data = tmpfs_store_seek(&node->store, offset, offset + length, false);
    hole = tmpfs_store_seek(&node->store, offset, offset + length, true);
    lck_mtx_unlock(node->leaf);
    if (data > offset) {
        /* A hole: it needs no pages. */
        for (uint64_t n = data - offset; n > 0 && error == 0;) {
            const uint32_t part = (uint32_t)MIN(n, sizeof(zeros));

            error = uiomove((const char *)zeros, (int)part, uio);
            n -= part;
        }
        return error;
    }

    length = (uint32_t)(hole - offset);
    bytes = (uint32_t)(round_page_64(offset + length) - first);
    count = bytes / PAGE_SIZE;
    if (ubc_create_upl(vp, (off_t)first, (int)bytes, &upl, &pages, UPL_FILE_IO | UPL_SET_LITE) !=
        KERN_SUCCESS)
        return ENOMEM;
    /* The pages are held until all are copied, and what one is decides how it is let go. */
    for (uint32_t i = 0, n; i < count && error == 0; i += n) {
        bool valid;

        n = pages_run(pages, i, count, &valid);
        if (!valid)
            error = pages_fill(node, upl, pages, i * PAGE_SIZE, first + (uint64_t)i * PAGE_SIZE,
                               n * PAGE_SIZE);
    }
    if (error == 0) {
        left = (int)length;
        error = cluster_copy_upl_data(uio, upl, (int)(offset - first), &left);
        for (uint32_t i = 0, n; i < count; i += n) {
            bool valid;

            n = pages_run(pages, i, count, &valid);
            if (valid)
                ubc_upl_abort_range(upl, i * PAGE_SIZE, n * PAGE_SIZE, UPL_ABORT_FREE_ON_EMPTY);
            else
                ubc_upl_commit_range(upl, i * PAGE_SIZE, n * PAGE_SIZE,
                                     UPL_COMMIT_CLEAR_DIRTY | UPL_COMMIT_FREE_ON_EMPTY);
        }
    }
    else {
        ubc_upl_abort_range(upl, 0, bytes, UPL_ABORT_FREE_ON_EMPTY);
    }
    return error;
}

int tmpfs_vnop_read(struct vnop_read_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct bounce b = {NULL, NULL};
    uio_t uio = ap->a_uio;
    bool moved = false;
    int error = 0;

    if (!vnode_isreg(ap->a_vp))
        return vnode_isdir(ap->a_vp) ? EISDIR : EPERM;
    if (uio_offset(uio) < 0)
        return EINVAL;
    lck_rw_lock_shared(node->lock);
    while (error == 0 && uio_resid(uio) > 0 && (uint64_t)uio_offset(uio) < node->size) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const uint32_t length = span(offset, MIN((uint64_t)uio_resid(uio), node->size - offset));

        moved = true;
        if (b.memory == NULL && !ubc_is_mapped(ap->a_vp, NULL)) {
            error = read_some(node, ap->a_vp, uio, length);
            continue;
        }
        if (b.memory == NULL)
            error = bounce_new(&b, UIO_READ);
        if (error == 0) {
            bounce_set(&b, UIO_READ, (off_t)offset, length);
            while (error == 0 && uio_resid(b.uio) > 0)
                error = read_some(node, ap->a_vp, b.uio, (uint32_t)uio_resid(b.uio));
        }
        if (error == 0)
            error = uiomove((const char *)b.memory, (int)length, uio);
    }
    lck_rw_unlock_shared(node->lock);
    bounce_free(&b);
    if (moved && !vfs_isrdonly(node->volume->mp) &&
        (vfs_flags(node->volume->mp) & MNT_NOATIME) == 0 && !vfs_ctx_skipatime(ap->a_context))
        tmpfs_node_touch(node, TMPFS_ACCESSED);
    return error;
}

/*
 * Writes a span, or a part of it when the caller's memory ends early. Its pages are reserved, and
 * the size grows with what was written.
 */
static int write_some(struct tmpfs_node *node, vnode_t vp, uio_t uio, uint32_t length)
{
    const uint64_t offset = (uint64_t)uio_offset(uio);
    const uint64_t first = offset & ~PAGE_MASK_64;
    const uint32_t bytes = (uint32_t)(round_page_64(offset + length) - first);
    const uint32_t count = bytes / PAGE_SIZE;
    const uint32_t from = (uint32_t)(offset - first);
    upl_page_info_t *pages = NULL;
    upl_t upl = NULL;
    uint32_t done;
    int left = (int)length;
    int error;

    /* Pages that are all in the cache take the least. */
    if (offset + length <= node->size) {
        error = cluster_copy_ubc_data(vp, uio, &left, 1);
        if (error != 0 || left != (int)length)
            return error;
    }

    if (ubc_create_upl(vp, (off_t)first, (int)bytes, &upl, &pages,
                       UPL_SET_LITE | UPL_WILL_MODIFY) != KERN_SUCCESS)
        return ENOMEM;
    /* The first page and the last keep what the write leaves of them. */
    error = 0;
    if (from != 0 && !upl_valid_page(pages, 0))
        error = pages_fill(node, upl, pages, 0, first, PAGE_SIZE);
    if (error == 0 && ((from + length) & PAGE_MASK) != 0 && (count > 1 || from == 0) &&
        !upl_valid_page(pages, count - 1))
        error = pages_fill(node, upl, pages, (count - 1) * PAGE_SIZE,
                           first + (uint64_t)(count - 1) * PAGE_SIZE, PAGE_SIZE);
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
        const bool filled = (from != 0 && reached < PAGE_SIZE) ||
                            (whole == bytes && ((from + length) & PAGE_MASK) != 0);

        if (done != 0 && whole != reached && !filled && !upl_valid_page(pages, reached / PAGE_SIZE))
            cluster_zero(upl, reached, (int)(whole - reached), NULL);
        if (done == 0 || whole < bytes) {
            const uint32_t at = done == 0 ? 0 : whole;

            /* Those that were not reached are as they were. */
            ubc_upl_abort_range(upl, at, bytes - at, UPL_ABORT_FREE_ON_EMPTY);
        }
        if (done == 0)
            return error;
    }
    /* The pager drops what is past the size, so the size grows while the pages are still held. */
    if (offset + done > node->size) {
        size_record(node, offset + done);
        ubc_setsize(vp, (off_t)(offset + done));
    }
    ubc_upl_commit_range(upl, 0, (upl_size_t)round_page_32(from + done),
                         UPL_COMMIT_SET_DIRTY | UPL_COMMIT_FREE_ON_EMPTY);
    return error;
}

int tmpfs_vnop_write(struct vnop_write_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    struct bounce b = {NULL, NULL};
    uio_t uio = ap->a_uio;
    vnode_t vp = ap->a_vp;
    const user_ssize_t asked = uio_resid(uio);
    uint64_t before;
    uint64_t start;
    bool changed;
    int error = 0;

    if (!vnode_isreg(vp))
        return vnode_isdir(vp) ? EISDIR : EPERM;
    if (asked < 0 || uio_offset(uio) < 0)
        return EINVAL;
    if (asked == 0)
        return 0;

    lck_rw_lock_exclusive(node->lock);
    before = node->size;
    if (ap->a_ioflag & IO_APPEND)
        uio_setoffset(uio, (off_t)before);
    start = (uint64_t)uio_offset(uio);
    if (node->flags & (UF_APPEND | SF_APPEND) && start != before)
        error = EPERM;
    else if (start >= TMPFS_MAX_FILE || (uint64_t)asked > TMPFS_MAX_FILE - start)
        error = EFBIG;
    if (error == 0) {
        /* All of the space or none, and before anything is written. */
        lck_mtx_lock(node->leaf);
        if (!tmpfs_store_reserve(&node->store, start, (uint64_t)asked))
            error = ENOSPC;
        lck_mtx_unlock(node->leaf);
    }
    if (error == 0 && start > before)
        error = tail_zero(vp, before);

    while (error == 0 && uio_resid(uio) > 0) {
        const uint64_t offset = (uint64_t)uio_offset(uio);
        const uint32_t length = span(offset, (uint64_t)uio_resid(uio));

        if (b.memory == NULL && !ubc_is_mapped(vp, NULL)) {
            error = write_some(node, vp, uio, length);
            continue;
        }
        if (b.memory == NULL)
            error = bounce_new(&b, UIO_WRITE);
        if (error == 0)
            error = uiomove((char *)b.memory, (int)length, uio);
        if (error == 0) {
            bounce_set(&b, UIO_WRITE, (off_t)offset, length);
            while (error == 0 && uio_resid(b.uio) > 0)
                error = write_some(node, vp, b.uio, (uint32_t)uio_resid(b.uio));
        }
    }

    changed = uio_resid(uio) != asked;
    if (error != 0 && (ap->a_ioflag & IO_UNIT)) {
        if (node->size > before)
            (void)tmpfs_file_set_size(node, vp, before);
        uio_setoffset(uio, (off_t)start);
        uio_setresid(uio, asked);
    }
    if (error != 0) {
        /* What was reserved past the end and never written. */
        lck_mtx_lock(node->leaf);
        tmpfs_store_truncate(&node->store, node->size);
        lck_mtx_unlock(node->leaf);
    }
    if (changed) {
        /* A program that somebody else has written to does not run as its owner any more. */
        if ((node->mode & (S_ISUID | S_ISGID)) != 0 && !vfs_context_issuser(ap->a_context))
            node->mode &= ~(uint32_t)(S_ISUID | S_ISGID);
        tmpfs_node_touch(node, TMPFS_MODIFIED);
    }
    lck_rw_unlock_exclusive(node->lock);
    bounce_free(&b);
    return error;
}

/* ---- The pager ---- */

/*
 * Charges the pages of a range that the cache is about to get, and that are busy. A page of a
 * hole takes memory from here on, and a mapping may write to it without anybody asking again. So
 * a full volume refuses it now, as a full disk would, whoever asks and whatever for: the kernel
 * does not say when a page that was read is first written. The leaf is held.
 */
static int pages_admit(struct tmpfs_node *node, uint64_t offset, uint64_t end)
{
    if (offset >= end)
        return 0;
    return tmpfs_store_reserve(&node->store, offset, end - offset) ? 0 : ENOSPC;
}

int tmpfs_vnop_pagein(struct vnop_pagein_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    const bool commit = (ap->a_flags & UPL_NOCOMMIT) == 0;
    uint64_t offset = (uint64_t)ap->a_f_offset;
    uint32_t bytes = (uint32_t)ap->a_size;
    upl_page_info_t *pages = NULL;
    upl_offset_t base = ap->a_pl_offset;
    upl_t upl = ap->a_pl;
    uint64_t size;
    uint32_t count;
    bool ours = false;
    int error = 0;

    if (upl == NULL) {
        /* The page that is wanted, and those around it that are not of a hole. */
        const uint64_t wanted = offset + ap->a_pl_offset;
        uint64_t end = offset + bytes;

        lck_mtx_lock(node->leaf);
        size = node->size;
        if (wanted >= size) {
            offset = wanted;
            end = wanted + PAGE_SIZE;
            error = EINVAL;
        }
        else if (tmpfs_store_seek(&node->store, wanted, wanted + 1, false) == wanted) {
            uint64_t hole;

            end = MIN(end, round_page_64(size));
            end = tmpfs_store_seek(&node->store, wanted, end, true);
            /* The last hole before it, if there is one. */
            while (offset < wanted &&
                   (hole = tmpfs_store_seek(&node->store, offset, wanted, true)) < wanted)
                offset = hole + PAGE_SIZE;
        }
        else {
            /* A page of a hole, alone: those around it may never be asked for. */
            offset = wanted;
            end = wanted + PAGE_SIZE;
        }
        lck_mtx_unlock(node->leaf);
        bytes = (uint32_t)(end - offset);
        if (ubc_create_upl(ap->a_vp, (off_t)offset, (int)bytes, &upl, &pages,
                           UPL_UBC_PAGEIN | UPL_RET_ONLY_ABSENT) != KERN_SUCCESS)
            return EINVAL;
        ubc_upl_range_needed(upl, (int)((wanted - offset) / PAGE_SIZE), 1);
        base = 0;
        ours = true;
    }
    else {
        pages = ubc_upl_pageinfo(upl);
    }

    /*
     * The pages are busy now, and what the store says of them is what the cache gets. A file that
     * has shrunk since has let go of its pages already, and wants none of them back.
     */
    lck_mtx_lock(node->leaf);
    size = node->size;
    if (error == 0)
        error = pages_admit(node, offset, MIN(offset + bytes, round_page_64(size)));
    lck_mtx_unlock(node->leaf);
    if (error != 0) {
        /* Whoever waits for a page does until it is let go with the error. */
        if (ours || commit)
            ubc_upl_abort_range(upl, base, bytes, UPL_ABORT_FREE_ON_EMPTY | UPL_ABORT_ERROR);
        return error;
    }
    count = bytes / PAGE_SIZE;
    while (count > 0 && !upl_page_present(pages, base / PAGE_SIZE + count - 1)) {
        /* With its last page the UPL is gone, so those that are not there go first. */
        count--;
        if (commit)
            ubc_upl_abort_range(upl, base + count * PAGE_SIZE, PAGE_SIZE, UPL_ABORT_FREE_ON_EMPTY);
    }
    for (uint32_t i = 0, n; i < count; i += n) {
        const upl_offset_t at = base + i * PAGE_SIZE;
        const bool present = upl_page_present(pages, at / PAGE_SIZE);
        const bool past = offset + (uint64_t)i * PAGE_SIZE >= size;
        int failed = 0;

        for (n = 1; i + n < count; n++) {
            if ((bool)upl_page_present(pages, at / PAGE_SIZE + n) != present ||
                (offset + (uint64_t)(i + n) * PAGE_SIZE >= size) != past)
                break;
        }
        if (present && !past)
            failed =
                pages_fill(node, upl, pages, at, offset + (uint64_t)i * PAGE_SIZE, n * PAGE_SIZE);
        else if (present)
            failed = EINVAL;
        if (failed != 0)
            error = failed;
        if (!commit)
            continue;
        if (failed != 0 || !present)
            ubc_upl_abort_range(upl, at, n * PAGE_SIZE,
                                UPL_ABORT_FREE_ON_EMPTY | (failed != 0 ? UPL_ABORT_ERROR : 0));
        else
            ubc_upl_commit_range(upl, at, n * PAGE_SIZE,
                                 UPL_COMMIT_CLEAR_DIRTY | UPL_COMMIT_FREE_ON_EMPTY);
    }
    return error;
}

int tmpfs_vnop_pageout(struct vnop_pageout_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    const upl_size_t bytes = (upl_size_t)ap->a_size;
    const uint64_t offset = (uint64_t)ap->a_f_offset;
    vm_offset_t address = 0;
    int error = 0;

    if (ap->a_pl == NULL)
        return EINVAL;
    if (ubc_upl_map_range(ap->a_pl, ap->a_pl_offset, bytes, VM_PROT_READ, &address) !=
        KERN_SUCCESS) {
        error = ENOMEM;
    }
    else {
        lck_mtx_lock(node->leaf);
        if (offset < node->size)
            error = tmpfs_store_write(&node->store, offset, (const void *)address,
                                      (size_t)MIN((uint64_t)bytes, node->size - offset));
        /* Nobody else saw a mapping being written to. */
        if (ubc_is_mapped_writable(ap->a_vp))
            tmpfs_node_touch_locked(node, TMPFS_MODIFIED);
        lck_mtx_unlock(node->leaf);
        ubc_upl_unmap_range(ap->a_pl, ap->a_pl_offset, bytes);
    }
    if ((ap->a_flags & UPL_NOCOMMIT) == 0) {
        if (error != 0)
            ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, bytes, UPL_ABORT_FREE_ON_EMPTY);
        else
            ubc_upl_commit_range(ap->a_pl, ap->a_pl_offset, bytes,
                                 UPL_COMMIT_CLEAR_DIRTY | UPL_COMMIT_CLEAR_PRECIOUS |
                                     UPL_COMMIT_FREE_ON_EMPTY);
    }
    return error;
}

int tmpfs_vnop_mnomap(struct vnop_mnomap_args *ap)
{
    if (ubc_is_mapped_writable(ap->a_vp))
        tmpfs_node_touch(tmpfs_node_of(ap->a_vp), TMPFS_MODIFIED);
    return 0;
}

/* There are no blocks. The buffer cache asks for one to look for, and has none. */
int tmpfs_vnop_blktooff(struct vnop_blktooff_args *ap)
{
    *ap->a_offset = (off_t)ap->a_lblkno * PAGE_SIZE;
    return 0;
}

int tmpfs_vnop_offtoblk(struct vnop_offtoblk_args *ap)
{
    *ap->a_lblkno = (daddr64_t)(ap->a_offset / PAGE_SIZE);
    return 0;
}

/* ---- Space ---- */

/* F_PREALLOCATE: space from the end of what the file has, without a change of its size. */
int tmpfs_vnop_allocate(struct vnop_allocate_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);
    uint64_t start = 0;
    uint64_t length;
    uint64_t got = 0;
    int error = 0;

    *ap->a_bytesallocated = 0;
    if (!vnode_isreg(ap->a_vp))
        return EISDIR;
    if (ap->a_length < 0 || ap->a_offset < 0)
        return EINVAL;
    lck_rw_lock_exclusive(node->lock);
    lck_mtx_lock(node->leaf);
    if (ap->a_flags & ALLOCATEFROMPEOF)
        start = MAX(tmpfs_store_end(&node->store), round_page_64(node->size));
    length = (uint64_t)ap->a_length;
    if (start > TMPFS_MAX_FILE || length > TMPFS_MAX_FILE - start) {
        error = EFBIG;
    }
    else if (length != 0) {
        const uint64_t before = node->store.pages;
        const uint64_t free_bytes = node->volume->space.max_bytes;

        length = round_page_64(length);
        /* A walk of pages that can not fit is not worth starting. */
        if (length > free_bytes)
            length = (ap->a_flags & ALLOCATEALL) ? 0 : trunc_page_64(free_bytes);
        if (ap->a_flags & ALLOCATEALL)
            got = tmpfs_store_reserve(&node->store, start, length) ? length : 0;
        else
            got = tmpfs_store_reserve_some(&node->store, start, length);
        if (length == 0 || got == 0) {
            error = ENOSPC;
        }
        else {
            *ap->a_bytesallocated = (off_t)((node->store.pages - before) * PAGE_SIZE);
        }
    }
    if (error == 0)
        tmpfs_node_touch_locked(node, TMPFS_CHANGED);
    lck_mtx_unlock(node->leaf);
    lck_rw_unlock_exclusive(node->lock);
    return error;
}

static int punch(struct tmpfs_node *node, vnode_t vp, const struct fpunchhole *hole)
{
    uint64_t offset = (uint64_t)hole->fp_offset;
    uint64_t length = (uint64_t)hole->fp_length;

    if (hole->fp_flags != 0 || hole->reserved != 0 || hole->fp_offset < 0 || hole->fp_length <= 0 ||
        ((offset | length) & PAGE_MASK_64) != 0)
        return EINVAL;
    lck_rw_lock_exclusive(node->lock);
    if (offset < node->size) {
        length = MIN(length, round_page_64(node->size) - offset);
        /*
         * The store and then the cache, twice. After the first step the pager finds a hole, so
         * the cache gets nothing more of what was there; the second drops what it had. Until
         * then the pager could still store pages of before, and charge them: the third step takes
         * that back, and the fourth drops the pages whose charge went with it.
         */
        for (int turn = 0; turn < 2; turn++) {
            lck_mtx_lock(node->leaf);
            tmpfs_store_punch(&node->store, offset, length);
            lck_mtx_unlock(node->leaf);
            ubc_msync(vp, (off_t)offset, (off_t)(offset + length), NULL, UBC_INVALIDATE);
        }
        lck_mtx_lock(node->leaf);
        tmpfs_node_touch_locked(node, TMPFS_MODIFIED);
        lck_mtx_unlock(node->leaf);
    }
    lck_rw_unlock_exclusive(node->lock);
    return 0;
}

static int seek(struct tmpfs_node *node, off_t *at, bool hole)
{
    uint64_t found;
    int error = 0;

    lck_rw_lock_shared(node->lock);
    if (*at < 0 || (uint64_t)*at >= node->size) {
        error = ENXIO;
    }
    else {
        lck_mtx_lock(node->leaf);
        found = tmpfs_store_seek(&node->store, (uint64_t)*at, node->size, hole);
        lck_mtx_unlock(node->leaf);
        /* The end of a file is a hole, and there is no data there. */
        if (!hole && found == node->size)
            error = ENXIO;
        else
            *at = (off_t)found;
    }
    lck_rw_unlock_shared(node->lock);
    return error;
}

int tmpfs_vnop_ioctl(struct vnop_ioctl_args *ap)
{
    struct tmpfs_node *node = tmpfs_node_of(ap->a_vp);

    switch (ap->a_command) {
    case FSIOC_FIOSEEKHOLE:
    case FSIOC_FIOSEEKDATA:
        if (!vnode_isreg(ap->a_vp))
            return ENOTTY;
        return seek(node, (off_t *)(void *)ap->a_data, ap->a_command == FSIOC_FIOSEEKHOLE);
    case F_PUNCHHOLE:
        if (!vnode_isreg(ap->a_vp))
            return EINVAL;
        if (vfs_isrdonly(node->volume->mp))
            return EROFS;
        return punch(node, ap->a_vp, (const struct fpunchhole *)(const void *)ap->a_data);
    case F_FULLFSYNC:
    case F_BARRIERFSYNC:
        /* There is nothing under the volume to write to. */
        return 0;
    default:
        return ENOTTY;
    }
}
