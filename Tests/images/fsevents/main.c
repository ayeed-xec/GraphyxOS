/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Clients of fseventsd on a running system: what each of them is told, how fast, and what
 * hostile and stopped ones cost the others. Runs as root, and as the user 1001 in children.
 */

#include "protocol.h"
#include "wire.h"

#include <errno.h>
#include <fcntl.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define USER 1001
#define EXTRA_GROUP 1002
#define WORK "/private/tmp"
#define SAVED "/private/var/db/fseventsd/ids"
#define SINCE_NOW UINT64_MAX
#define CREATE_FILE_EVENTS 0x10U
#define SOON 20000 /* milliseconds: an emulated machine is slow */

static unsigned checks, failed;

static void check(bool good, const char *format, ...)
{
    va_list arguments;

    checks++;
    if (good) {
        return;
    }
    failed++;
    printf("fsevents: failed: ");
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    printf("\n");
}

static uint64_t now_us(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

/* ---- a client ---- */

struct peer {
    mach_port_t events; /* where the batches come */
    mach_port_t stream;
    uint64_t latest; /* when it began */
    uint64_t sequence, last_id;
    unsigned batches, count;
    uint32_t flags;
    bool disorder;
    bool holds;      /* does not answer */
    char seen[2048]; /* each path once, between spaces */
};

static mach_port_t service(void)
{
    mach_port_t port = MACH_PORT_NULL;
    const kern_return_t result = bootstrap_look_up(bootstrap_port, FSEVENTS_SERVICE, &port);

    check(result == KERN_SUCCESS, "look up: %#x", (unsigned)result);
    return port;
}

static mach_port_t reply_port(void)
{
    mach_port_options_t options = {.flags = MPO_REPLY_PORT};
    mach_port_t port = MACH_PORT_NULL;

    (void)mach_port_construct(mach_task_self(), &options, 0, &port);
    return port;
}

static int open_raw(struct peer *peer, mach_port_t to, const void *request, size_t length)
{
    union {
        struct open_message out;
        struct opened_message in;
        unsigned char bytes[sizeof(struct opened_message) + sizeof(mach_msg_max_trailer_t)];
    } m;
    const mach_port_t reply = reply_port();
    mach_msg_return_t result;
    int error;

    memset(&m, 0, sizeof(m));
    m.out.head.msgh_bits = MACH_MSGH_BITS_SET(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE,
                                              0, MACH_MSGH_BITS_COMPLEX);
    m.out.head.msgh_size = sizeof(m.out);
    m.out.head.msgh_remote_port = to;
    m.out.head.msgh_local_port = reply;
    m.out.head.msgh_id = MESSAGE_OPEN;
    m.out.body.msgh_descriptor_count = 2;
    m.out.events.name = peer->events;
    m.out.events.disposition = MACH_MSG_TYPE_MAKE_SEND;
    m.out.events.type = MACH_MSG_PORT_DESCRIPTOR;
    m.out.request.address = (void *)(uintptr_t)request;
    m.out.request.size = (mach_msg_size_t)length;
    m.out.request.copy = MACH_MSG_VIRTUAL_COPY;
    m.out.request.type = MACH_MSG_OOL_DESCRIPTOR;
    result = mach_msg(&m.out.head, MACH_SEND_MSG | MACH_RCV_MSG | MACH_RCV_TIMEOUT, sizeof(m.out),
                      sizeof(m), reply, SOON, MACH_PORT_NULL);
    (void)mach_port_destruct(mach_task_self(), reply, 0, 0);
    if (result != MACH_MSG_SUCCESS) {
        printf("fsevents: open: %#x\n", (unsigned)result);
        return -1;
    }
    error = m.in.error;
    peer->stream = m.in.stream.name;
    peer->latest = m.in.latest;
    return error;
}

static void peer_make(struct peer *peer)
{
    memset(peer, 0, sizeof(*peer));
    (void)mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &peer->events);
}

static int peer_open(struct peer *peer, mach_port_t to, const char *path, uint32_t flags,
                     uint64_t latency, uint64_t since)
{
    unsigned char request[sizeof(struct wire_request) + WIRE_PATH_BYTES];
    const size_t length = strlen(path) + 1;
    const struct wire_request head = {.version = WIRE_VERSION,
                                      .create_flags = flags,
                                      .since = since,
                                      .latency = latency,
                                      .path_count = 1,
                                      .path_bytes = (uint32_t)length};

    peer_make(peer);
    memcpy(request, &head, sizeof(head));
    memcpy(request + sizeof(head), path, length);
    return open_raw(peer, to, request, sizeof(head) + length);
}

static void peer_close(struct peer *peer)
{
    (void)mach_port_deallocate(mach_task_self(), peer->stream);
    (void)mach_port_mod_refs(mach_task_self(), peer->events, MACH_PORT_RIGHT_RECEIVE, -1);
}

static void send_number(const struct peer *peer, mach_msg_id_t what, uint64_t sequence)
{
    struct number_message m = {.head = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                        .msgh_size = sizeof(m),
                                        .msgh_remote_port = peer->stream,
                                        .msgh_id = what},
                               .number = sequence};

    (void)mach_msg(&m.head, MACH_SEND_MSG, sizeof(m), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
}

/* Takes one message. Returns false after so many milliseconds without one. */
static bool peer_take(struct peer *peer, unsigned ms)
{
    union {
        mach_msg_header_t head;
        struct batch_message batch;
        unsigned char bytes[256];
    } m;
    struct batch_reader reader;
    struct wire_batch head;
    struct wire_event event;
    const char *path;

    if (mach_msg(&m.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(m), peer->events, ms,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
        return false;
    }
    if (m.head.msgh_id != MESSAGE_BATCH ||
        !batch_open(&reader, m.batch.batch.address, m.batch.batch.size, &head)) {
        check(false, "a message %#x that is no batch", (unsigned)m.head.msgh_id);
        mach_msg_destroy(&m.head);
        return true;
    }
    check(head.sequence == peer->sequence + 1, "batch %llu after %llu", head.sequence,
          peer->sequence);
    peer->sequence = head.sequence;
    peer->batches++;
    while (batch_next(&reader, &event, &path)) {
        char word[WIRE_PATH_BYTES + 3];

        peer->count++;
        peer->flags |= event.flags;
        peer->disorder |= event.id < peer->last_id;
        peer->last_id = event.id;
        snprintf(word, sizeof(word), " %s ", path);
        if (strstr(peer->seen, word) == NULL) {
            strlcat(peer->seen, word, sizeof(peer->seen));
        }
    }
    mach_msg_destroy(&m.head);
    if (!peer->holds) {
        send_number(peer, MESSAGE_ANSWER, head.sequence);
    }
    return true;
}

static bool saw(const struct peer *peer, const char *path)
{
    char word[WIRE_PATH_BYTES + 3];

    snprintf(word, sizeof(word), " %s ", path);
    return strstr(peer->seen, word) != NULL;
}

/* Everything from before the call is here afterwards. */
static void peer_flush(struct peer *peer)
{
    const mach_port_t reply = reply_port();
    struct number_message out = {
        .head = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE),
                 .msgh_size = sizeof(out),
                 .msgh_remote_port = peer->stream,
                 .msgh_local_port = reply,
                 .msgh_id = MESSAGE_FLUSH}};
    struct {
        struct number_message m;
        mach_msg_max_trailer_t trailer;
    } in;
    mach_msg_return_t result;

    (void)mach_msg(&out.head, MACH_SEND_MSG, sizeof(out), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
    for (unsigned waited = 0; waited < SOON; waited += 5) {
        result = mach_msg(&in.m.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(in), reply, 0,
                          MACH_PORT_NULL);
        if (result == MACH_MSG_SUCCESS) {
            break;
        }
        (void)peer_take(peer, 5);
    }
    check(result == MACH_MSG_SUCCESS && in.m.head.msgh_id == MESSAGE_FLUSHED,
          "no answer to a flush");
    while (result == MACH_MSG_SUCCESS && peer->sequence < in.m.number && peer_take(peer, SOON)) {
    }
    (void)mach_port_destruct(mach_task_self(), reply, 0, 0);
}

static void touch(const char *path)
{
    const int fd = open(path, O_CREAT | O_WRONLY, 0666);

    check(fd >= 0, "%s: %s", path, strerror(errno));
    close(fd);
}

/* ---- tests ---- */

static void test_events(mach_port_t to)
{
    static struct peer all, one;

    (void)mkdir(WORK "/a", 0777);
    (void)mkdir(WORK "/b", 0777);
    check(peer_open(&all, to, WORK, 0, 0, SINCE_NOW) == 0, "open");
    check(peer_open(&one, to, WORK "/a", 0, 100000, SINCE_NOW) == 0, "open with a latency");
    touch(WORK "/a/x");
    touch(WORK "/b/x");
    (void)rename(WORK "/b/x", WORK "/a/y");
    (void)mkdir(WORK "/a/new", 0777);
    touch(WORK "/a/new/z");
    (void)unlink(WORK "/a/new/z");
    peer_flush(&all);
    peer_flush(&one);
    check(saw(&all, WORK "/a") && saw(&all, WORK "/b") && saw(&all, WORK "/a/new"), "all saw [%s]",
          all.seen);
    check(saw(&one, WORK "/a") && saw(&one, WORK "/a/new") && !saw(&one, WORK "/b"), "one saw [%s]",
          one.seen);
    check(all.flags == 0 && one.flags == 0, "flags %#x %#x", all.flags, one.flags);
    check(!all.disorder && !one.disorder && all.last_id > all.latest, "the order of the numbers");
    /* A directory that is gone when its turn comes: its files were root's, and so is the client. */
    one.seen[0] = 0;
    touch(WORK "/a/new/z");
    (void)unlink(WORK "/a/new/z");
    (void)rmdir(WORK "/a/new");
    peer_flush(&one);
    check(saw(&one, WORK "/a") && saw(&one, WORK "/a/new"), "after a removal [%s]", one.seen);
    peer_close(&all);
    peer_close(&one);
    printf("fsevents: events: [%s]\n", all.seen);
}

static int by_size(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

    return (x > y) - (x < y);
}

static void test_speed(mach_port_t to)
{
    static struct peer peer;
    static uint64_t took[200];
    const unsigned files = 20000;
    uint64_t began;
    char path[64];

    check(peer_open(&peer, to, WORK "/a", 0, 0, SINCE_NOW) == 0, "open");
    for (unsigned i = 0; i < 200; i++) {
        snprintf(path, sizeof(path), WORK "/a/t%u", i);
        while (peer_take(&peer, 20)) {
        }
        began = now_us();
        check(mkdir(path, 0777) == 0, "%s: %s", path, strerror(errno));
        check(peer_take(&peer, SOON), "no event");
        took[i] = now_us() - began;
    }
    qsort(took, 200, sizeof(took[0]), by_size);
    printf("fsevents: a change to its message: median %llu us, 95%% %llu us, longest %llu us\n",
           took[100], took[190], took[199]);
    began = now_us();
    for (unsigned i = 0; i < files; i++) {
        snprintf(path, sizeof(path), WORK "/a/f%u", i % 500);
        touch(path);
        (void)unlink(path);
    }
    began = now_us() - began;
    peer_flush(&peer);
    printf("fsevents: %u files made and removed in %llu ms; flags %#x, %u batches\n", files,
           began / 1000, peer.flags, peer.batches);
    check((peer.flags & 4) == 0, "the kernel dropped events");
    peer_close(&peer);
}

/* As the user 1001. Its exit status is the number of failures. */
static void user_part(const char *ready, const char *go)
{
    static struct peer peer, late;
    const mach_port_t to = service();
    struct stat st;

    checks = failed = 0;
    check(geteuid() == USER, "uid %u", geteuid());
    check(peer_open(&peer, to, WORK, 0, 0, SINCE_NOW) == 0, "open as a user");
    check(peer_open(&late, to, WORK, CREATE_FILE_EVENTS, 60000000, SINCE_NOW) == 0,
          "open with a latency as a user");
    touch(ready);
    for (unsigned i = 0; i < 2000 && stat(go, &st) != 0; i++) {
        usleep(10000);
    }
    /* The name is that of a directory of root's, which is gone. */
    check(mkdir(WORK "/replaced", 0755) == 0, "mkdir: %s", strerror(errno));
    peer_flush(&late);
    check(strstr(late.seen, "private-name") == NULL, "a name from a replaced directory [%s]",
          late.seen);
    check(saw(&late, WORK "/replaced") && (late.flags & 1) != 0, "late: flags %#x [%s]", late.flags,
          late.seen);
    peer_flush(&peer);
    printf("fsevents: a user saw [%s], flags %#x\n", peer.seen, peer.flags);
    check(saw(&peer, WORK "/open"), "no open directory");
    check(strstr(peer.seen, "secret") == NULL, "a directory of root");
    check(strstr(peer.seen, "hidden") == NULL, "a name below a directory of root");
    printf("fsevents: a directory of the user's second group: %s\n",
           saw(&peer, WORK "/group") ? "seen" : "not seen");
    exit((int)failed);
}

static void test_rights(void)
{
    const gid_t groups[] = {USER, EXTRA_GROUP};
    struct stat st;
    int status = -1;
    pid_t child;

    (void)mkdir(WORK "/open", 0777);
    (void)mkdir(WORK "/secret", 0700);
    (void)mkdir(WORK "/secret/hidden", 0777);
    (void)mkdir(WORK "/group", 0710);
    (void)chown(WORK "/group", 0, EXTRA_GROUP);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        if (setgroups(2, groups) != 0 || setgid(USER) != 0 || setuid(USER) != 0) {
            _exit(99);
        }
        user_part(WORK "/ready", WORK "/go");
    }
    for (unsigned i = 0; i < 2000 && stat(WORK "/ready", &st) != 0; i++) {
        usleep(10000);
    }
    touch(WORK "/open/f");
    touch(WORK "/secret/f");
    touch(WORK "/secret/hidden/f");
    (void)unlink(WORK "/secret/hidden/f");
    (void)rmdir(WORK "/secret/hidden");
    touch(WORK "/group/f");
    (void)mkdir(WORK "/replaced", 0700);
    touch(WORK "/replaced/private-name");
    (void)unlink(WORK "/replaced/private-name");
    (void)rmdir(WORK "/replaced");
    touch(WORK "/go");
    (void)waitpid(child, &status, 0);
    check(status == 0, "the user's part: %#x", (unsigned)status);
}

static void test_stopped(mach_port_t to)
{
    static struct peer stopped, other;
    char path[64];

    check(peer_open(&stopped, to, WORK, 0, 0, SINCE_NOW) == 0, "open");
    check(peer_open(&other, to, WORK, 0, 0, SINCE_NOW) == 0, "open");
    stopped.holds = true;
    for (unsigned i = 0; i < 3000; i++) {
        snprintf(path, sizeof(path), WORK "/b/d%u", i);
        (void)mkdir(path, 0777);
        strlcat(path, "/f", sizeof(path));
        touch(path);
        while (peer_take(&other, 0)) {
        }
    }
    peer_flush(&other);
    check(other.flags == 0, "another client got the flags %#x", other.flags);
    check(peer_take(&stopped, SOON) && !peer_take(&stopped, 300), "more than one batch");
    check(stopped.flags == 0, "flags %#x", stopped.flags);
    stopped.holds = false;
    send_number(&stopped, MESSAGE_ANSWER, stopped.sequence);
    peer_flush(&stopped);
    check(stopped.flags == 3, "a stopped client got the flags %#x", stopped.flags);
    printf("fsevents: a stopped client: %u batches, %u events; the other: %u, %u\n",
           stopped.batches, stopped.count, other.batches, other.count);
    peer_close(&stopped);
    peer_close(&other);
}

static void test_hostile(mach_port_t to)
{
    static struct peer peer;
    static unsigned char junk[WIRE_REQUEST_MAX + 4096];
    struct number_message m = {
        .head = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0), .msgh_remote_port = to}};
    unsigned refused = 0;

    peer_make(&peer);
    arc4random_buf(junk, sizeof(junk));
    for (unsigned i = 0; i < 200; i++) {
        refused += open_raw(&peer, to, junk, arc4random_uniform(sizeof(junk)) + 1) == EINVAL;
    }
    check(refused == 200, "%u of 200 bad requests were refused", refused);
    check(open_raw(&peer, to, junk, 0) == EINVAL, "an empty request");
    /* To the service, and to a stream: numbers, sizes and notes that mean nothing. */
    check(peer_open(&peer, to, WORK "/a", 0, 0, SINCE_NOW) == 0, "open");
    for (unsigned i = 0; i < 2000; i++) {
        m.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
        m.head.msgh_remote_port = i % 2 == 0 ? to : peer.stream;
        m.head.msgh_id = (mach_msg_id_t)(i % 3 == 0 ? MESSAGE_OPEN + i % 7 : 64 + i % 5);
        if (m.head.msgh_id == MACH_NOTIFY_NO_SENDERS) {
            continue;
        }
        m.head.msgh_size = (mach_msg_size_t)(sizeof(m.head) + 4 * (i % 3));
        m.number = i;
        check(mach_msg(&m.head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, m.head.msgh_size, 0,
                       MACH_PORT_NULL, SOON, MACH_PORT_NULL) == MACH_MSG_SUCCESS,
              "send");
    }
    touch(WORK "/a/after");
    peer_flush(&peer);
    check(saw(&peer, WORK "/a"), "nothing after bad messages");
    peer_close(&peer);

    /* More streams than a user may have, one after the other: each ends with its client. */
    for (unsigned i = 0; i < 700; i++) {
        const int error = peer_open(&peer, to, WORK, 0, 0, SINCE_NOW);

        if (error != 0) {
            check(false, "stream %u: %d", i, error);
            break;
        }
        peer_close(&peer);
    }
}

static void test_history(mach_port_t to)
{
    static struct peer peer;

    check(peer_open(&peer, to, WORK "/a", 0, 0, 5) == 0, "open with an old number");
    check(peer_take(&peer, SOON) && peer.flags == 0x11 && peer.count == 2, "flags %#x, %u events",
          peer.flags, peer.count);
    peer_close(&peer);
}

static void test_restart(uint64_t latest)
{
    char *kill_it[] = {"launchctl", "kill", "SIGKILL", "system/org.graphyx.fseventsd", NULL};
    static struct peer peer;
    int status = -1;
    pid_t child;

    if (posix_spawn(&child, "/bin/launchctl", NULL, NULL, kill_it, NULL) == 0) {
        (void)waitpid(child, &status, 0);
    }
    check(status == 0, "launchctl: %#x", (unsigned)status);
    check(peer_open(&peer, service(), WORK, 0, 0, SINCE_NOW) == 0, "open after a restart");
    check(peer.latest > latest, "the numbers went back: %llu, %llu", latest, peer.latest);
    touch(WORK "/a/again");
    check(peer_take(&peer, SOON) && saw(&peer, WORK "/a"), "no event after a restart");
}

static void mount_memory(char *where)
{
    char *mount[] = {"mount_tmpfs", where, NULL};
    int status = -1;
    pid_t child;

    if (posix_spawn(&child, "/sbin/mount_tmpfs", NULL, NULL, mount, NULL) == 0) {
        (void)waitpid(child, &status, 0);
    }
    check(status == 0, "mount_tmpfs %s: %#x", where, (unsigned)status);
}

static void test_library(void)
{
    char *program[] = {"fsevents-library", NULL};
    int status = -1;
    pid_t child;

    if (posix_spawn(&child, "/bin/fsevents-library", NULL, NULL, program, NULL) == 0) {
        (void)waitpid(child, &status, 0);
    }
    check(status == 0, "the library's part: %#x", (unsigned)status);
}

int main(void)
{
    static struct peer peer;
    struct stat st;
    mach_port_t to;

    setvbuf(stdout, NULL, _IOLBF, 0);
    mount_memory(WORK);
    mount_memory("/private/var/db");
    (void)chmod(WORK, 01777);
    to = service();
    test_events(to);
    check(stat(SAVED, &st) == 0 && st.st_uid == 0 && (st.st_mode & 022) == 0 && st.st_size == 24,
          "the numbers are not on the disk");
    test_history(to);
    test_rights();
    test_speed(to);
    test_stopped(to);
    test_hostile(to);
    check(peer_open(&peer, to, WORK, 0, 0, SINCE_NOW) == 0, "open");
    test_restart(peer.latest);
    test_library();
    printf("fsevents: %u checks, %u failed\n", checks, failed);
    printf("fsevents: done\n");
    return failed == 0 ? 0 : 1;
}
