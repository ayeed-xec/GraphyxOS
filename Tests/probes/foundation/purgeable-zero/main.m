// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R243: NSPurgeableData once its access count is 0, where its bytes live, and what the
// proxy of -autoContentAccessingProxy answers by itself.

#import <Foundation/Foundation.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/vm_purgable.h>
#include <objc/runtime.h>

#include "../../probe.h"

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

// Each case runs in its own process: a crash or a hang in one is a result and the
// others still print.
static void child(const char *check, const char *name, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @try {
            @autoreleasepool {
                body();
            }
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=<%s>", name, text_of([exception name]),
                       text_of([exception reason]));
        }
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

#define TRY(check_, name_, statement_)                                                             \
    @try {                                                                                         \
        statement_;                                                                                \
    }                                                                                              \
    @catch (NSException * exception_) {                                                            \
        probe_note((check_), "case=%s raised=%s reason=<%s>", (name_), text_of([exception_ name]), \
                   text_of([exception_ reason]));                                                  \
    }

// The purgeable state of the memory at an address, or minus the kernel's error.
static int state_of(const void *address)
{
    int state = -1;
    kern_return_t const result =
        vm_purgable_control(mach_task_self(), (vm_address_t)address, VM_PURGABLE_GET_STATE, &state);

    return result == KERN_SUCCESS ? state : -(int)result;
}

static void memory_of(size_t size)
{
    NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:size];
    const void *const bytes = [data bytes];

    memset([data mutableBytes], 1, size);
    probe_note("memory", "size=%zu step=count-1 state=%d", size, state_of(bytes));
    [data endContentAccess];
    probe_note("memory", "size=%zu step=count-0 state=%d discarded=%d", size, state_of(bytes),
               (int)[data isContentDiscarded]);
    int all = 0;
    vm_purgable_control(mach_task_self(), 0, VM_PURGABLE_PURGE_ALL, &all);
    probe_note("memory", "size=%zu step=purged state=%d discarded=%d", size, state_of(bytes),
               (int)[data isContentDiscarded]);
    BOOL const again = [data beginContentAccess];
    probe_note("memory", "size=%zu step=begin begin=%d discarded=%d", size, (int)again,
               (int)[data isContentDiscarded]);
    if (!again) {
        TRY("memory", "length-after-refused-begin",
            probe_note("memory", "size=%zu step=length-after-refused-begin length=%lu", size,
                       (unsigned long)[data length]));
    }
}

static void at_zero(void)
{
    NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:64];

    TRY("zero", "setLength-above-LONG_MAX", [data setLength:(NSUInteger)LONG_MAX + 1];
        probe_note("zero", "case=setLength-above-LONG_MAX ok"));
    [data endContentAccess];
    probe_note("zero", "case=count-0 discarded=%d", (int)[data isContentDiscarded]);
    TRY("zero", "length",
        probe_note("zero", "case=length ok value=%lu", (unsigned long)[data length]));
    TRY("zero", "bytes", probe_note("zero", "case=bytes ok null=%d", (int)([data bytes] == NULL)));
    TRY("zero", "mutableBytes",
        probe_note("zero", "case=mutableBytes ok null=%d", (int)([data mutableBytes] == NULL)));
    TRY("zero", "setLength", [data setLength:8]; probe_note("zero", "case=setLength ok"));
    TRY("zero", "appendBytes", [data appendBytes:"x" length:1];
        probe_note("zero", "case=appendBytes ok"));
    TRY("zero", "endContentAccess", [data endContentAccess];
        probe_note("zero", "case=endContentAccess ok"));
    [data discardContentIfPossible];
    BOOL const discarded = [data isContentDiscarded];
    BOOL const begin = [data beginContentAccess];
    probe_note("zero", "case=discard discarded=%d begin=%d discarded-after-begin=%d",
               (int)discarded, (int)begin, (int)[data isContentDiscarded]);
    TRY("zero", "length-after-discard",
        probe_note("zero", "case=length-after-discard ok value=%lu", (unsigned long)[data length]));
}

@interface Mine : NSObject <NSDiscardableContent> {
  @public
    int count;
}
@end

@implementation Mine
- (BOOL)beginContentAccess
{
    count++;
    return YES;
}

- (void)endContentAccess
{
    count--;
}

- (void)discardContentIfPossible
{
}

- (BOOL)isContentDiscarded
{
    return NO;
}
@end

static void proxy_of_data(void)
{
    NSPurgeableData *const data = [[NSPurgeableData alloc] initWithBytes:"abc" length:3];

    @autoreleasepool {
        id const proxy = [data autoContentAccessingProxy];

        probe_note("proxy",
                   "case=answers class=%s isProxy=%d isKind=%d isMember=%d equalToTarget=%d "
                   "targetEqualToProxy=%d hashSame=%d",
                   object_getClassName(proxy), (int)[proxy isProxy],
                   (int)[proxy isKindOfClass:[NSData class]],
                   (int)[proxy isMemberOfClass:[NSPurgeableData class]], (int)[proxy isEqual:data],
                   (int)[data isEqual:proxy], (int)([proxy hash] == [data hash]));
        probe_note("proxy", "case=names description=<%s> class=%s", text_of([proxy description]),
                   text_of(NSStringFromClass([proxy class])));
        [data endContentAccess];
        TRY("proxy", "length-through-proxy",
            probe_note("proxy", "case=length-through-proxy ok value=%lu",
                       (unsigned long)[(NSData *)proxy length]));
    }
    TRY("proxy", "length-after-proxy",
        probe_note("proxy", "case=length-after-proxy ok value=%lu", (unsigned long)[data length]));
    [data discardContentIfPossible];
    id const late = [data autoContentAccessingProxy];
    probe_note("proxy", "case=of-discarded nil=%d class=%s", (int)(late == nil),
               late != nil ? object_getClassName(late) : "(nil)");
}

static void proxy_of_own_class(void)
{
    Mine *const mine = [Mine new];

    @autoreleasepool {
        id const proxy = [mine autoContentAccessingProxy];

        probe_note("proxy", "case=own-class class=%s count=%d",
                   proxy != nil ? object_getClassName(proxy) : "(nil)", mine->count);
    }
    probe_note("proxy", "case=own-class-after count=%d", mine->count);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    for (size_t size = 16; size <= (size_t)16 << 20; size *= 16) {
        char name[32];

        snprintf(name, sizeof name, "size-%zu", size);
        child("memory", name, ^{
          memory_of(size);
        });
    }
    child("zero", "all", ^{
      at_zero();
    });
    child("proxy", "data", ^{
      proxy_of_data();
    });
    child("proxy", "own-class", ^{
      proxy_of_own_class();
    });
    return 0;
}
