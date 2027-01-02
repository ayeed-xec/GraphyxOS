/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "reader.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fsevents.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BUFFER_BYTES 65536
#define RECORD_BYTES 4096 /* two paths, and less than 200 bytes more */
#define KERNEL_QUEUE 4096 /* events; the kernel holds no more for all readers together */

static struct {
    int device;
    void (*wake)(void);
    _Atomic uint32_t written, taken; /* buffers */
    _Atomic bool dropped;
    size_t length[READER_BUFFERS];
    unsigned char spare[BUFFER_BYTES];
    unsigned char ring[READER_BUFFERS][BUFFER_BYTES];
} R;

static void *read_events(void *unused)
{
    (void)unused;
    for (;;) {
        const uint32_t written = atomic_load_explicit(&R.written, memory_order_relaxed);
        const bool room =
            written - atomic_load_explicit(&R.taken, memory_order_acquire) < READER_BUFFERS;
        unsigned char *const buffer = room ? R.ring[written % READER_BUFFERS] : R.spare;
        const ssize_t length = read(R.device, buffer, BUFFER_BYTES);

        if (length == 0 || (length < 0 && errno == EINTR)) {
            /* Woken without an event (fmod_watch). If the kernel has one that it cannot give
             * yet, it does not sleep, so this thread does. */
            usleep(1000);
            continue;
        }
        if (length < 0) {
            /* Without events the daemon is of no use; launchd starts it again. */
            fprintf(stderr, "fseventsd: /dev/fsevents: %s\n", strerror(errno));
            exit(EXIT_FAILURE);
        }
        if (room) {
            R.length[written % READER_BUFFERS] = (size_t)length;
            atomic_store_explicit(&R.written, written + 1, memory_order_release);
        }
        else {
            atomic_store(&R.dropped, true);
        }
        R.wake();
    }
}

/* A descriptor of the device that gives the events of every kind. */
static int open_events(int *out)
{
    /* The others are not about the contents of a directory. */
    int8_t wanted[FSE_MAX_EVENTS] = {
        [FSE_CREATE_FILE] = FSE_REPORT,
        [FSE_DELETE] = FSE_REPORT,
        [FSE_STAT_CHANGED] = FSE_REPORT,
        [FSE_RENAME] = FSE_REPORT,
        [FSE_CONTENT_MODIFIED] = FSE_REPORT,
        [FSE_EXCHANGE] = FSE_REPORT,
        [FSE_FINDER_INFO_CHANGED] = FSE_REPORT,
        [FSE_CREATE_DIR] = FSE_REPORT,
        [FSE_CHOWN] = FSE_REPORT,
        [FSE_XATTR_MODIFIED] = FSE_REPORT,
        [FSE_XATTR_REMOVED] = FSE_REPORT,
        [FSE_CLONE] = FSE_REPORT,
    };
    fsevent_clone_args arguments = {
        .event_list = wanted,
        .num_events = FSE_MAX_EVENTS,
        .event_queue_depth = KERNEL_QUEUE,
        .fd = out,
    };
    const int device = open("/dev/fsevents", O_RDONLY | O_CLOEXEC);
    int error = 0;

    if (device < 0) {
        return errno;
    }
    if (ioctl(device, FSEVENTS_CLONE, &arguments) != 0) {
        error = errno;
    }
    close(device);
    if (error == 0 && (fcntl(*out, F_SETFD, FD_CLOEXEC) != 0 ||
                       ioctl(*out, FSEVENTS_WANT_COMPACT_EVENTS, 0) != 0 ||
                       ioctl(*out, FSEVENTS_WANT_EXTENDED_INFO, 0) != 0)) {
        error = errno;
        close(*out);
    }
    return error;
}

int reader_start(void (*wake)(void))
{
    pthread_attr_t attributes;
    pthread_t thread;
    int error = open_events(&R.device);

    if (error != 0) {
        return error;
    }
    R.wake = wake;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    /* Above the programs that make the events, or a busy one could fill the queue. */
    pthread_attr_set_qos_class_np(&attributes, QOS_CLASS_USER_INTERACTIVE, 0);
    error = pthread_create(&thread, &attributes, read_events, NULL);
    pthread_attr_destroy(&attributes);
    return error;
}

const void *reader_take(size_t *length, bool *more)
{
    const uint32_t taken = atomic_load_explicit(&R.taken, memory_order_relaxed);

    if (taken == atomic_load_explicit(&R.written, memory_order_acquire)) {
        return NULL;
    }
    *length = R.length[taken % READER_BUFFERS];
    *more = *length > BUFFER_BYTES - RECORD_BYTES;
    return R.ring[taken % READER_BUFFERS];
}

void reader_done(void)
{
    atomic_fetch_add_explicit(&R.taken, 1, memory_order_release);
}

uint64_t reader_latest(void)
{
    uint64_t time = 0;

    (void)ioctl(R.device, FSEVENTS_GET_CURRENT_ID, &time);
    return time;
}

bool reader_dropped(void)
{
    return atomic_exchange(&R.dropped, false);
}
