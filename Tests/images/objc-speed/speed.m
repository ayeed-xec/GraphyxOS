/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Process 1 of the volume of Tests/boot/bench-objc.sh: what the Objective-C runtime and
 * CoreFoundation's side of it cost. QEMU runs with -icount, which moves the clock one
 * nanosecond with each instruction, so a time here is a count of instructions, in user
 * space and in the kernel together. It says nothing of caches or branches.
 */

#include <Block.h>
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <objc/NSObject.h>
#include <objc/runtime.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

extern id objc_retain(id object);
extern void objc_release(id object);
extern id objc_autorelease(id object);
extern id objc_initWeak(id *location, id object);
extern id objc_loadWeakRetained(id *location);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);
extern void *objc_destructInstance(id object);

enum { ROUNDS = 5 };

@interface Speed : NSObject
- (void)nothing;
@end

@implementation Speed
- (void)nothing
{
}
@end

static mach_timebase_info_data_t base;

/* The least time of one of `count` runs of `work` in a round, in hundredths, without that
 * of the loop. */
static uint64_t measure(int count, uint64_t loop, void (^work)(int count))
{
    uint64_t least = UINT64_MAX;

    for (int round = 0; round < ROUNDS; round++) {
        uint64_t const start = mach_absolute_time();
        uint64_t took;

        work(count);
        took = (mach_absolute_time() - start) * base.numer * 100 / base.denom / (uint64_t)count;
        if (took < least)
            least = took;
    }
    return least > loop ? least - loop : 0;
}

static uint64_t report(const char *name, int count, uint64_t loop, void (^work)(int count))
{
    uint64_t const cost = measure(count, loop, work);

    printf("speed: %s: %llu.%02llu\n", name, cost / 100, cost % 100);
    return cost;
}

/* The time from the spawn of a program to its end. */
static void start(const char *name, char *path)
{
    report(name, 20, 0, ^(int count) {
      char *const arguments[] = {path, NULL}, *const environment[] = {NULL};

      for (int i = 0; i < count; i++) {
          pid_t child;
          int status = 1;

          if (posix_spawn(&child, path, NULL, NULL, arguments, environment) != 0 ||
              waitpid(child, &status, 0) != child || status != 0)
              printf("speed: failed: %s\n", path);
      }
    });
}

#define LOOP(...)                                                                                  \
    ^(int count) {                                                                                 \
      for (int i = 0; i < count; i++) {                                                            \
          __VA_ARGS__;                                                                             \
          __asm__ volatile("" : : : "memory");                                                     \
      }                                                                                            \
    }

int main(void)
{
    uint64_t loop;
    Speed *object;
    CFMutableArrayRef array;
    CFStringRef string;
    __block id weak = nil;
    int const captured = getpid();
    int const many = 100000;

    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    open("/dev/console", O_RDWR), dup(0), dup(0);
    mach_timebase_info(&base);
    printf("speed: begin\n");

    object = [Speed new];
    array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    string = CFStringCreateWithCString(NULL, "a string that is no constant", kCFStringEncodingUTF8);
    objc_initWeak(&weak, object);

    loop = measure(many, 0, LOOP());
    report("message, cached", many, loop, LOOP([object nothing]));
    report("message, cache flushed before", 2000, loop,
           LOOP(_objc_flush_caches([Speed class]);[object nothing]));
    report("flush of the cache alone", 2000, loop, LOOP(_objc_flush_caches([Speed class])));
    report("retain and release", many, loop, LOOP(objc_release(objc_retain(object))));
    report("alloc, init and release", many, loop, LOOP([[Speed new] release]));
    report("autorelease and its retain", many, loop, ^(int count) {
      void *const pool = objc_autoreleasePoolPush();

      for (int i = 0; i < count; i++)
          objc_autorelease(objc_retain(object));
      objc_autoreleasePoolPop(pool);
    });
    report("weak load and release", many, loop, LOOP(objc_release(objc_loadWeakRetained(&weak))));
    report("malloc and free, 16 bytes", many, loop, LOOP(void *volatile p = malloc(16); free(p)));
    report("malloc and free, 48 bytes", many, loop, LOOP(void *volatile p = malloc(48); free(p)));
    report("malloc and free, 128 bytes", many, loop, LOOP(void *volatile p = malloc(128); free(p)));
    report("calloc and free, 48 bytes", many, loop,
           LOOP(void *volatile p = calloc(1, 48); free(p)));
    report("end of an object with a plain isa", many, loop,
           LOOP(objc_destructInstance((id)string)));
    report("block copy and release", many, loop, LOOP(Block_release(Block_copy(^{
             (void)captured;
             (void)object;
           }))));
    report("CFRetain and CFRelease", many, loop, LOOP(CFRetain(string); CFRelease(string)));
    report("CFRetain and CFRelease of an object", many, loop,
           LOOP(CFRetain((CFTypeRef)object); CFRelease((CFTypeRef)object)));
    report("CFArrayGetCount", many, loop, LOOP(CFArrayGetCount(array)));
    report("CFArrayCreateMutable and CFRelease", many, loop,
           LOOP(CFRelease(CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks))));
    start("start of a C program", "/usr/bin/true");
    start("start of an Objective-C program", "/bin/objc-start");
    printf("speed: end\n");
    fflush(stdout);
    return 42;
}
