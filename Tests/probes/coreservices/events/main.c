// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What FSEventStream reports for changes in the folder of this run: flags, order, time, history
// and what happens to a client that is slow. Elsewhere it only counts events, by whether
// this user can look into their folder; it prints no path outside the run's folder.

#include "../coreservices.h"

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <sys/xattr.h>

#define RECORDS_MAX 400
#define BURST_FILES 10000

static char work[PATH_MAX];

enum path_form { FORM_C, FORM_CF, FORM_EXTENDED };

struct record {
    char path[300];
    FSEventStreamEventFlags flags;
    FSEventStreamEventId id;
    double at;
    unsigned batch;
};

// What the callback saw. The lock is held for every access.
static struct {
    pthread_mutex_t lock;
    const char *check;
    enum path_form form;
    unsigned block_ms;
    bool count_only;
    unsigned count;
    unsigned batches;
    unsigned hidden;
    unsigned gone;
    unsigned open;
    FSEventStreamEventFlags all_flags;
    struct record records[RECORDS_MAX];
} seen = {.lock = PTHREAD_MUTEX_INITIALIZER};

static const char *shown(const char *path)
{
    const size_t length = strlen(work);
    if (strncmp(path, work, length) != 0)
        return "<outside>";
    return path[length] == '/' ? path + length + 1 : "<work>";
}

// Whether this user may look up names in the folder that `path` is in.
static void count_folder(const char *path)
{
    char folder[PATH_MAX];
    snprintf(folder, sizeof(folder), "%s", path);
    char *const slash = strrchr(folder, '/');
    if (slash != NULL && slash != folder)
        *slash = '\0';
    if (access(folder, X_OK) == 0)
        seen.open++;
    else if (errno == EACCES || errno == EPERM)
        seen.hidden++;
    else
        seen.gone++;
}

static void callback(ConstFSEventStreamRef stream, void *info, size_t count, void *paths,
                     const FSEventStreamEventFlags flags[], const FSEventStreamEventId ids[])
{
    const double at = now_ms();

    (void)stream;
    (void)info;
    pthread_mutex_lock(&seen.lock);
    for (size_t i = 0; i < count; i++) {
        char text[TEXT_SIZE];
        const char *path = "";
        if (seen.form == FORM_C) {
            path = ((const char *const *)paths)[i];
        }
        else {
            CFTypeRef value = CFArrayGetValueAtIndex((CFArrayRef)paths, (CFIndex)i);
            if (seen.form == FORM_EXTENDED)
                value = CFDictionaryGetValue(value, kFSEventStreamEventExtendedDataPathKey);
            path = text_of(value, text);
        }
        seen.all_flags |= flags[i];
        if (seen.count_only) {
            count_folder(path);
        }
        else if (seen.count < RECORDS_MAX) {
            struct record *const r = &seen.records[seen.count];
            snprintf(r->path, sizeof(r->path), "%s", shown(path));
            r->flags = flags[i];
            r->id = ids[i];
            r->at = at;
            r->batch = seen.batches;
        }
        seen.count++;
    }
    seen.batches++;
    const unsigned block = seen.block_ms;
    seen.block_ms = 0;
    pthread_mutex_unlock(&seen.lock);
    if (block != 0)
        usleep(block * 1000);
}

static void forget(const char *check, enum path_form form)
{
    pthread_mutex_lock(&seen.lock);
    seen.check = check;
    seen.form = form;
    seen.block_ms = 0;
    seen.count_only = false;
    seen.count = seen.batches = seen.hidden = seen.gone = seen.open = 0;
    seen.all_flags = 0;
    pthread_mutex_unlock(&seen.lock);
}

static unsigned seen_count(void)
{
    pthread_mutex_lock(&seen.lock);
    const unsigned count = seen.count;
    pthread_mutex_unlock(&seen.lock);
    return count;
}

static void report(double start)
{
    pthread_mutex_lock(&seen.lock);
    const unsigned kept = seen.count < RECORDS_MAX ? seen.count : RECORDS_MAX;
    for (unsigned i = 0; i < kept; i++) {
        const struct record *const r = &seen.records[i];
        probe_note("event", "case=%s n=%u batch=%u flags=%#x id-step=%lld ms=%.0f path=%s",
                   seen.check, i, r->batch, (unsigned)r->flags,
                   i == 0 ? 0LL : (long long)(r->id - seen.records[i - 1].id), r->at - start,
                   r->path);
    }
    probe_note("events", "case=%s count=%u batches=%u all-flags=%#x", seen.check, seen.count,
               seen.batches, (unsigned)seen.all_flags);
    pthread_mutex_unlock(&seen.lock);
}

static CFStringRef cf_path(const char *relative)
{
    char path[PATH_MAX + 64];
    if (relative[0] == '/')
        snprintf(path, sizeof(path), "%s", relative);
    else
        snprintf(path, sizeof(path), "%s/%s", work, relative);
    CFStringRef const string = CFStringCreateWithFileSystemRepresentation(NULL, path);
    must(string != NULL, "path");
    return string;
}

static dispatch_queue_t queue;

static FSEventStreamRef start(const char *relative, const char *excluded,
                              FSEventStreamEventId since, double latency,
                              FSEventStreamCreateFlags flags)
{
    CFStringRef const path = cf_path(relative);
    const void *values[] = {path};
    CFArrayRef const paths = CFArrayCreate(NULL, values, 1, &kCFTypeArrayCallBacks);
    FSEventStreamContext context = {0, NULL, NULL, NULL, NULL};
    FSEventStreamRef const stream =
        FSEventStreamCreate(NULL, callback, &context, paths, since, latency, flags);

    CFRelease(paths);
    CFRelease(path);
    must(stream != NULL, "FSEventStreamCreate");
    if (excluded != NULL) {
        CFStringRef const out = cf_path(excluded);
        const void *out_values[] = {out};
        CFArrayRef const out_paths = CFArrayCreate(NULL, out_values, 1, &kCFTypeArrayCallBacks);
        probe_note("exclude", "ret=%d", FSEventStreamSetExclusionPaths(stream, out_paths));
        CFRelease(out_paths);
        CFRelease(out);
    }
    FSEventStreamSetDispatchQueue(stream, queue);
    must(FSEventStreamStart(stream), "FSEventStreamStart");
    return stream;
}

static void finish(FSEventStreamRef stream)
{
    FSEventStreamStop(stream);
    FSEventStreamInvalidate(stream);
    FSEventStreamRelease(stream);
}

static void rest(unsigned ms)
{
    usleep(ms * 1000);
}

static void fill(const char *name, const char *content)
{
    const int fd = open(name, O_CREAT | O_WRONLY | O_APPEND, 0644);
    must(fd >= 0, name);
    must(write(fd, content, strlen(content)) == (ssize_t)strlen(content), "write");
    close(fd);
}

// Every kind of change, one after another with `gap` ms between them.
static void changes(const char *folder, unsigned gap)
{
    must(chdir(folder) == 0, "chdir");
    fill("a", "1");
    rest(gap);
    fill("a", "2");
    rest(gap);
    must(chmod("a", 0600) == 0, "chmod");
    rest(gap);
    must(setxattr("a", "org.graphyx.probe", "x", 1, 0, 0) == 0, "setxattr");
    rest(gap);
    must(removexattr("a", "org.graphyx.probe", 0) == 0, "removexattr");
    rest(gap);
    must(rename("a", "b") == 0, "rename");
    rest(gap);
    must(mkdir("sub", 0755) == 0, "mkdir");
    rest(gap);
    must(rename("b", "sub/c") == 0, "rename");
    rest(gap);
    must(symlink("c", "sub/symbolic") == 0, "symlink");
    rest(gap);
    must(link("sub/c", "sub/hard") == 0, "link");
    rest(gap);
    (void)clonefile("sub/c", "sub/clone", 0);
    rest(gap);
    must(unlink("sub/hard") == 0, "unlink");
    rest(gap);
    fill("sub/other", "3");
    rest(gap);
    must(rename("sub/other", "sub/c") == 0, "rename");
    rest(gap);
    (void)unlink("sub/clone");
    must(unlink("sub/symbolic") == 0 && unlink("sub/c") == 0, "unlink");
    rest(gap);
    must(rmdir("sub") == 0, "rmdir");
    must(chdir(work) == 0, "chdir");
}

static void kinds(const char *check, enum path_form form, double latency, unsigned gap,
                  FSEventStreamCreateFlags flags)
{
    char folder[64];
    snprintf(folder, sizeof(folder), "kinds-%s", check);
    must(mkdir(folder, 0755) == 0, "mkdir");
    rest(300);
    forget(check, form);
    FSEventStreamRef const stream =
        start(folder, NULL, kFSEventStreamEventIdSinceNow, latency, flags);
    rest(200);
    const double begin = now_ms();
    changes(folder, gap);
    rest(1200);
    FSEventStreamFlushSync(stream);
    finish(stream);
    report(begin);
}

static void root_and_missing(void)
{
    forget("missing-path", FORM_C);
    FSEventStreamRef stream =
        start("later", NULL, kFSEventStreamEventIdSinceNow, 0,
              kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
    rest(200);
    double begin = now_ms();
    must(mkdir("later", 0755) == 0, "mkdir");
    rest(300);
    fill("later/file", "1");
    rest(700);
    finish(stream);
    report(begin);

    for (int watch = 0; watch <= 1; watch++) {
        forget(watch ? "watch-root" : "no-watch-root", FORM_C);
        stream = start("later", NULL, kFSEventStreamEventIdSinceNow, 0,
                       kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer |
                           (watch ? kFSEventStreamCreateFlagWatchRoot : 0));
        rest(200);
        begin = now_ms();
        must(rename("later", "away") == 0, "rename");
        rest(300);
        fill("away/file", "2");
        rest(300);
        must(rename("away", "later") == 0, "rename");
        rest(700);
        finish(stream);
        report(begin);
    }
}

static void history(void)
{
    struct stat info;
    must(mkdir("past", 0755) == 0, "mkdir");
    rest(500);
    const FSEventStreamEventId before = FSEventsGetCurrentEventId();
    for (int i = 0; i < 5; i++) {
        char name[32];
        snprintf(name, sizeof(name), "past/file%d", i);
        fill(name, "1");
        rest(50);
    }
    rest(1000);
    const FSEventStreamEventId after = FSEventsGetCurrentEventId();
    probe_note("current-id", "advanced=%d", after > before);

    forget("past", FORM_C);
    double begin = now_ms();
    FSEventStreamRef stream = start("past", NULL, before, 0, kFSEventStreamCreateFlagFileEvents);
    rest(1500);
    probe_note("latest-id", "case=past at-least-start=%d",
               FSEventStreamGetLatestEventId(stream) >= before);
    finish(stream);
    report(begin);

    forget("future", FORM_C);
    begin = now_ms();
    stream = start("past", NULL, after + 1000000000ULL, 0, kFSEventStreamCreateFlagFileEvents);
    rest(300);
    fill("past/new", "1");
    rest(1000);
    finish(stream);
    report(begin);

    must(stat(work, &info) == 0, "stat");
    CFUUIDRef uuid = FSEventsCopyUUIDForDevice(info.st_dev);
    probe_note("device-uuid", "case=this-disk present=%d", uuid != NULL);
    if (uuid != NULL)
        CFRelease(uuid);
    must(stat("/dev", &info) == 0, "stat");
    uuid = FSEventsCopyUUIDForDevice(info.st_dev);
    probe_note("device-uuid", "case=devfs present=%d", uuid != NULL);
    if (uuid != NULL)
        CFRelease(uuid);
}

static void own_events(void)
{
    static const struct {
        const char *name;
        FSEventStreamCreateFlags flag;
    } cases[] = {{"ignore-self", kFSEventStreamCreateFlagIgnoreSelf},
                 {"mark-self", kFSEventStreamCreateFlagMarkSelf}};
    must(mkdir("own", 0755) == 0, "mkdir");
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        forget(cases[i].name, FORM_C);
        FSEventStreamRef const stream = start("own", NULL, kFSEventStreamEventIdSinceNow, 0,
                                              kFSEventStreamCreateFlagFileEvents | cases[i].flag);
        rest(200);
        const double begin = now_ms();
        fill("own/file", "1");
        rest(200);
        const pid_t child = fork();
        must(child >= 0, "fork");
        if (child == 0) {
            const int fd = open("own/file", O_WRONLY | O_APPEND);
            _exit(fd >= 0 && write(fd, "2", 1) == 1 ? 0 : 1);
        }
        int status = 0;
        must(waitpid(child, &status, 0) == child && status == 0, "child");
        rest(700);
        finish(stream);
        report(begin);
    }

    must(mkdir("own/out", 0755) == 0, "mkdir");
    rest(300);
    forget("excluded-folder", FORM_C);
    FSEventStreamRef const stream = start("own", "own/out", kFSEventStreamEventIdSinceNow, 0,
                                          kFSEventStreamCreateFlagFileEvents);
    rest(200);
    const double begin = now_ms();
    fill("own/out/file", "1");
    fill("own/in", "1");
    rest(700);
    finish(stream);
    report(begin);
}

static int by_value(const void *a, const void *b)
{
    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

static void delivery_time(void)
{
    enum { SAMPLES = 100 };
    double times[SAMPLES];
    unsigned lost = 0;

    must(mkdir("time", 0755) == 0, "mkdir");
    rest(300);
    forget("time", FORM_C);
    FSEventStreamRef const stream =
        start("time", NULL, kFSEventStreamEventIdSinceNow, 0,
              kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
    rest(300);
    for (int i = 0; i < SAMPLES; i++) {
        char name[32];
        const unsigned before = seen_count();
        snprintf(name, sizeof(name), "time/file%d", i);
        const double begin = now_ms();
        fill(name, "1");
        while (seen_count() == before && now_ms() - begin < 500)
            usleep(50);
        times[i] = now_ms() - begin;
        lost += seen_count() == before;
        rest(20);
    }
    finish(stream);
    qsort(times, SAMPLES, sizeof(times[0]), by_value);
    probe_note("delivery-time", "samples=%d lost=%u min=%.2f median=%.2f p95=%.2f max=%.2f unit=ms",
               SAMPLES, lost, times[0], times[SAMPLES / 2], times[SAMPLES * 95 / 100],
               times[SAMPLES - 1]);
}

// Many files while the callback stands still for three seconds, and the same without that.
static void burst(const char *check, unsigned block_ms)
{
    must(mkdir(check, 0755) == 0, "mkdir");
    rest(300);
    forget(check, FORM_C);
    pthread_mutex_lock(&seen.lock);
    seen.block_ms = block_ms;
    pthread_mutex_unlock(&seen.lock);
    FSEventStreamRef const stream =
        start(check, NULL, kFSEventStreamEventIdSinceNow, 0, kFSEventStreamCreateFlagFileEvents);
    rest(200);
    const double begin = now_ms();
    for (int i = 0; i < BURST_FILES; i++) {
        char name[64];
        snprintf(name, sizeof(name), "%s/%d", check, i);
        const int fd = open(name, O_CREAT | O_WRONLY, 0644);
        must(fd >= 0, "create");
        close(fd);
    }
    const double made = now_ms() - begin;
    unsigned last = 0;
    double quiet = now_ms();
    while (now_ms() - quiet < 3500 && now_ms() - begin < 15000) {
        const unsigned count = seen_count();
        if (count != last) {
            last = count;
            quiet = now_ms();
        }
        rest(50);
    }
    const double delivered = quiet - begin;
    finish(stream);
    pthread_mutex_lock(&seen.lock);
    probe_note("burst",
               "case=%s files=%d created-ms=%.0f delivered-ms=%.0f events=%u batches=%u "
               "must-scan=%d user-dropped=%d kernel-dropped=%d",
               check, BURST_FILES, made, delivered, seen.count, seen.batches,
               (seen.all_flags & kFSEventStreamEventFlagMustScanSubDirs) != 0,
               (seen.all_flags & kFSEventStreamEventFlagUserDropped) != 0,
               (seen.all_flags & kFSEventStreamEventFlagKernelDropped) != 0);
    pthread_mutex_unlock(&seen.lock);
    for (int i = 0; i < BURST_FILES; i++) {
        char name[64];
        snprintf(name, sizeof(name), "%s/%d", check, i);
        (void)unlink(name);
    }
    (void)rmdir(check);
}

// The system's own work below /private/var, much of it in folders that only root may enter.
static void hidden(void)
{
    forget("hidden", FORM_C);
    pthread_mutex_lock(&seen.lock);
    seen.count_only = true;
    pthread_mutex_unlock(&seen.lock);
    FSEventStreamRef const stream = start("/private/var", NULL, kFSEventStreamEventIdSinceNow, 0.1,
                                          kFSEventStreamCreateFlagFileEvents);
    rest(10000);
    finish(stream);
    pthread_mutex_lock(&seen.lock);
    probe_note("hidden", "events=%u folder-open=%u folder-closed=%u folder-gone=%u", seen.count,
               seen.open, seen.hidden, seen.gone);
    pthread_mutex_unlock(&seen.lock);
}

int main(int argc, char **argv)
{
    const FSEventStreamCreateFlags files = kFSEventStreamCreateFlagFileEvents;
    const FSEventStreamCreateFlags cf = kFSEventStreamCreateFlagUseCFTypes;

    probe_enter(argc, argv);
    alarm(150);
    must(realpath(".", work) != NULL, "realpath");
    queue = dispatch_queue_create("org.graphyx.probe.events", DISPATCH_QUEUE_SERIAL);

    kinds("slow-files", FORM_C, 0, 150, files | kFSEventStreamCreateFlagNoDefer);
    kinds("slow-folders", FORM_C, 0, 150, kFSEventStreamCreateFlagNoDefer);
    kinds("fast-files", FORM_C, 0.5, 0, files);
    kinds("deferred", FORM_C, 1, 100, files);
    kinds("not-deferred", FORM_C, 1, 100, files | kFSEventStreamCreateFlagNoDefer);
    kinds("cf-strings", FORM_CF, 0, 0, files | cf);
    kinds("extended", FORM_EXTENDED, 0, 0, files | cf | kFSEventStreamCreateFlagUseExtendedData);
    root_and_missing();
    history();
    own_events();
    delivery_time();
    burst("burst-quick", 0);
    burst("burst-blocked", 3000);
    hidden();
    return 0;
}
