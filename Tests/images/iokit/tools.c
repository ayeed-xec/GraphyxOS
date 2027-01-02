// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The command-line tools over IOKit, run as a person would: what they print has to agree with what
// the library says (Docs/spec/IOKit.md, step 2).

#include "test.h"

#include <IOKit/storage/IOMedia.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

struct ran {
    char *out; // ends with a zero
    size_t length;
    int status; // exit status, or -1 if a signal ended it
};

static pid_t start(const char *const argv[], int *from)
{
    posix_spawn_file_actions_t actions;
    int ends[2];
    pid_t child = -1;

    if (pipe(ends) != 0)
        return -1;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);
    if (posix_spawn(&child, argv[0], &actions, NULL, (char *const *)argv, environ) != 0)
        child = -1;
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    *from = ends[0];
    return child;
}

static struct ran finish(pid_t child, int from)
{
    struct ran ran = {calloc(1, 1), 0, -1};
    char some[4096];
    ssize_t count;
    int status;

    while ((count = read(from, some, sizeof(some))) > 0) {
        ran.out = reallocf(ran.out, ran.length + (size_t)count + 1);
        if (ran.out == NULL)
            abort();
        memcpy(ran.out + ran.length, some, (size_t)count);
        ran.length += (size_t)count;
        ran.out[ran.length] = 0;
    }
    close(from);
    if (waitpid(child, &status, 0) == child && WIFEXITED(status))
        ran.status = WEXITSTATUS(status);
    return ran;
}

#define RUN(...) run((const char *const[]){__VA_ARGS__, NULL})
static struct ran run(const char *const argv[])
{
    int from = -1;
    pid_t child = start(argv, &from);

    CHECK(child > 0);
    if (child <= 0)
        return (struct ran){calloc(1, 1), 0, -1};
    return finish(child, from);
}

static int occurrences(const char *in, const char *of)
{
    int count = 0;

    for (const char *at = in; (at = strstr(at, of)) != NULL; at += strlen(of))
        count++;
    return count;
}

static size_t longest_line(const char *text)
{
    size_t longest = 0;

    while (*text != 0) {
        const size_t length = strcspn(text, "\n");
        longest = length > longest ? length : longest;
        text += length + (text[length] != 0);
    }
    return longest;
}

// How many entries the tree of a plane has, those with two parents twice, as ioreg shows them.
static int entries_below(io_registry_entry_t entry, const char *plane)
{
    io_iterator_t children = IO_OBJECT_NULL;
    io_registry_entry_t child;
    int count = 1;

    if (IORegistryEntryGetChildIterator(entry, plane, &children) != KERN_SUCCESS)
        return count;
    while ((child = IOIteratorNext(children)) != IO_OBJECT_NULL) {
        count += entries_below(child, plane);
        IOObjectRelease(child);
    }
    IOObjectRelease(children);
    return count;
}

static void ioreg_tree(void)
{
    const io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    struct ran ran = RUN("/usr/sbin/ioreg");

    CHECK_IS(ran.status, 0);
    CHECK(strncmp(ran.out, "+-o Root  <class IORegistryEntry, id 0x", 39) == 0);
    CHECK_IS(occurrences(ran.out, "+-o "), entries_below(root, kIOServicePlane));
    CHECK(strstr(ran.out, "+-o test-device  <class " kTestDeviceClass ", id 0x") != NULL);
    CHECK(strstr(ran.out, "error") == NULL);
    free(ran.out);

    ran = RUN("/usr/sbin/ioreg", "-p", kIODeviceTreePlane, "-w", "40");
    CHECK_IS(ran.status, 0);
    CHECK_IS(occurrences(ran.out, "+-o "), entries_below(root, kIODeviceTreePlane));
    CHECK(longest_line(ran.out) <= 40);
    free(ran.out);

    // Every property of every entry, by each formatter.
    ran = RUN("/usr/sbin/ioreg", "-l", "-f", "-w", "80");
    CHECK_IS(ran.status, 0);
    CHECK(strstr(ran.out, "\"IOClass\" = \"" kTestDeviceClass "\"") != NULL);
    free(ran.out);
    ran = RUN("/usr/sbin/ioreg", "-l", "-f", "-p", kIODeviceTreePlane);
    CHECK_IS(ran.status, 0);
    free(ran.out);

    ran = RUN("/usr/sbin/ioreg", "-i", "-r", "-d", "1", "-c", kTestDeviceClass);
    CHECK_IS(ran.status, 0);
    CHECK_IS(occurrences(ran.out, "+-o "), 1);
    CHECK(strstr(ran.out, "<class IORegistryEntry:IOService:" kTestDeviceClass ",") != NULL);
    free(ran.out);

    ran = RUN("/usr/sbin/ioreg", "-r", "-n", "no-such-entry");
    CHECK_IS(ran.status, 0);
    CHECK_IS(ran.length, 0);
    free(ran.out);

    ran = RUN("/usr/sbin/ioreg", "-Q");
    CHECK_IS(ran.status, 1);
    CHECK(strncmp(ran.out, "usage: ioreg ", 13) == 0);
    free(ran.out);
    IOObjectRelease(root);
}

// The archive is a property list with the properties the library reads.
static void ioreg_archive(void)
{
    struct ran ran = RUN("/usr/sbin/ioreg", "-a", "-r", "-d", "1", "-c", kTestDeviceClass);
    CFDataRef data = CFDataCreate(NULL, (const UInt8 *)ran.out, (CFIndex)ran.length);
    CFArrayRef list =
        CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL);
    CFMutableDictionaryRef mine = NULL;
    uint64_t id = 0;

    CHECK_IS(ran.status, 0);
    CHECK(list != NULL && CFGetTypeID(list) == CFArrayGetTypeID() && CFArrayGetCount(list) == 1);
    CHECK_IS(IORegistryEntryCreateCFProperties(device(), &mine, NULL, 0), KERN_SUCCESS);
    CHECK_IS(IORegistryEntryGetRegistryEntryID(device(), &id), KERN_SUCCESS);
    if (list != NULL && mine != NULL && CFGetTypeID(list) == CFArrayGetTypeID() &&
        CFArrayGetCount(list) == 1) {
        const CFDictionaryRef theirs = CFArrayGetValueAtIndex(list, 0);
        const CFIndex count = CFDictionaryGetCount(mine);
        const void **keys = calloc((size_t)count, sizeof(*keys));
        const CFNumberRef number = CFDictionaryGetValue(theirs, CFSTR("IORegistryEntryID"));
        const CFStringRef class = CFDictionaryGetValue(theirs, CFSTR("IOObjectClass"));
        uint64_t their_id = 0;

        CHECK(class != NULL && CFEqual(class, CFSTR(kTestDeviceClass)));
        CHECK(number != NULL && CFNumberGetValue(number, kCFNumberSInt64Type, &their_id));
        CHECK_IS(their_id, id);
        CFDictionaryGetKeysAndValues(mine, keys, NULL);
        for (CFIndex i = 0; i < count; i++) {
            const CFTypeRef value = CFDictionaryGetValue(theirs, keys[i]);

            CHECK(value != NULL);
            // A property list has no sets: ioreg makes arrays of them.
            if (value != NULL &&
                CFGetTypeID(CFDictionaryGetValue(mine, keys[i])) == CFDataGetTypeID())
                CHECK(CFEqual(value, CFDictionaryGetValue(mine, keys[i])));
        }
        free(keys);
    }
    if (list != NULL)
        CFRelease(list);
    if (mine != NULL)
        CFRelease(mine);
    CFRelease(data);
    free(ran.out);
}

static void counts(void)
{
    struct ran ran = RUN("/usr/sbin/ioalloccount");

    CHECK_IS(ran.status, 0);
    CHECK_IS(occurrences(ran.out, "\n"), 4);
    CHECK(strstr(ran.out, "  Instance allocation = 0x") != NULL);
    free(ran.out);

    ran = RUN("/usr/sbin/ioclasscount", kTestDeviceClass, "no-such-class");
    CHECK_IS(ran.status, 0);
    CHECK(strcmp(ran.out, kTestDeviceClass " = 1, no-such-class = <no such class>\n") == 0);
    free(ran.out);

    ran = RUN("/usr/sbin/ioclasscount");
    CHECK_IS(ran.status, 0);
    CHECK(strstr(ran.out, "\n" kTestDeviceClass " = 1\n") != NULL);
    free(ran.out);
}

// iostat shows each whole drive that a driver of block storage serves, at most three.
static void drives(void)
{
    CFMutableDictionaryRef whole = IOServiceMatching(kIOMediaClass);
    io_iterator_t found = IO_OBJECT_NULL;
    io_registry_entry_t drive, parent;
    int served = 0, from = -1;
    struct ran ran;
    pid_t child;

    CFDictionarySetValue(whole, CFSTR(kIOMediaWholeKey), kCFBooleanTrue);
    CHECK_IS(IOServiceGetMatchingServices(kIOMainPortDefault, whole, &found), KERN_SUCCESS);
    while ((drive = IOIteratorNext(found)) != IO_OBJECT_NULL) {
        if (IORegistryEntryGetParentEntry(drive, kIOServicePlane, &parent) == KERN_SUCCESS) {
            served += IOObjectConformsTo(parent, "IOBlockStorageDriver") ? 1 : 0;
            IOObjectRelease(parent);
        }
        IOObjectRelease(drive);
    }
    IOObjectRelease(found);

    ran = RUN("/usr/sbin/iostat", "-c", "2");
    CHECK_IS(ran.status, 0);
    CHECK_IS(occurrences(ran.out, "disk"), served > 3 ? 3 : served);
    CHECK_IS(occurrences(ran.out, "\n"), 4);
    CHECK(strstr(ran.out, "    load average\n") != NULL);
    free(ran.out);

    // An interrupt ends the wait of a minute at once, with one more line.
    child = start((const char *const[]){"/usr/sbin/iostat", "-w", "60", NULL}, &from);
    CHECK(child > 0);
    if (child > 0) {
        const CFAbsoluteTime before = CFAbsoluteTimeGetCurrent();

        sleep(5);
        CHECK_IS(kill(child, SIGINT), 0);
        ran = finish(child, from);
        CHECK_IS(ran.status, 0);
        CHECK(CFAbsoluteTimeGetCurrent() - before < 40);
        CHECK_IS(occurrences(ran.out, "\n"), 4);
        free(ran.out);
    }
}

static void firmware_variables(void)
{
    const io_registry_entry_t options =
        IORegistryEntryFromPath(kIOMainPortDefault, kIODeviceTreePlane ":/options");
    struct ran ran = RUN("/usr/sbin/nvram", "-p");

    printf("iokit: firmware variables: %s\n", options != IO_OBJECT_NULL ? "yes" : "none");
    if (options == IO_OBJECT_NULL) {
        CHECK_IS(ran.status, 1);
        CHECK(strstr(ran.out, "nvram is not supported on this system") != NULL);
        free(ran.out);
        return;
    }
    IOObjectRelease(options);
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN("/usr/sbin/nvram", "iokit-test=one%02two");
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN("/usr/sbin/nvram", "iokit-test");
    CHECK_IS(ran.status, 0);
    CHECK(strcmp(ran.out, "iokit-test\tone%02two\n") == 0);
    free(ran.out);
    ran = RUN("/usr/sbin/nvram", "-d", "iokit-test");
    CHECK_IS(ran.status, 0);
    free(ran.out);
    ran = RUN("/usr/sbin/nvram", "iokit-test");
    CHECK_IS(ran.status, 1);
    free(ran.out);
}

void tools(void)
{
    ioreg_tree();
    ioreg_archive();
    counts();
    drives();
    firmware_variables();
}
