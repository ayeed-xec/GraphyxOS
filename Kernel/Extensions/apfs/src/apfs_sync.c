/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Changes and how they get to the disk: the frame of an operation, the gate that keeps a commit
 * from overtaking contents, the commit, and the thread that makes one when nobody asks.
 */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/systm.h>

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread.h>

#include "apfs_vfs.h"

/* After the first change, and between two looks at files that are mapped for writing
 * (read-write.md, 3.2). */
#define CHANGED_SECONDS 5
#define MAPPED_SECONDS 30
#define ROOM_ROUNDS 8u /* others may be promised what one round has made room for */

struct apfs_removed {
    struct apfs_removed *next;
    uint64_t ino;
};

/* ---- The frame of an operation ---- */

/* With core_lock held. The disk keeps the last checkpoint, and the volume only reads from here. */
static void stop_check(struct apfs_mounted *m)
{
    const int error = m->writer == NULL ? APFS_ERR_OK : apfs_container_error(m->writer);

    if (error != APFS_ERR_OK && !atomic_exchange(&m->stopped, true))
        printf("apfs: %s: error %d: nothing more is written to the volume, which stays as it was "
               "at the last checkpoint\n",
               vfs_statfs(m->mp)->f_mntonname, error);
}

int apfs_change_begin(struct apfs_mounted *m)
{
    lck_mtx_lock(m->core_lock);
    if (m->writer != NULL && !atomic_load(&m->stopped))
        return 0;
    lck_mtx_unlock(m->core_lock);
    return EROFS;
}

bool apfs_change_again(struct apfs_mounted *m, int *rc)
{
    if (*rc != APFS_ERR_AGAIN)
        return false;
    lck_mtx_unlock(m->core_lock);
    *rc = apfs_commit(m, false) == 0 ? APFS_ERR_OK : APFS_ERR_IO;
    lck_mtx_lock(m->core_lock);
    /* A forced unmount or a change to read-only may have come between. */
    if (*rc == APFS_ERR_OK && m->writer == NULL)
        *rc = APFS_ERR_IO;
    return *rc == APFS_ERR_OK;
}

int apfs_change_end(struct apfs_mounted *m, int rc)
{
    unsigned work = 0;

    stop_check(m);
    if (m->writer != NULL && !atomic_load(&m->stopped) && apfs_container_changed(m->writer))
        work = APFS_WORK_CHANGED | (apfs_container_due(m->writer) ? APFS_WORK_COMMIT : 0);
    lck_mtx_unlock(m->core_lock);
    if (work != 0)
        apfs_work(m, work);
    return apfs_errno(rc);
}

/* ---- The gate ---- */

void apfs_gate_enter(struct apfs_mounted *m)
{
    lck_mtx_lock(m->gate_lock);
    while (m->gate_closed)
        msleep(&m->gate_closed, m->gate_lock, PINOD, "apfs_gate", NULL);
    m->gate_holders++;
    lck_mtx_unlock(m->gate_lock);
}

static void leave_locked(struct apfs_mounted *m)
{
    if (--m->gate_holders == 0 && m->gate_closed)
        wakeup(&m->gate_holders);
}

void apfs_gate_leave(struct apfs_mounted *m)
{
    lck_mtx_lock(m->gate_lock);
    leave_locked(m);
    lck_mtx_unlock(m->gate_lock);
}

void apfs_write_begin(struct apfs_node *node)
{
    lck_mtx_lock(node->mounted->gate_lock);
    node->writing++;
    lck_mtx_unlock(node->mounted->gate_lock);
}

static void write_failed_locked(struct apfs_mounted *m, int error)
{
    m->write_failures++;
    m->write_failure = error;
}

void apfs_write_failed(struct apfs_mounted *m, int error)
{
    lck_mtx_lock(m->gate_lock);
    write_failed_locked(m, error);
    lck_mtx_unlock(m->gate_lock);
}

void apfs_write_lost(struct apfs_mounted *m, int error)
{
    lck_mtx_lock(m->gate_lock);
    m->write_lost = error;
    lck_mtx_unlock(m->gate_lock);
}

/* The node may be gone as soon as the lock is let go of. */
static void write_end_locked(struct apfs_node *node, int error)
{
    if (error != 0) {
        write_failed_locked(node->mounted, error);
        atomic_store(&node->write_error, error);
        /* Which pages stay dirty then is known to the VM alone. */
        atomic_store(&node->all_dirty, true);
    }
    if (--node->writing == 0)
        wakeup(&node->writing);
}

void apfs_write_end(struct apfs_node *node, int error)
{
    struct apfs_mounted *m = node->mounted;

    if (error != 0)
        apfs_node_queue(node); /* the pages are dirty still, and the next sync tries again */
    lck_mtx_lock(m->gate_lock);
    write_end_locked(node, error);
    lck_mtx_unlock(m->gate_lock);
}

void apfs_write_again(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;

    /* With the lock, whoever fails has said both or neither: the error, and that all is dirty. */
    lck_mtx_lock(m->gate_lock);
    atomic_store(&node->write_error, 0);
    lck_mtx_unlock(m->gate_lock);
}

void apfs_transfer_begin(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;

    lck_mtx_lock(m->gate_lock);
    node->writing++;
    m->gate_holders++;
    lck_mtx_unlock(m->gate_lock);
}

void apfs_transfer_end(struct apfs_node *node, int error)
{
    struct apfs_mounted *m = node->mounted;

    if (error != 0)
        apfs_node_queue(node);
    lck_mtx_lock(m->gate_lock);
    write_end_locked(node, error);
    leave_locked(m);
    lck_mtx_unlock(m->gate_lock);
}

void apfs_write_wait(struct apfs_node *node)
{
    struct apfs_mounted *m = node->mounted;

    lck_mtx_lock(m->gate_lock);
    while (node->writing != 0)
        msleep(&node->writing, m->gate_lock, PINOD, "apfs_write", NULL);
    lck_mtx_unlock(m->gate_lock);
}

/* ---- The commit ---- */

int apfs_commit(struct apfs_mounted *m, bool barrier)
{
    uint64_t wanted;
    int error = 0;
    int rc = APFS_ERR_OK;

    lck_mtx_lock(m->gate_lock);
    /* One that has begun may have passed what the caller did; any later one has it. */
    wanted = m->commits_begun + 1;
    if (barrier)
        m->commit_barrier = true;
    while (m->gate_closed)
        msleep(&m->gate_closed, m->gate_lock, PINOD, "apfs_commit", NULL);
    if (m->commits_begun >= wanted) {
        error = m->commit_failed >= wanted || atomic_load(&m->stopped) ? EIO : 0;
        lck_mtx_unlock(m->gate_lock);
        return error;
    }
    m->commits_begun++;
    m->gate_closed = true;
    barrier = m->commit_barrier;
    m->commit_barrier = false;
    while (m->gate_holders != 0)
        msleep(&m->gate_holders, m->gate_lock, PINOD, "apfs_contents", NULL);
    lck_mtx_unlock(m->gate_lock);

    lck_mtx_lock(m->core_lock);
    if (m->writer != NULL) {
        /* A commit has barriers of its own. */
        const bool changed = apfs_container_changed(m->writer) != 0;

        rc = apfs_container_commit(m->writer);
        if (rc == APFS_ERR_OK && !changed && barrier)
            rc = apfs_container_barrier(m->writer);
        stop_check(m);
    }
    lck_mtx_unlock(m->core_lock);

    if (rc != APFS_ERR_OK || atomic_load(&m->stopped))
        error = EIO;
    lck_mtx_lock(m->gate_lock);
    if (error != 0)
        m->commit_failed = m->commits_begun;
    m->gate_closed = false;
    wakeup(&m->gate_closed);
    lck_mtx_unlock(m->gate_lock);
    return error;
}

/*
 * Every file that has changed since the last time, one after the other. Their contents are only
 * sent on their way here: the commit that comes next waits for all of them at once.
 */
static void flush_all(struct apfs_mounted *m)
{
    struct apfs_node_list now;
    struct apfs_node *node;
    int error;

    LIST_INIT(&now);
    lck_mtx_lock(m->flush_lock);
    lck_mtx_lock(m->node_lock);
    LIST_SWAP(&now, &m->changed, apfs_node, changed_link);
    while ((node = LIST_FIRST(&now)) != NULL) {
        const vnode_t vp = node->vp;
        const uint32_t vid = vp != NULLVP ? vnode_vid(vp) : 0;

        /* Whoever takes a vnode away does the same for it before, and this waits for that. */
        LIST_REMOVE(node, changed_link);
        atomic_store(&node->queued, false);
        lck_mtx_unlock(m->node_lock);
        if (vp != NULLVP && vnode_getwithvid(vp, vid) == 0) {
            if (node->data != NULL) {
                lck_rw_lock_shared(node->data);
                (void)apfs_file_push(node, false);
                lck_rw_unlock_shared(node->data);
                /* A mapping writes without telling, so the file is looked at every time. */
                if (ubc_is_mapped_writable(vp)) {
                    apfs_node_queue(node);
                    apfs_work(m, APFS_WORK_MAPPED);
                }
            }
            error = apfs_node_settle(node);
            if (error != 0 && !node->gone) {
                apfs_write_failed(m, error);
                apfs_node_queue(node); /* it has the change still */
            }
            vnode_put(vp);
        }
        lck_mtx_lock(m->node_lock);
    }
    lck_mtx_unlock(m->node_lock);
    lck_mtx_unlock(m->flush_lock);
}

int apfs_sync_all(struct apfs_mounted *m)
{
    if (m->writer == NULL)
        return 0;
    for (;;) {
        const unsigned away = atomic_load(&m->turned_away);
        uint64_t failures;
        int error;

        lck_mtx_lock(m->gate_lock);
        failures = m->write_failures;
        lck_mtx_unlock(m->gate_lock);
        flush_all(m);
        error = apfs_commit(m, true);
        lck_mtx_lock(m->gate_lock);
        if (error == 0 && m->write_failures != failures)
            error = m->write_failure;
        lck_mtx_unlock(m->gate_lock);
        /* Pages that were turned away are nobody's failure, but they are not on the disk. What
         * turned them away ends by itself, as for one file. */
        if (error != 0 || atomic_load(&m->turned_away) == away)
            return error;
        if (vfs_isrdonly(m->mp))
            IOSleep(APFS_PUSH_SLEEP);
    }
}

int apfs_sync_volume(struct apfs_mounted *m)
{
    const int error = apfs_sync_all(m);
    int lost;

    if (m->writer == NULL)
        return 0;
    lck_mtx_lock(m->gate_lock);
    lost = m->write_lost;
    m->write_lost = 0;
    lck_mtx_unlock(m->gate_lock);
    return error != 0 ? error : lost;
}

int apfs_commit_last(struct apfs_mounted *m)
{
    int rc = APFS_ERR_OK;

    lck_mtx_lock(m->core_lock);
    if (m->writer != NULL) {
        rc = apfs_volume_rest(&m->volume, apfs_now());
        stop_check(m);
    }
    lck_mtx_unlock(m->core_lock);
    return rc != APFS_ERR_OK || atomic_load(&m->stopped) ? EIO : 0;
}

bool apfs_room_make(struct apfs_mounted *m, int error, unsigned *round)
{
    bool promises;

    if (error != ENOSPC || *round == ROOM_ROUNDS)
        return false;
    (*round)++;
    lck_mtx_lock(m->core_lock);
    promises = m->writer != NULL && apfs_container_promises(m->writer) != 0;
    lck_mtx_unlock(m->core_lock);
    if (!promises)
        return false;
    flush_all(m);
    return apfs_commit(m, false) == 0;
}

/* ---- Inodes without a name ---- */

int apfs_reap(struct apfs_mounted *m, uint64_t ino)
{
    int rc;
    int error = apfs_change_begin(m);

    if (error != 0)
        return error;
    do
        rc = apfs_volume_reap(&m->volume, ino);
    while (apfs_change_again(m, &rc));
    return apfs_change_end(m, rc);
}

void apfs_removed_add(struct apfs_mounted *m, uint64_t ino)
{
    struct apfs_removed *r = IOMallocType(struct apfs_removed);

    r->ino = ino;
    lck_mtx_lock(m->work_lock);
    r->next = m->removed;
    m->removed = r;
    lck_mtx_unlock(m->work_lock);
    apfs_work(m, APFS_WORK_REMOVED);
}

void apfs_removed_reap(struct apfs_mounted *m)
{
    struct apfs_removed *r;

    for (;;) {
        lck_mtx_lock(m->work_lock);
        r = m->removed;
        if (r != NULL)
            m->removed = r->next;
        lck_mtx_unlock(m->work_lock);
        if (r == NULL)
            return;
        /* When that fails the next mount does it. */
        (void)apfs_reap(m, r->ino);
        IOFreeType(r, struct apfs_removed);
    }
}

/* ---- The worker ---- */

void apfs_work(struct apfs_mounted *m, unsigned what)
{
    if ((atomic_fetch_or(&m->work, what) & what) == what)
        return;
    lck_mtx_lock(m->work_lock);
    wakeup(&m->work);
    lck_mtx_unlock(m->work_lock);
}

static void work_do(struct apfs_mounted *m, unsigned what)
{
    if (what & APFS_WORK_REMOVED)
        apfs_removed_reap(m);
    if (atomic_load(&m->stopped))
        return;
    if (what & (APFS_WORK_CHANGED | APFS_WORK_MAPPED))
        flush_all(m);
    if (what & (APFS_WORK_CHANGED | APFS_WORK_MAPPED | APFS_WORK_COMMIT))
        (void)apfs_commit(m, false);
}

/* Whether work that has time is due. If not, `left` is at most the time until it is. */
static bool is_due(uint64_t *due, uint64_t now, uint64_t seconds, uint64_t *left)
{
    if (*due == 0)
        *due = now + seconds * NSEC_PER_SEC;
    if (now >= *due) {
        *due = 0;
        return true;
    }
    *left = MIN(*left, *due - now);
    return false;
}

/* Waits for something to do, with work_lock held. 0 is the end. */
static unsigned work_wait(struct apfs_mounted *m)
{
    while (!m->leaving) {
        unsigned what = m->paused ? 0 : atomic_load(&m->work);
        uint64_t left = UINT64_MAX;
        struct timespec wait;
        uint64_t now;

        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &now);
        if ((what & APFS_WORK_CHANGED) && !is_due(&m->changed_due, now, CHANGED_SECONDS, &left))
            what &= ~APFS_WORK_CHANGED;
        if ((what & APFS_WORK_MAPPED) && !is_due(&m->mapped_due, now, MAPPED_SECONDS, &left))
            what &= ~APFS_WORK_MAPPED;
        if (what != 0) {
            atomic_fetch_and(&m->work, ~what);
            return what;
        }
        wait = apfs_time(left);
        msleep(&m->work, m->work_lock, PINOD, "apfs_idle", left == UINT64_MAX ? NULL : &wait);
    }
    return 0;
}

static void worker(void *arg, __unused wait_result_t result)
{
    struct apfs_mounted *m = arg;
    unsigned what;

    lck_mtx_lock(m->work_lock);
    while ((what = work_wait(m)) != 0) {
        m->working = true;
        lck_mtx_unlock(m->work_lock);
        work_do(m, what);
        lck_mtx_lock(m->work_lock);
        m->working = false;
        wakeup(&m->working);
    }
    m->worker = false;
    wakeup(&m->worker);
    lck_mtx_unlock(m->work_lock);
    thread_terminate(current_thread());
}

int apfs_worker_start(struct apfs_mounted *m)
{
    thread_t thread = THREAD_NULL;

    m->worker = true;
    m->paused = false;
    m->leaving = false;
    if (kernel_thread_start(worker, m, &thread) != KERN_SUCCESS) {
        m->worker = false;
        return ENOMEM;
    }
    thread_deallocate(thread);
    return 0;
}

void apfs_worker_stop(struct apfs_mounted *m)
{
    lck_mtx_lock(m->work_lock);
    m->leaving = true;
    wakeup(&m->work);
    while (m->worker)
        msleep(&m->worker, m->work_lock, PINOD, "apfs_stop", NULL);
    lck_mtx_unlock(m->work_lock);
}

void apfs_worker_pause(struct apfs_mounted *m)
{
    lck_mtx_lock(m->work_lock);
    m->paused = true;
    while (m->working)
        msleep(&m->working, m->work_lock, PINOD, "apfs_pause", NULL);
    lck_mtx_unlock(m->work_lock);
}

void apfs_worker_resume(struct apfs_mounted *m)
{
    lck_mtx_lock(m->work_lock);
    m->paused = false;
    wakeup(&m->work);
    lck_mtx_unlock(m->work_lock);
}
