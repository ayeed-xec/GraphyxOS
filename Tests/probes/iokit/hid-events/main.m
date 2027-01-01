// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R130: the layout of every HID event. An event is created for each type, one
// field at a time is set, and the bytes that change in its serialized form say
// where the field is and how wide. Nothing is sent to the system.
//
// The functions are IOKit's, used by Apple's published HID/HIDEvent.m and
// IOHIDEventSystemMonitor.c; the SDK does not declare them.

#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <spawn.h>

#include "../../probe.h"

enum { type_count = 64, field_count = 96, row_bytes = 32 };

extern char **environ;

typedef CFTypeRef (*create_fn)(CFAllocatorRef, uint32_t type, uint64_t time, uint32_t options);
typedef CFDataRef (*data_fn)(CFAllocatorRef, CFTypeRef event);
typedef char const *(*name_fn)(uint32_t type);
typedef void (*set_integer_fn)(CFTypeRef event, uint32_t field, CFIndex value);
typedef void (*set_float_fn)(CFTypeRef event, uint32_t field, double value);

static create_fn create_event;
static data_fn create_data;
static name_fn type_name;
static set_integer_fn set_integer;
static set_float_fn set_float;

static void *find(char const *name)
{
    void *const found = dlsym(RTLD_DEFAULT, name);
    printf("function name=%s present=%s\n", name, found ? "yes" : "no");
    return found;
}

static int load(void)
{
    if (!dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL)) {
        printf("setup-failed dlopen\n");
        return 0;
    }
    create_event = (create_fn)find("IOHIDEventCreate");
    create_data = (data_fn)find("IOHIDEventCreateData");
    type_name = (name_fn)find("IOHIDEventGetTypeString");
    set_integer = (set_integer_fn)find("IOHIDEventSetIntegerValue");
    set_float = (set_float_fn)find("IOHIDEventSetFloatValue");
    return create_event && create_data && set_integer && set_float;
}

// Print the bytes that differ between two events of the same type, in runs.
static void print_changes(char const *label, NSData *before, NSData *after)
{
    uint8_t const *const a = before.bytes;
    uint8_t const *const b = after.bytes;
    NSUInteger const length = MIN(before.length, after.length);

    printf(" %s=", label);
    if (before.length != after.length)
        printf("length:%lu", (unsigned long)after.length);
    int any = before.length != after.length;
    for (NSUInteger i = 0; i < length; i++) {
        if (a[i] == b[i])
            continue;
        printf("%s%lu:", any ? "," : "", (unsigned long)i);
        any = 1;
        for (; i < length && a[i] != b[i]; i++)
            printf("%02x", b[i]);
    }
    if (!any)
        printf("none");
}

enum change { integer_one, integer_all, float_one };

static NSData *changed(uint32_t type, uint32_t field, enum change change)
{
    CFTypeRef const event = create_event(kCFAllocatorDefault, type, 0, 0);
    if (!event)
        return nil;
    uint32_t const id = type << 16 | field;
    switch (change) {
    case integer_one:
        set_integer(event, id, 1);
        break;
    case integer_all:
        set_integer(event, id, -1);
        break;
    case float_one:
        set_float(event, id, 1.0);
        break;
    }
    NSData *const data = CFBridgingRelease(create_data(kCFAllocatorDefault, event));
    CFRelease(event);
    return data;
}

static int probe_type(uint32_t type)
{
    CFTypeRef const event = create_event(kCFAllocatorDefault, type, 0, 0);
    if (!event) {
        printf("event type=%u created=no\n", type);
        return 0;
    }
    NSData *const plain = CFBridgingRelease(create_data(kCFAllocatorDefault, event));
    CFRelease(event);
    char const *const name = type_name ? type_name(type) : NULL;
    printf("event type=%u created=yes name=\"%s\" serialized=%lu\n", type, name ? name : "",
           (unsigned long)plain.length);
    uint8_t const *const bytes = plain.bytes;
    for (NSUInteger i = 0; i < plain.length; i += row_bytes) {
        printf("bytes type=%u offset=%lu hex=", type, (unsigned long)i);
        for (NSUInteger j = i; j < MIN(i + row_bytes, plain.length); j++)
            printf("%02x", bytes[j]);
        printf("\n");
    }
    for (uint32_t field = 0; field < field_count; field++) {
        NSData *const one = changed(type, field, integer_one);
        NSData *const all = changed(type, field, integer_all);
        NSData *const real = changed(type, field, float_one);
        if ([one isEqual:plain] && [all isEqual:plain] && [real isEqual:plain])
            continue;
        printf("field type=%u index=%u", type, field);
        print_changes("one", plain, one);
        print_changes("all", plain, all);
        print_changes("float", plain, real);
        printf("\n");
        fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    @autoreleasepool {
        if (argc == 3 && strcmp(argv[1], "--type") == 0) {
            quiet_signals();
            create_event = NULL;
            // The parent has printed which functions exist.
            int const saved = dup(STDOUT_FILENO);
            FILE *const quiet = freopen("/dev/null", "w", stdout);
            int const loaded = load();
            fflush(stdout);
            if (!quiet || saved < 0 || dup2(saved, STDOUT_FILENO) < 0)
                return 1;
            return loaded ? probe_type((uint32_t)strtoul(argv[2], NULL, 10)) : 1;
        }
        if (!load())
            return 1;
        fflush(stdout);
        // One process for each type: a type that macOS answers with a trap
        // costs its own lines only.
        for (int type = 0; type < type_count; type++) {
            char number[16];
            snprintf(number, sizeof(number), "%d", type);
            char *const arguments[] = {argv[0], "--type", number, NULL};
            pid_t child;
            int status = 0;
            int const error = posix_spawn(&child, argv[0], NULL, NULL, arguments, environ);
            if (error) {
                printf("setup-failed posix_spawn error=%s\n", probe_errno_name(error));
                return 1;
            }
            while (waitpid(child, &status, 0) < 0 && errno == EINTR)
                ;
            if (status)
                printf("event type=%d ended signal=%d exit=%d\n", type, signal_of(status),
                       WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        }
    }
    return 0;
}
