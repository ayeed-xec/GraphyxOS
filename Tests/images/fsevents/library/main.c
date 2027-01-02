/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * FSEvents as a program uses it: through CoreServices.framework and its public header. main.c
 * starts it after its own tests, as root. Its exit status is 0 when all is well.
 */

#include <CoreServices/CoreServices.h>

#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define WORK "/private/tmp/library"
#define GIVEN "/tmp/library" /* /tmp is a link */
#define NOW kFSEventStreamEventIdSinceNow
/* The kernel keeps an event for 10 ms, and it counts as one from after a start in that time. */
#define HELD 200000
#define LONGEST 240 /* seconds for one test on an emulated machine */

static unsigned checks, failed;

static void check(bool good, const char *format, ...)
{
    va_list arguments;

    checks++;
    if (good) {
        return;
    }
    failed++;
    printf("fsevents: library: failed: ");
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    printf("\n");
}

enum form { FORM_C, FORM_CF, FORM_EXTENDED };

struct seen {
    pthread_mutex_t lock;
    enum form form;
    unsigned calls, events, retained, released;
    FSEventStreamEventFlags flags;
    FSEventStreamEventId highest;
    bool disorder, wrong_latest, overlap, inside;
    unsigned sleep_ms;
    unsigned flush_inside; /* so many times */
    bool end_inside;
    pthread_t thread;
    char paths[4096]; /* each once, between spaces */
};

static void seen_make(struct seen *seen)
{
    memset(seen, 0, sizeof(*seen));
    (void)pthread_mutex_init(&seen->lock, NULL);
}

static bool saw(struct seen *seen, const char *path)
{
    char word[1100];
    bool good;

    snprintf(word, sizeof(word), " %s ", path);
    (void)pthread_mutex_lock(&seen->lock);
    good = strstr(seen->paths, word) != NULL;
    (void)pthread_mutex_unlock(&seen->lock);
    return good;
}

static void touch(const char *path)
{
    const int fd = open(path, O_CREAT | O_WRONLY, 0666);

    check(fd >= 0, "%s: %s", path, strerror(errno));
    close(fd);
}

static void called(ConstFSEventStreamRef stream, void *info, size_t count, void *paths,
                   const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids)
{
    struct seen *const seen = info;
    FSEventStreamEventId highest = 0;
    bool flush = false, end;

    (void)pthread_mutex_lock(&seen->lock);
    seen->overlap |= seen->inside && seen->flush_inside == 0;
    seen->inside = true;
    seen->thread = pthread_self();
    seen->calls++;
    for (size_t i = 0; i < count; i++) {
        char path[1024] = "", word[1100];

        if (seen->form == FORM_C) {
            strlcpy(path, ((char **)paths)[i], sizeof(path));
        }
        else {
            CFTypeRef item = CFArrayGetValueAtIndex(paths, (CFIndex)i);

            if (seen->form == FORM_EXTENDED) {
                item = CFDictionaryGetValue(item, kFSEventStreamEventExtendedDataPathKey);
            }
            CFStringGetFileSystemRepresentation(item, path, sizeof(path));
        }
        seen->events++;
        seen->flags |= flags[i];
        seen->disorder |= ids[i] < seen->highest;
        highest = ids[i] > highest ? ids[i] : highest;
        snprintf(word, sizeof(word), " %s ", path);
        if (strstr(seen->paths, word) == NULL) {
            strlcat(seen->paths, word, sizeof(seen->paths));
        }
    }
    seen->highest = highest;
    seen->wrong_latest |= FSEventStreamGetLatestEventId(stream) != highest;
    if (seen->flush_inside > 0) {
        seen->flush_inside--;
        flush = true;
    }
    end = seen->end_inside;
    seen->end_inside = false;
    (void)pthread_mutex_unlock(&seen->lock);
    if (seen->sleep_ms > 0) {
        usleep(seen->sleep_ms * 1000);
    }
    if (flush) {
        touch(WORK "/a/nested");
        FSEventStreamFlushSync((FSEventStreamRef)(uintptr_t)stream);
    }
    if (end) {
        FSEventStreamRef own = (FSEventStreamRef)(uintptr_t)stream;

        FSEventStreamStop(own);
        FSEventStreamInvalidate(own);
        FSEventStreamRelease(own);
    }
    (void)pthread_mutex_lock(&seen->lock);
    seen->inside = false;
    (void)pthread_mutex_unlock(&seen->lock);
}

static const void *retained(const void *info)
{
    ((struct seen *)(uintptr_t)info)->retained++;
    return info;
}

static void released(const void *info)
{
    ((struct seen *)(uintptr_t)info)->released++;
}

static FSEventStreamRef make(struct seen *seen, const char *path, FSEventStreamEventId since,
                             CFTimeInterval latency, FSEventStreamCreateFlags flags)
{
    FSEventStreamContext context = {0, seen, retained, released, NULL};
    const CFStringRef string = CFStringCreateWithFileSystemRepresentation(NULL, path);
    const void *values[] = {string};
    const CFArrayRef paths = CFArrayCreate(NULL, values, 1, &kCFTypeArrayCallBacks);
    FSEventStreamRef stream;

    seen->form = (flags & kFSEventStreamCreateFlagUseExtendedData) != 0 ? FORM_EXTENDED
                 : (flags & kFSEventStreamCreateFlagUseCFTypes) != 0    ? FORM_CF
                                                                        : FORM_C;
    stream = FSEventStreamCreate(NULL, called, &context, paths, since, latency, flags);
    check(stream != NULL, "%s: no stream", path);
    CFRelease(paths);
    CFRelease(string);
    return stream;
}

static void finish(FSEventStreamRef stream)
{
    FSEventStreamStop(stream);
    FSEventStreamInvalidate(stream);
    FSEventStreamRelease(stream);
}

static dispatch_queue_t queue;

static void nothing(void *context)
{
    (void)context;
}

static void test_queue(FSEventStreamCreateFlags flags)
{
    static struct seen seen;
    FSEventStreamRef stream;
    FSEventStreamEventId before = FSEventsGetCurrentEventId(), pushed;

    (void)unlink(WORK "/a/1");
    (void)unlink(WORK "/a/2");
    (void)unlink(WORK "/b/1");
    (void)unlink(WORK "/c/1");
    usleep(HELD);
    seen_make(&seen);
    stream = make(&seen, GIVEN, NOW, 60, flags);
    check(!FSEventStreamStart(stream), "a stream without a queue has started");
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start");
    check(!FSEventStreamStart(stream), "a stream has started twice");
    check(FSEventStreamGetLatestEventId(stream) == NOW, "a number before any event");
    check(FSEventStreamFlushAsync(stream) == 0, "a number of no event");
    touch(WORK "/a/1");
    touch(WORK "/b/1");
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/a") && saw(&seen, WORK "/b"), "flags %#x: saw [%s]", flags, seen.paths);
    check(seen.flags == 0 && !seen.disorder && !seen.wrong_latest && !seen.overlap,
          "flags %#x, order %d, latest %d, overlap %d", seen.flags, seen.disorder,
          seen.wrong_latest, seen.overlap);
    check(seen.highest > before && FSEventStreamGetLatestEventId(stream) == seen.highest,
          "numbers");
    /* A latency of a minute, so this one comes because it is asked for. */
    touch(WORK "/c/1");
    usleep(100000);
    check(!saw(&seen, WORK "/c"), "an event before its time");
    pushed = FSEventStreamFlushAsync(stream);
    check(pushed > seen.highest || saw(&seen, WORK "/c"), "a flush without waiting: no number");
    for (unsigned i = 0; i < 2000 && !saw(&seen, WORK "/c"); i++) {
        usleep(10000);
    }
    check(saw(&seen, WORK "/c") && seen.highest >= pushed, "a flush without waiting: no event");
    /* Stopped: nothing comes. Started again: what may be missing is said. */
    FSEventStreamStop(stream);
    seen.calls = 0;
    touch(WORK "/a/2");
    usleep(HELD);
    FSEventStreamFlushSync(stream);
    check(seen.calls == 0, "an event for a stopped stream");
    check(FSEventStreamStart(stream), "start again");
    FSEventStreamFlushSync(stream);
    check(seen.calls > 0 && (seen.flags & kFSEventStreamEventFlagMustScanSubDirs) != 0,
          "after a stop: %u calls, flags %#x", seen.calls, seen.flags);
    finish(stream);
    dispatch_sync_f(queue, NULL, nothing);
    usleep(50000);
    check(seen.retained == 1 && seen.released == 1, "context: %u, %u", seen.retained,
          seen.released);
}

static void test_run_loop(void)
{
    static struct seen seen;
    const CFRunLoopRef loop = CFRunLoopGetCurrent();
    FSEventStreamRef stream;

    seen_make(&seen);
    stream = make(&seen, WORK, NOW, 0, 0);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    FSEventStreamScheduleWithRunLoop(stream, loop, kCFRunLoopDefaultMode);
    FSEventStreamScheduleWithRunLoop(stream, loop, CFSTR("other"));
    check(FSEventStreamStart(stream), "start");
    touch(WORK "/a/3");
    for (unsigned i = 0; i < 200 && !saw(&seen, WORK "/a"); i++) {
        (void)CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, true);
    }
    check(saw(&seen, WORK "/a") && pthread_equal(seen.thread, pthread_self()), "a run loop: [%s]",
          seen.paths);
    /* Nobody runs the loop now: the flush has to take the messages itself. */
    touch(WORK "/b/3");
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/b"), "a flush on the thread of the run loop");
    FSEventStreamUnscheduleFromRunLoop(stream, loop, kCFRunLoopDefaultMode);
#pragma clang diagnostic pop
    touch(WORK "/c/3");
    for (unsigned i = 0; i < 200 && !saw(&seen, WORK "/c"); i++) {
        (void)CFRunLoopRunInMode(CFSTR("other"), 0.1, true);
    }
    check(saw(&seen, WORK "/c"), "the other mode of a run loop");
    finish(stream);
    check(seen.released == 1, "a stream of a run loop stays");
}

static void test_exclusions(void)
{
    static struct seen seen;
    const void *some[] = {CFSTR(GIVEN "/b"), CFSTR("c"), CFSTR(GIVEN "/none/../none")};
    const void *nine[9];
    const CFArrayRef paths = CFArrayCreate(NULL, some, 2, &kCFTypeArrayCallBacks);
    CFArrayRef many;
    FSEventStreamRef stream;

    for (unsigned i = 0; i < 9; i++) {
        nine[i] = CFSTR(WORK);
    }
    many = CFArrayCreate(NULL, nine, 9, &kCFTypeArrayCallBacks);
    seen_make(&seen);
    check(chdir(WORK) == 0, "chdir");
    stream = make(&seen, ".", NOW, 0, 0);
    check(!FSEventStreamSetExclusionPaths(stream, many), "nine excluded paths");
    check(FSEventStreamSetExclusionPaths(stream, paths), "two excluded paths");
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start");
    touch(WORK "/b/4");
    touch(WORK "/c/4");
    touch(WORK "/a/4");
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/a") && !saw(&seen, WORK "/b") && !saw(&seen, WORK "/c"),
          "exclusion: [%s]", seen.paths);
    finish(stream);
    CFRelease(paths);
    CFRelease(many);
}

static void test_ignore_self(void)
{
    static struct seen seen;
    char *touch_it[] = {"fsevents-library", "touch", WORK "/b/5", NULL};
    FSEventStreamRef stream;
    int status = -1;
    pid_t child;

    seen_make(&seen);
    stream = make(&seen, WORK, NOW, 0, kFSEventStreamCreateFlagIgnoreSelf);
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start");
    touch(WORK "/a/5");
    if (posix_spawn(&child, "/bin/fsevents-library", NULL, NULL, touch_it, NULL) == 0) {
        (void)waitpid(child, &status, 0);
    }
    check(status == 0, "a child: %#x", (unsigned)status);
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/b") && !saw(&seen, WORK "/a"), "its own events: [%s]", seen.paths);
    finish(stream);
}

static void *flusher(void *stream)
{
    for (unsigned i = 0; i < 20; i++) {
        FSEventStreamFlushSync(stream);
    }
    return NULL;
}

/* A flush from the callback, and more of them at once than the daemon keeps. */
static void test_flushes(void)
{
    static struct seen seen;
    pthread_t threads[12];
    FSEventStreamRef stream;
    char path[64];

    seen_make(&seen);
    seen.flush_inside = 1;
    stream = make(&seen, WORK, NOW, 0, 0);
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start");
    touch(WORK "/b/6");
    for (unsigned i = 0; i < 2000 && seen.flush_inside != 0; i++) {
        usleep(10000);
    }
    dispatch_sync_f(queue, NULL, nothing);
    check(seen.flush_inside == 0 && saw(&seen, WORK "/a"), "a flush inside a callback: [%s]",
          seen.paths);
    for (unsigned i = 0; i < 12; i++) {
        (void)pthread_create(&threads[i], NULL, flusher, stream);
    }
    for (unsigned i = 0; i < 200; i++) {
        snprintf(path, sizeof(path), WORK "/c/f%u", i);
        touch(path);
    }
    for (unsigned i = 0; i < 12; i++) {
        (void)pthread_join(threads[i], NULL);
    }
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/c") && !seen.disorder && seen.flags == 0,
          "many flushes: order %d, flags %#x", seen.disorder, seen.flags);
    /* The last reference goes inside the callback. */
    seen.end_inside = true;
    touch(WORK "/a/6");
    for (unsigned i = 0; i < 2000 && seen.released == 0; i++) {
        usleep(10000);
    }
    check(seen.released == 1, "a stream that ends in its callback stays");
}

static void test_refused(void)
{
    static struct seen seen;
    FSEventStreamContext context = {0, &seen, NULL, NULL, NULL};
    const CFArrayRef empty = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
    FSEventStreamRef stream;

    seen_make(&seen);
    check(FSEventStreamCreate(NULL, called, &context, empty, NOW, 0, 0) == NULL, "no paths");
    CFRelease(empty);
    /* What is not built says so at the start, and does not watch less than it was asked to. */
    stream = make(&seen, WORK, NOW, 0, kFSEventStreamCreateFlagFileEvents);
    FSEventStreamSetDispatchQueue(stream, queue);
    check(!FSEventStreamStart(stream), "a stream of files has started");
    finish(stream);
    check(FSEventsCopyUUIDForDevice(0) == NULL, "a device with a history");
}

static void test_missing(void)
{
    static struct seen seen;
    FSEventStreamRef stream;

    seen_make(&seen);
    stream = make(&seen, GIVEN "/later/deep/", NOW, 0, 0);
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start with a path that does not exist");
    (void)mkdir(WORK "/later", 0777);
    (void)mkdir(WORK "/later/deep", 0777);
    touch(WORK "/later/deep/7");
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/later/deep"), "a path that came later: [%s]", seen.paths);
    finish(stream);
}

static unsigned ports(void)
{
    mach_port_name_array_t names;
    mach_port_type_array_t types;
    mach_msg_type_number_t count = 0, same = 0;

    if (mach_port_names(mach_task_self(), &names, &count, &types, &same) != KERN_SUCCESS) {
        return 0;
    }
    (void)vm_deallocate(mach_task_self(), (vm_address_t)names, count * sizeof(*names));
    (void)vm_deallocate(mach_task_self(), (vm_address_t)types, same * sizeof(*types));
    return count;
}

static void test_leaks(void)
{
    static struct seen seen;
    unsigned before = 0;

    seen_make(&seen);
    for (unsigned i = 0; i < 320; i++) {
        FSEventStreamRef stream = make(&seen, WORK, NOW, 0, 0);

        FSEventStreamSetDispatchQueue(stream, queue);
        check(FSEventStreamStart(stream), "start %u", i);
        if (i % 8 == 0) {
            touch(WORK "/a/8");
            FSEventStreamFlushSync(stream);
        }
        finish(stream);
        if (i == 19) {
            dispatch_sync_f(queue, NULL, nothing);
            usleep(200000);
            before = ports();
        }
    }
    dispatch_sync_f(queue, NULL, nothing);
    usleep(200000);
    check(before != 0 && ports() <= before + 4, "ports: %u, then %u", before, ports());
    check(seen.released == seen.retained, "contexts: %u, %u", seen.retained, seen.released);
}

/* The daemon is killed below a stream that runs. */
static void test_restart(void)
{
    static struct seen seen;
    char *kill_it[] = {"launchctl", "kill", "SIGKILL", "system/org.graphyx.fseventsd", NULL};
    FSEventStreamRef stream;
    int status = -1;
    pid_t child;

    seen_make(&seen);
    stream = make(&seen, WORK, NOW, 0, 0);
    FSEventStreamSetDispatchQueue(stream, queue);
    check(FSEventStreamStart(stream), "start");
    touch(WORK "/a/9");
    FSEventStreamFlushSync(stream);
    check(seen.flags == 0, "flags %#x", seen.flags);
    if (posix_spawn(&child, "/bin/launchctl", NULL, NULL, kill_it, NULL) == 0) {
        (void)waitpid(child, &status, 0);
    }
    check(status == 0, "launchctl: %#x", (unsigned)status);
    for (unsigned i = 0; i < 6000 && seen.flags == 0; i++) {
        usleep(10000);
    }
    check(seen.flags == kFSEventStreamEventFlagMustScanSubDirs && saw(&seen, WORK),
          "after the daemon ended: flags %#x [%s]", seen.flags, seen.paths);
    seen.paths[0] = 0;
    touch(WORK "/b/9");
    FSEventStreamFlushSync(stream);
    check(saw(&seen, WORK "/b") && !seen.disorder, "a stream after the daemon ended: [%s]",
          seen.paths);
    finish(stream);
}

/* So that a test that hangs is known by name, and ends. */
#define RUN(test)                                                                                  \
    do {                                                                                           \
        printf("fsevents: library: " #test "\n");                                                  \
        (void)alarm(LONGEST);                                                                      \
        test;                                                                                      \
    } while (0)

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 3) {
        touch(argv[2]);
        return failed == 0 ? 0 : 1;
    }
    (void)mkdir(WORK, 0777);
    (void)mkdir(WORK "/a", 0777);
    (void)mkdir(WORK "/b", 0777);
    (void)mkdir(WORK "/c", 0777);
    queue = dispatch_queue_create("fsevents-library", NULL);
    RUN(test_queue(0));
    RUN(test_queue(kFSEventStreamCreateFlagUseCFTypes));
    RUN(test_queue(kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagUseExtendedData));
    RUN(test_run_loop());
    RUN(test_exclusions());
    RUN(test_ignore_self());
    RUN(test_flushes());
    RUN(test_refused());
    RUN(test_missing());
    RUN(test_leaks());
    RUN(test_restart());
    printf("fsevents: library: %u checks, %u failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
