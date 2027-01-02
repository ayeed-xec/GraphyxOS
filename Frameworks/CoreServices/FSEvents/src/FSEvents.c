/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The stream object (Docs/spec/coreservices.md, "File events"). Each has one port, to which the
 * daemon sends its batches and the kernel the word that the daemon is gone; a run loop, a
 * dispatch queue and FlushSync take messages from it alike. The daemon sends the next batch after
 * the answer to the last, so the callback runs for one batch at a time.
 *
 * A start has a number, its session. A message of another session is late, and is dropped.
 */

#include <CoreServices/CoreServices.h> /* the way to the headers of a part */

#include "port.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EXCLUDED_MAX 8 /* by the documentation */
#define OPEN_TRIES 3   /* when the daemon ends while it is asked */
#define OURS (kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagUseExtendedData)

/* A callback that runs. A flush from inside it answers its batch, or the next would never come. */
struct delivery {
    struct delivery *next;
    pthread_t thread;
    uint64_t session, sequence;
    bool answered;
};

struct __FSEventStream {
    atomic_int references;
    CFAllocatorRef allocator;
    FSEventStreamCallback callback;
    FSEventStreamContext context;
    CFArrayRef paths;             /* as they were given */
    struct wire_request *request; /* of the next start */
    size_t request_length;
    FSEventStreamCreateFlags flags;
    CFTimeInterval latency;
    mach_port_t events;

    pthread_mutex_t lock; /* for what follows; never held while the callback runs */
    pthread_cond_t moved; /* stream, session or answered */
    CFRunLoopSourceRef source;
    dispatch_source_t queue_source;
    bool started;
    bool hide_done;     /* the program had its HistoryDone, or asked for no history */
    mach_port_t stream; /* the daemon's; MACH_PORT_NULL until it has answered */
    uint64_t session;
    unsigned opens;    /* that were sent: so many rights to the port were made */
    unsigned watched;  /* the value of opens whose right the daemon has to keep */
    uint64_t answered; /* the last batch of the session that is dealt with */
    uint64_t resume;   /* a start after this one goes on from here */
    FSEventStreamEventId since;
    struct delivery *deliveries;
    unsigned excluded;
    char *exclusions[EXCLUDED_MAX];
};

/* ---- paths ---- */

/*
 * The name that the kernel uses in its events: absolute and without symbolic links. The part of a
 * path that does not exist is kept as it is. Allocated.
 */
static char *real_name(CFTypeRef path)
{
    char given[PATH_MAX], name[PATH_MAX], found[PATH_MAX];
    size_t length, keep;

    if (CFGetTypeID(path) != CFStringGetTypeID() ||
        !CFStringGetFileSystemRepresentation(path, given, sizeof(given)) || given[0] == 0) {
        return NULL;
    }
    name[0] = 0;
    if (given[0] != '/' &&
        (getcwd(name, sizeof(name)) == NULL || strlcat(name, "/", sizeof(name)) >= sizeof(name))) {
        return NULL;
    }
    if (strlcat(name, given, sizeof(name)) >= sizeof(name)) {
        return NULL;
    }
    length = strlen(name);
    while (length > 1 && name[length - 1] == '/') {
        name[--length] = 0;
    }
    keep = length;
    for (;;) {
        const char cut = name[keep];

        name[keep] = 0;
        if (realpath(keep == 0 ? "/" : name, found) != NULL) {
            name[keep] = cut;
            break;
        }
        name[keep] = cut;
        if (keep == 0) {
            return NULL;
        }
        do {
            keep--;
        } while (keep > 0 && name[keep] != '/');
    }
    if (name[keep] != 0) {
        if (strcmp(found, "/") == 0) {
            found[0] = 0;
        }
        if (strlcat(found, name + keep, sizeof(found)) >= sizeof(found)) {
            return NULL;
        }
    }
    return strdup(found);
}

static bool is_inside(const char *path, const char *directory)
{
    const size_t length = strlen(directory);

    return strncmp(path, directory, length) == 0 &&
           (path[length] == 0 || path[length] == '/' || length == 1);
}

static bool is_excluded(const struct __FSEventStream *stream, const char *path)
{
    for (unsigned i = 0; i < stream->excluded; i++) {
        if (is_inside(path, stream->exclusions[i])) {
            return true;
        }
    }
    return false;
}

/* ---- the connection ---- */

static uint64_t microseconds(CFTimeInterval latency)
{
    /* Written so that a NaN gives 0. */
    return latency > 0 ? (latency < 1e9 ? (uint64_t)(latency * 1e6) : (uint64_t)1e15) : 0;
}

/* The lock is held. What is on its way from the session before means nothing from here on. */
static void new_session(struct __FSEventStream *stream)
{
    if (stream->stream != MACH_PORT_NULL) {
        (void)mach_port_deallocate(mach_task_self(), stream->stream);
        stream->stream = MACH_PORT_NULL;
    }
    stream->session++;
    stream->watched = 0;
    stream->answered = 0;
    (void)pthread_cond_broadcast(&stream->moved);
}

/* The lock is held. */
static bool ask_to_open(struct __FSEventStream *stream, mach_port_t reply)
{
    stream->request->session = stream->session;
    stream->request->since = stream->resume;
    if (!send_open(stream->events, reply, stream->request, stream->request_length)) {
        return false;
    }
    stream->opens++;
    return true;
}

/* The lock is held. */
static void watch(struct __FSEventStream *stream)
{
    stream->watched = stream->opens;
    ask_for_end(stream->events);
}

/* Takes the right out of the message when the session is still wanted. The lock is held. */
static bool opened(struct __FSEventStream *stream, struct opened_message *message)
{
    if (message->error != 0 || message->session != stream->session || !stream->started ||
        message->stream.name == MACH_PORT_NULL || message->stream.name == MACH_PORT_DEAD) {
        return false;
    }
    stream->stream = message->stream.name;
    message->stream.name = MACH_PORT_NULL;
    if (stream->resume == kFSEventStreamEventIdSinceNow) {
        stream->resume = message->latest;
    }
    if (stream->watched != stream->opens) { /* a start, which had its own way to know until now */
        watch(stream);
    }
    (void)pthread_cond_broadcast(&stream->moved);
    return true;
}

/*
 * The daemon ended, and launchd starts it again for our request. Its answer comes to the port of
 * the events, as a run loop must not wait for a program to start. The daemon sees from the number
 * of the last event that some may be missing, and says so to the program.
 */
static void reconnect(struct __FSEventStream *stream)
{
    new_session(stream);
    if (ask_to_open(stream, MACH_PORT_NULL)) {
        watch(stream);
    }
}

/* ---- delivery ---- */

static CFStringRef make_string(const char *path)
{
    return CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, path);
}

/* A name that is no text is told as a change somewhere in the nearest directory whose name is. */
static CFStringRef path_string(const char *path, FSEventStreamEventFlags *flags)
{
    CFStringRef string = make_string(path);
    char shorter[PATH_MAX];

    if (string != NULL) {
        return string;
    }
    (void)strlcpy(shorter, path, sizeof(shorter));
    do {
        char *const slash = strrchr(shorter, '/');

        if (slash == NULL || slash == shorter) {
            string = CFRetain(CFSTR("/"));
        }
        else {
            *slash = 0;
            string = make_string(shorter);
        }
    } while (string == NULL);
    *flags |= kFSEventStreamEventFlagMustScanSubDirs;
    return string;
}

static CFTypeRef path_object(const struct __FSEventStream *stream, const char *path, uint64_t ino,
                             FSEventStreamEventFlags *flags)
{
    const CFStringRef string = path_string(path, flags);
    CFMutableDictionaryRef data;

    if ((stream->flags & kFSEventStreamCreateFlagUseExtendedData) == 0) {
        return string;
    }
    data = CFDictionaryCreateMutable(kCFAllocatorDefault, 2, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(data, kFSEventStreamEventExtendedDataPathKey, string);
    CFRelease(string);
    if (ino != 0) {
        const CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &ino);

        CFDictionarySetValue(data, kFSEventStreamEventExtendedFileIDKey, number);
        CFRelease(number);
    }
    return data;
}

/* The lock is held. */
static void answer(struct __FSEventStream *stream, struct delivery *delivery)
{
    if (delivery->answered || delivery->session != stream->session) {
        return;
    }
    delivery->answered = true;
    (void)send_number(stream->stream, MESSAGE_ANSWER, delivery->sequence, MACH_PORT_NULL);
    stream->answered = delivery->sequence;
    (void)pthread_cond_broadcast(&stream->moved);
}

static void call_back(struct __FSEventStream *stream, size_t count, const char **paths,
                      const uint64_t *inos, FSEventStreamEventFlags *flags,
                      const FSEventStreamEventId *ids)
{
    CFMutableArrayRef array;

    if ((stream->flags & kFSEventStreamCreateFlagUseCFTypes) == 0) {
        stream->callback(stream, stream->context.info, count, paths, flags, ids);
        return;
    }
    array = CFArrayCreateMutable(kCFAllocatorDefault, (CFIndex)count, &kCFTypeArrayCallBacks);
    for (size_t i = 0; i < count; i++) {
        const CFTypeRef object = path_object(stream, paths[i], inos[i], &flags[i]);

        CFArrayAppendValue(array, object);
        CFRelease(object);
    }
    stream->callback(stream, stream->context.info, count, array, flags, ids);
    CFRelease(array);
}

static void handle_batch(struct __FSEventStream *stream, const struct batch_message *message)
{
    struct delivery delivery = {.thread = pthread_self()}, **link;
    struct batch_reader reader;
    struct wire_batch head;
    struct wire_event event;
    FSEventStreamEventFlags *flags;
    FSEventStreamEventId *ids, highest = 0;
    const char **paths, *path;
    uint64_t *inos;
    char *text;
    size_t count = 0;
    void *memory;

    if (!batch_open(&reader, message->batch.address, message->batch.size, &head)) {
        return;
    }
    /* The paths of the batch, each with one byte more, are shorter than the batch. */
    memory = malloc(head.count * (sizeof(*ids) + sizeof(*inos) + sizeof(*paths) + sizeof(*flags)) +
                    message->batch.size);
    if (memory == NULL) {
        abort(); /* as CoreFoundation does */
    }
    ids = memory;
    inos = ids + head.count;
    paths = (const char **)(inos + head.count);
    flags = (FSEventStreamEventFlags *)(paths + head.count);
    text = (char *)(flags + head.count);

    (void)pthread_mutex_lock(&stream->lock);
    /* Another thread may have the message before this one still in its hands. */
    while (stream->started && head.session == stream->session && stream->stream == MACH_PORT_NULL) {
        (void)pthread_cond_wait(&stream->moved, &stream->lock);
    }
    if (!stream->started || head.session != stream->session) {
        (void)pthread_mutex_unlock(&stream->lock);
        free(memory);
        return;
    }
    while (batch_next(&reader, &event, &path)) {
        stream->resume = event.id > stream->resume ? event.id : stream->resume;
        if ((event.flags & kFSEventStreamEventFlagHistoryDone) != 0) {
            if (stream->hide_done) {
                continue;
            }
            stream->hide_done = true;
        }
        else if ((event.flags & kFSEventStreamEventFlagRootChanged) == 0 &&
                 is_excluded(stream, path)) {
            continue;
        }
        if ((stream->flags & kFSEventStreamCreateFlagFileEvents) == 0 && event.id != 0 &&
            event.path_bytes > 2) {
            /* As on macOS (probe R481), the path of a directory ends with a slash. */
            memcpy(text, path, event.path_bytes - 1);
            path = text;
            text += event.path_bytes - 1;
            *text++ = '/';
            *text++ = 0;
        }
        highest = event.id > highest ? event.id : highest;
        ids[count] = event.id;
        inos[count] = event.ino;
        flags[count] = event.flags;
        paths[count++] = path;
    }
    delivery.session = head.session;
    delivery.sequence = head.sequence;
    delivery.next = stream->deliveries;
    stream->deliveries = &delivery;
    if (count > 0) {
        if (highest != 0) { /* that a root changed has no number */
            stream->since = highest;
        }
        (void)pthread_mutex_unlock(&stream->lock);
        call_back(stream, count, paths, inos, flags, ids);
        (void)pthread_mutex_lock(&stream->lock);
    }
    answer(stream, &delivery);
    for (link = &stream->deliveries; *link != &delivery; link = &(*link)->next) {
    }
    *link = delivery.next;
    (void)pthread_mutex_unlock(&stream->lock);
    free(memory);
}

/* One message from the port of the events, whoever took it. */
static void handle(struct __FSEventStream *stream, mach_msg_header_t *message)
{
    union inbox *const in = (union inbox *)message;

    FSEventStreamRetain(stream); /* the callback may let go of it */
    switch (message->msgh_id) {
    case MESSAGE_BATCH:
        handle_batch(stream, &in->batch);
        break;
    case MESSAGE_OPENED:
        (void)pthread_mutex_lock(&stream->lock);
        if (!opened(stream, &in->opened) && in->opened.session == stream->session) {
            stream->watched = 0; /* it was refused, and would be again */
        }
        (void)pthread_mutex_unlock(&stream->lock);
        break;
    case MACH_NOTIFY_NO_SENDERS: /* the daemon ended, unless it is about a start before */
        (void)pthread_mutex_lock(&stream->lock);
        if (stream->started && in->gone.not_count == stream->watched) {
            reconnect(stream);
        }
        (void)pthread_mutex_unlock(&stream->lock);
        break;
    default:
        break;
    }
    mach_msg_destroy(message);
    FSEventStreamRelease(stream);
}

/* ---- scheduling ---- */

static mach_port_t source_port(void *info)
{
    return ((struct __FSEventStream *)info)->events;
}

static void *source_perform(void *message, CFIndex size, CFAllocatorRef allocator, void *info)
{
    (void)size;
    (void)allocator;
    handle(info, message);
    return NULL;
}

static void queue_perform(void *info)
{
    struct __FSEventStream *const stream = info;
    union inbox in;

    if (port_take(stream->events, &in, 0)) {
        handle(stream, &in.head);
    }
}

static void queue_ended(void *info)
{
    FSEventStreamRelease(info);
}

void FSEventStreamScheduleWithRunLoop(FSEventStreamRef stream, CFRunLoopRef loop, CFStringRef mode)
{
    if (stream->source == NULL) {
        CFRunLoopSourceContext1 context = {
            .version = 1, .info = stream, .getPort = source_port, .perform = source_perform};

        stream->source =
            CFRunLoopSourceCreate(stream->allocator, 0, (CFRunLoopSourceContext *)(void *)&context);
    }
    CFRunLoopAddSource(loop, stream->source, mode);
}

void FSEventStreamUnscheduleFromRunLoop(FSEventStreamRef stream, CFRunLoopRef loop,
                                        CFStringRef mode)
{
    if (stream->source != NULL) {
        CFRunLoopRemoveSource(loop, stream->source, mode);
    }
}

void FSEventStreamSetDispatchQueue(FSEventStreamRef stream, dispatch_queue_t queue)
{
    if (stream->queue_source != NULL) {
        dispatch_source_cancel(stream->queue_source);
        dispatch_release(stream->queue_source);
        stream->queue_source = NULL;
    }
    if (queue == NULL) {
        return;
    }
    stream->queue_source =
        dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, stream->events, 0, queue);
    if (stream->queue_source == NULL) {
        return;
    }
    FSEventStreamRetain(stream); /* the port has to outlive the source */
    dispatch_set_context(stream->queue_source, stream);
    dispatch_source_set_event_handler_f(stream->queue_source, queue_perform);
    dispatch_source_set_cancel_handler_f(stream->queue_source, queue_ended);
    dispatch_activate(stream->queue_source);
}

void FSEventStreamInvalidate(FSEventStreamRef stream)
{
    FSEventStreamSetDispatchQueue(stream, NULL);
    if (stream->source != NULL) {
        CFRunLoopSourceInvalidate(stream->source);
        CFRelease(stream->source);
        stream->source = NULL;
    }
}

/* ---- start, stop, flush ---- */

Boolean FSEventStreamStart(FSEventStreamRef stream)
{
    bool good = false;

    (void)pthread_mutex_lock(&stream->lock);
    if (stream->started || (stream->source == NULL && stream->queue_source == NULL)) {
        (void)pthread_mutex_unlock(&stream->lock);
        return false;
    }
    stream->started = true;
    stream->hide_done = stream->resume == kFSEventStreamEventIdSinceNow;
    for (unsigned i = 0, again = 1; i < OPEN_TRIES && again && !good; i++) {
        const mach_port_t reply = reply_make();
        uint64_t session;
        union inbox in;
        bool came;

        again = 0;
        new_session(stream);
        session = stream->session;
        if (ask_to_open(stream, reply)) {
            (void)pthread_mutex_unlock(&stream->lock);
            came = port_take(reply, &in, FOREVER);
            (void)pthread_mutex_lock(&stream->lock);
            if (came) {
                again = in.head.msgh_id == MACH_NOTIFY_SEND_ONCE && session == stream->session;
                good = in.head.msgh_id == MESSAGE_OPENED && opened(stream, &in.opened);
                mach_msg_destroy(&in.head);
            }
        }
        port_end(reply);
    }
    if (!good) {
        stream->started = false;
        new_session(stream);
    }
    (void)pthread_mutex_unlock(&stream->lock);
    return good;
}

void FSEventStreamStop(FSEventStreamRef stream)
{
    (void)pthread_mutex_lock(&stream->lock);
    if (stream->started) {
        stream->started = false;
        new_session(stream);
    }
    (void)pthread_mutex_unlock(&stream->lock);
}

/* The lock is held. */
static void answer_own(struct __FSEventStream *stream)
{
    for (struct delivery *d = stream->deliveries; d != NULL; d = d->next) {
        if (pthread_equal(d->thread, pthread_self())) {
            answer(stream, d);
        }
    }
}

FSEventStreamEventId FSEventStreamFlushAsync(FSEventStreamRef stream)
{
    mach_port_t to;
    uint64_t latest = 0;

    (void)pthread_mutex_lock(&stream->lock);
    to = stream->stream;
    if (to != MACH_PORT_NULL &&
        mach_port_mod_refs(mach_task_self(), to, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
        to = MACH_PORT_NULL;
    }
    (void)pthread_mutex_unlock(&stream->lock);
    if (to != MACH_PORT_NULL) {
        (void)ask_number(to, MESSAGE_PUSH, &latest);
        (void)mach_port_deallocate(mach_task_self(), to);
    }
    return latest;
}

/* Waits until the daemon says which batch is the last one. False: there is nothing to wait for. */
static bool flush_sent(struct __FSEventStream *stream, mach_port_t reply, mach_port_t both,
                       uint64_t *session, uint64_t *last)
{
    for (;;) {
        union inbox in;
        bool sent;

        (void)pthread_mutex_lock(&stream->lock);
        *session = stream->session;
        sent = stream->stream != MACH_PORT_NULL &&
               send_number(stream->stream, MESSAGE_FLUSH, 0, reply);
        (void)pthread_mutex_unlock(&stream->lock);
        if (!sent) {
            return false;
        }
        for (;;) {
            if (!port_take(both, &in, FOREVER)) {
                return false;
            }
            if (in.head.msgh_local_port == reply) {
                break;
            }
            handle(stream, &in.head);
        }
        if (in.head.msgh_id == MESSAGE_FLUSHED) {
            *last = in.number.number;
            return true;
        }
        /* Too many others wait for a flush, or the daemon is gone, which the next turn finds. */
    }
}

void FSEventStreamFlushSync(FSEventStreamRef stream)
{
    const mach_port_t task = mach_task_self(), reply = reply_make();
    mach_port_t both = MACH_PORT_NULL;
    uint64_t session, last;
    union inbox in;

    FSEventStreamRetain(stream);
    (void)pthread_mutex_lock(&stream->lock);
    answer_own(stream);
    (void)pthread_mutex_unlock(&stream->lock);
    if (mach_port_allocate(task, MACH_PORT_RIGHT_PORT_SET, &both) != KERN_SUCCESS ||
        mach_port_insert_member(task, reply, both) != KERN_SUCCESS ||
        mach_port_insert_member(task, stream->events, both) != KERN_SUCCESS) {
        abort();
    }
    if (flush_sent(stream, reply, both, &session, &last)) {
        /* What is not in the queue is with another thread, which says when it is done. */
        while (port_take(stream->events, &in, 0)) {
            handle(stream, &in.head);
        }
        (void)pthread_mutex_lock(&stream->lock);
        while (stream->session == session && stream->answered < last) {
            (void)pthread_cond_wait(&stream->moved, &stream->lock);
        }
        (void)pthread_mutex_unlock(&stream->lock);
    }
    (void)mach_port_mod_refs(task, both, MACH_PORT_RIGHT_PORT_SET, -1);
    port_end(reply);
    FSEventStreamRelease(stream);
}

/* ---- the object ---- */

/* The request holds the paths as the kernel names them. */
static bool make_request(struct __FSEventStream *stream, CFArrayRef paths)
{
    const CFIndex count = CFArrayGetCount(paths);
    size_t used = sizeof(struct wire_request);
    unsigned char *bytes;

    if (count < 1 || count > WIRE_PATHS_MAX) {
        return false;
    }
    bytes = calloc(1, WIRE_REQUEST_MAX);
    if (bytes == NULL) {
        return false;
    }
    stream->request = (struct wire_request *)(void *)bytes;
    for (CFIndex i = 0; i < count; i++) {
        char *const name = real_name(CFArrayGetValueAtIndex(paths, i));
        const size_t length = name == NULL ? 0 : strlen(name) + 1;

        if (length == 0 || length > WIRE_REQUEST_MAX - used) {
            free(name);
            return false;
        }
        memcpy(bytes + used, name, length);
        used += length;
        free(name);
    }
    *stream->request = (struct wire_request){
        .version = WIRE_VERSION,
        .create_flags = stream->flags & ~(FSEventStreamCreateFlags)OURS,
        .latency = microseconds(stream->latency),
        .path_count = (uint32_t)count,
        .path_bytes = (uint32_t)(used - sizeof(struct wire_request)),
    };
    stream->request_length = used;
    bytes = realloc(bytes, used);
    if (bytes != NULL) {
        stream->request = (struct wire_request *)(void *)bytes;
    }
    return true;
}

FSEventStreamRef FSEventStreamCreate(CFAllocatorRef allocator, FSEventStreamCallback callback,
                                     FSEventStreamContext *context, CFArrayRef paths,
                                     FSEventStreamEventId since, CFTimeInterval latency,
                                     FSEventStreamCreateFlags flags)
{
    struct __FSEventStream *stream;

    if (callback == NULL || paths == NULL ||
        (flags & OURS) == kFSEventStreamCreateFlagUseExtendedData) {
        return NULL;
    }
    stream = calloc(1, sizeof(*stream));
    if (stream == NULL) {
        return NULL;
    }
    atomic_init(&stream->references, 1);
    (void)pthread_mutex_init(&stream->lock, NULL);
    (void)pthread_cond_init(&stream->moved, NULL);
    stream->allocator = allocator == NULL ? NULL : CFRetain(allocator);
    stream->callback = callback;
    stream->flags = flags;
    stream->latency = latency;
    stream->since = stream->resume = since;
    stream->events = port_make();
    if (!make_request(stream, paths)) {
        FSEventStreamRelease(stream);
        return NULL;
    }
    stream->paths = CFArrayCreateCopy(allocator, paths);
    if (context != NULL) {
        stream->context = *context;
        if (context->retain != NULL) {
            stream->context.info = (void *)(uintptr_t)context->retain(context->info);
        }
    }
    return stream;
}

void FSEventStreamRetain(FSEventStreamRef stream)
{
    (void)atomic_fetch_add_explicit(&stream->references, 1, memory_order_relaxed);
}

void FSEventStreamRelease(FSEventStreamRef stream)
{
    if (atomic_fetch_sub_explicit(&stream->references, 1, memory_order_acq_rel) != 1) {
        return;
    }
    if (stream->source != NULL) {
        CFRunLoopSourceInvalidate(stream->source);
        CFRelease(stream->source);
    }
    FSEventStreamStop(stream);
    port_end(stream->events);
    if (stream->context.release != NULL) {
        stream->context.release(stream->context.info);
    }
    if (stream->paths != NULL) {
        CFRelease(stream->paths);
    }
    for (unsigned i = 0; i < stream->excluded; i++) {
        free(stream->exclusions[i]);
    }
    free(stream->request);
    (void)pthread_cond_destroy(&stream->moved);
    (void)pthread_mutex_destroy(&stream->lock);
    if (stream->allocator != NULL) {
        CFRelease(stream->allocator);
    }
    free(stream);
}

Boolean FSEventStreamSetExclusionPaths(FSEventStreamRef stream, CFArrayRef paths)
{
    const CFIndex count = CFArrayGetCount(paths);
    char *names[EXCLUDED_MAX] = {NULL};
    bool good = count <= EXCLUDED_MAX;

    for (CFIndex i = 0; good && i < count; i++) {
        names[i] = real_name(CFArrayGetValueAtIndex(paths, i));
        good = names[i] != NULL;
    }
    if (good) {
        (void)pthread_mutex_lock(&stream->lock);
        for (unsigned i = 0; i < EXCLUDED_MAX; i++) {
            char *const before = stream->exclusions[i];

            stream->exclusions[i] = names[i];
            names[i] = before;
        }
        stream->excluded = (unsigned)count;
        (void)pthread_mutex_unlock(&stream->lock);
    }
    for (unsigned i = 0; i < EXCLUDED_MAX; i++) {
        free(names[i]);
    }
    return good;
}

FSEventStreamEventId FSEventStreamGetLatestEventId(ConstFSEventStreamRef constant)
{
    struct __FSEventStream *const stream = (struct __FSEventStream *)(uintptr_t)constant;
    FSEventStreamEventId since;

    (void)pthread_mutex_lock(&stream->lock);
    since = stream->since;
    (void)pthread_mutex_unlock(&stream->lock);
    return since;
}

/* 0 for a stream that was not made for one device. */
dev_t FSEventStreamGetDeviceBeingWatched(ConstFSEventStreamRef stream)
{
    (void)stream;
    return 0;
}

CFArrayRef FSEventStreamCopyPathsBeingWatched(ConstFSEventStreamRef stream)
{
    return CFRetain(stream->paths);
}

CFStringRef FSEventStreamCopyDescription(ConstFSEventStreamRef stream)
{
    return CFStringCreateWithFormat(
        kCFAllocatorDefault, NULL,
        CFSTR("FSEventStream %p: latestEventId = %llu, latency = %g, flags = 0x%08x, paths = %@"),
        (const void *)stream, FSEventStreamGetLatestEventId(stream), stream->latency,
        (unsigned)stream->flags, stream->paths);
}

void FSEventStreamShow(ConstFSEventStreamRef stream)
{
    const CFStringRef text = FSEventStreamCopyDescription(stream);

    CFShow(text);
    CFRelease(text);
}

/* ---- the system's events ---- */

FSEventStreamEventId FSEventsGetCurrentEventId(void)
{
    uint64_t latest = 0;

    for (unsigned i = 0; i < OPEN_TRIES; i++) {
        const mach_port_t service = service_find();
        bool good;

        if (service == MACH_PORT_NULL) {
            break;
        }
        good = ask_number(service, MESSAGE_CURRENT, &latest);
        (void)mach_port_deallocate(mach_task_self(), service);
        if (good) {
            break;
        }
    }
    return latest;
}

/* No device has a history yet (phase C2), so no number of an event means anything later. */
CFUUIDRef FSEventsCopyUUIDForDevice(dev_t device)
{
    (void)device;
    return NULL;
}
