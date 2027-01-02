/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CFFileDescriptor, written from Apple's documentation (ADR-1286).
 *
 * Dispatch watches the descriptor, one source for reading and one for writing,
 * and a version 0 run loop source carries the news to the run loop. A source of
 * dispatch runs only between CFFileDescriptorEnableCallBacks() and its event, so
 * a descriptor that stays readable costs nothing until it is enabled again.
 *
 * What the handlers on the dispatch queue touch is in struct monitor, which has
 * its own count: the CFFileDescriptor can go away while a handler runs.
 */

#include "CFInternal.h"
#include "CFRuntime_Internal.h"
#include <CoreFoundation/CFFileDescriptor.h>

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <os/lock.h>
#include <stdatomic.h>
#include <unistd.h>

enum {
    kRead = 0,
    kWrite = 1,
    kKinds = 2,
    kAllCallBacks = kCFFileDescriptorReadCallBack | kCFFileDescriptorWriteCallBack
};

struct monitor {
    _Atomic(int) count;
    int fd;
    Boolean close;
    dispatch_queue_t queue;
    dispatch_group_t cancelled; /* entered by each dispatch source, left when it is cancelled */

    os_unfair_lock lock; /* for all below */
    Boolean valid;
    CFOptionFlags enabled; /* the callbacks the program waits for */
    CFOptionFlags ready;   /* those whose event came, not delivered yet */
    Boolean running[kKinds];
    dispatch_source_t sources[kKinds];
    CFRunLoopSourceRef runLoopSource;
    CFMutableArrayRef runLoops; /* one entry for each mode of each run loop */
};

struct __CFFileDescriptor {
    CFRuntimeBase _base;
    struct monitor *monitor;
    CFFileDescriptorCallBack callout;
    CFFileDescriptorContext context;
};

static void MonitorRelease(void *info)
{
    struct monitor *m = info;
    if (atomic_fetch_sub_explicit(&m->count, 1, memory_order_acq_rel) != 1)
        return;
    if (m->runLoopSource)
        CFRelease(m->runLoopSource);
    if (m->runLoops)
        CFRelease(m->runLoops);
    dispatch_release(m->cancelled);
    dispatch_release(m->queue);
    free(m);
}

/* On the queue: the descriptor can be read or written. */
static void MonitorEvent(struct monitor *m, int kind)
{
    CFRunLoopSourceRef source = NULL;
    CFArrayRef runLoops = NULL;

    os_unfair_lock_lock(&m->lock);
    if (m->valid && m->running[kind]) {
        dispatch_suspend(m->sources[kind]);
        m->running[kind] = false;
        m->ready |= m->enabled & (1UL << kind);
        if (m->ready && m->runLoopSource) {
            source = (CFRunLoopSourceRef)CFRetain(m->runLoopSource);
            runLoops = CFArrayCreateCopy(kCFAllocatorSystemDefault, m->runLoops);
        }
    }
    os_unfair_lock_unlock(&m->lock);

    if (source) {
        CFRunLoopSourceSignal(source);
        CFRelease(source);
    }
    if (runLoops) {
        for (CFIndex i = 0, n = CFArrayGetCount(runLoops); i < n; i++) {
            CFRunLoopWakeUp((CFRunLoopRef)CFArrayGetValueAtIndex(runLoops, i));
        }
        CFRelease(runLoops);
    }
}

static void MonitorReadEvent(void *info)
{
    MonitorEvent(info, kRead);
}

static void MonitorWriteEvent(void *info)
{
    MonitorEvent(info, kWrite);
}

static void MonitorCancelled(void *info)
{
    struct monitor *m = info;
    dispatch_group_leave(m->cancelled);
}

/* With the lock: lets a source of dispatch report the next event. */
static void MonitorRun(struct monitor *m, int kind)
{
    if (m->running[kind])
        return;
    if (!m->sources[kind]) {
        dispatch_source_t source = dispatch_source_create(
            kind == kRead ? DISPATCH_SOURCE_TYPE_READ : DISPATCH_SOURCE_TYPE_WRITE,
            (uintptr_t)m->fd, 0, m->queue);
        if (!source)
            return;
        atomic_fetch_add_explicit(&m->count, 1, memory_order_relaxed);
        dispatch_group_enter(m->cancelled);
        dispatch_set_context(source, m);
        dispatch_set_finalizer_f(source, MonitorRelease);
        dispatch_source_set_event_handler_f(source,
                                            kind == kRead ? MonitorReadEvent : MonitorWriteEvent);
        dispatch_source_set_cancel_handler_f(source, MonitorCancelled);
        m->sources[kind] = source;
    }
    m->running[kind] = true;
    dispatch_resume(m->sources[kind]);
}

/* Ends everything once; false if that was done before. The descriptor is closed
 * when dispatch has let go of it, as dispatch demands: before the return with
 * wait, and by the queue without. */
static Boolean MonitorInvalidate(struct monitor *m, Boolean wait)
{
    dispatch_source_t sources[kKinds];
    Boolean running[kKinds];
    CFRunLoopSourceRef runLoopSource;

    os_unfair_lock_lock(&m->lock);
    if (!m->valid) {
        os_unfair_lock_unlock(&m->lock);
        return false;
    }
    m->valid = false;
    m->enabled = m->ready = 0;
    for (int kind = 0; kind < kKinds; kind++) {
        sources[kind] = m->sources[kind];
        running[kind] = m->running[kind];
        m->sources[kind] = NULL;
        m->running[kind] = false;
    }
    runLoopSource = m->runLoopSource;
    m->runLoopSource = NULL;
    os_unfair_lock_unlock(&m->lock);

    for (int kind = 0; kind < kKinds; kind++) {
        if (!sources[kind])
            continue;
        dispatch_source_cancel(sources[kind]);
        if (!running[kind])
            dispatch_resume(sources[kind]);
        dispatch_release(sources[kind]);
    }
    if (m->close) {
        int fd = m->fd;
        if (wait) {
            dispatch_group_wait(m->cancelled, DISPATCH_TIME_FOREVER);
            close(fd);
        }
        else {
            dispatch_group_notify(m->cancelled, m->queue, ^{
              close(fd);
            });
        }
    }
    if (runLoopSource) {
        CFRunLoopSourceInvalidate(runLoopSource);
        CFRelease(runLoopSource);
    }
    return true;
}

static CFStringRef __CFFileDescriptorCopyDescription(CFTypeRef cf)
{
    CFFileDescriptorRef f = (CFFileDescriptorRef)cf;
    CFStringRef info = NULL;
    if (f->context.info && f->context.copyDescription) {
        info = f->context.copyDescription(f->context.info);
    }
    CFStringRef result = CFStringCreateWithFormat(
        kCFAllocatorSystemDefault, NULL,
        CFSTR("<CFFileDescriptor %p [%p]>{valid = %s, fd = %d, callout = %p, context = %@}"), cf,
        CFGetAllocator(cf), CFFileDescriptorIsValid(f) ? "Yes" : "No", f->monitor->fd,
        (void *)f->callout, info ? info : CFSTR("<none>"));
    if (info)
        CFRelease(info);
    return result;
}

static void __CFFileDescriptorDeallocate(CFTypeRef cf)
{
    CFFileDescriptorRef f = (CFFileDescriptorRef)cf;
    if (!f->monitor)
        return;
    if (MonitorInvalidate(f->monitor, false) && f->context.info && f->context.release) {
        f->context.release(f->context.info);
    }
    MonitorRelease(f->monitor);
}

const CFRuntimeClass __CFFileDescriptorClass = {0,
                                                "CFFileDescriptor",
                                                NULL, // init
                                                NULL, // copy
                                                __CFFileDescriptorDeallocate,
                                                NULL, // equal
                                                NULL, // hash
                                                NULL, //
                                                __CFFileDescriptorCopyDescription};

CFTypeID CFFileDescriptorGetTypeID(void)
{
    return _kCFRuntimeIDCFFileDescriptor;
}

CFFileDescriptorRef CFFileDescriptorCreate(CFAllocatorRef allocator,
                                           CFFileDescriptorNativeDescriptor fd,
                                           Boolean closeOnInvalidate,
                                           CFFileDescriptorCallBack callout,
                                           const CFFileDescriptorContext *context)
{
    if (!callout || fcntl(fd, F_GETFD) == -1)
        return NULL;

    CFIndex size = sizeof(struct __CFFileDescriptor) - sizeof(CFRuntimeBase);
    CFFileDescriptorRef f = (CFFileDescriptorRef)_CFRuntimeCreateInstance(
        allocator, CFFileDescriptorGetTypeID(), size, NULL);
    if (!f)
        return NULL;

    struct monitor *m = calloc(1, sizeof(*m));
    if (!m) {
        CFRelease(f);
        return NULL;
    }
    atomic_init(&m->count, 1);
    m->fd = fd;
    m->close = closeOnInvalidate;
    m->queue = dispatch_queue_create("com.apple.CFFileDescriptor", DISPATCH_QUEUE_SERIAL);
    m->cancelled = dispatch_group_create();
    m->lock = OS_UNFAIR_LOCK_INIT;
    m->valid = true;
    m->runLoops = CFArrayCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeArrayCallBacks);

    f->monitor = m;
    f->callout = callout;
    if (context) {
        f->context = *context;
        if (context->info && context->retain)
            f->context.info = context->retain(context->info);
    }
    return f;
}

CFFileDescriptorNativeDescriptor CFFileDescriptorGetNativeDescriptor(CFFileDescriptorRef f)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    return f->monitor->fd;
}

void CFFileDescriptorGetContext(CFFileDescriptorRef f, CFFileDescriptorContext *context)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    CFAssert1(0 == context->version, __kCFLogAssertion,
              "%s(): context version not initialized to 0", __PRETTY_FUNCTION__);
    *context = f->context;
}

void CFFileDescriptorEnableCallBacks(CFFileDescriptorRef f, CFOptionFlags callBackTypes)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    struct monitor *m = f->monitor;

    callBackTypes &= kAllCallBacks;
    os_unfair_lock_lock(&m->lock);
    if (m->valid) {
        for (int kind = 0; kind < kKinds; kind++) {
            CFOptionFlags type = 1UL << kind;
            if (!(callBackTypes & type))
                continue;
            m->enabled |= type;
            if (!(m->ready & type))
                MonitorRun(m, kind);
        }
    }
    os_unfair_lock_unlock(&m->lock);
}

void CFFileDescriptorDisableCallBacks(CFFileDescriptorRef f, CFOptionFlags callBackTypes)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    struct monitor *m = f->monitor;

    os_unfair_lock_lock(&m->lock);
    m->enabled &= ~callBackTypes;
    m->ready &= ~callBackTypes;
    for (int kind = 0; kind < kKinds; kind++) {
        if ((callBackTypes & (1UL << kind)) && m->running[kind]) {
            dispatch_suspend(m->sources[kind]);
            m->running[kind] = false;
        }
    }
    os_unfair_lock_unlock(&m->lock);
}

void CFFileDescriptorInvalidate(CFFileDescriptorRef f)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    CFRetain(f);
    if (MonitorInvalidate(f->monitor, true)) {
        void *info = f->context.info;
        f->context.info = NULL;
        if (info && f->context.release)
            f->context.release(info);
    }
    CFRelease(f);
}

Boolean CFFileDescriptorIsValid(CFFileDescriptorRef f)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    os_unfair_lock_lock(&f->monitor->lock);
    Boolean valid = f->monitor->valid;
    os_unfair_lock_unlock(&f->monitor->lock);
    return valid;
}

/* The run loop source: it knows the run loops to wake, and calls the program. */

static void FileDescriptorSchedule(void *info, CFRunLoopRef rl, CFRunLoopMode mode)
{
    struct monitor *m = ((CFFileDescriptorRef)info)->monitor;
    os_unfair_lock_lock(&m->lock);
    CFArrayAppendValue(m->runLoops, rl);
    Boolean waiting = m->ready != 0;
    os_unfair_lock_unlock(&m->lock);
    /* An event that came before the source was in this run loop. */
    if (waiting)
        CFRunLoopWakeUp(rl);
}

static void FileDescriptorCancel(void *info, CFRunLoopRef rl, CFRunLoopMode mode)
{
    struct monitor *m = ((CFFileDescriptorRef)info)->monitor;
    os_unfair_lock_lock(&m->lock);
    CFIndex i =
        CFArrayGetFirstIndexOfValue(m->runLoops, CFRangeMake(0, CFArrayGetCount(m->runLoops)), rl);
    if (i != kCFNotFound)
        CFArrayRemoveValueAtIndex(m->runLoops, i);
    os_unfair_lock_unlock(&m->lock);
}

static void FileDescriptorPerform(void *info)
{
    CFFileDescriptorRef f = info;
    struct monitor *m = f->monitor;

    os_unfair_lock_lock(&m->lock);
    CFOptionFlags types = m->valid ? m->ready & m->enabled : 0;
    m->ready &= ~types;
    m->enabled &= ~types;
    os_unfair_lock_unlock(&m->lock);

    if (types)
        f->callout(f, types, f->context.info);
}

CFRunLoopSourceRef CFFileDescriptorCreateRunLoopSource(CFAllocatorRef allocator,
                                                       CFFileDescriptorRef f, CFIndex order)
{
    __CFGenericValidateType(f, CFFileDescriptorGetTypeID());
    struct monitor *m = f->monitor;
    CFRunLoopSourceContext context = {
        .info = f,
        .retain = CFRetain,
        .release = CFRelease,
        .copyDescription = CFCopyDescription,
        .schedule = FileDescriptorSchedule,
        .cancel = FileDescriptorCancel,
        .perform = FileDescriptorPerform,
    };
    /* Made outside of the lock: a second caller at the same time lets its own go. */
    CFRunLoopSourceRef made = CFRunLoopSourceCreate(allocator, order, &context);
    CFRunLoopSourceRef result = NULL, old = NULL;
    Boolean waiting = false;
    if (!made)
        return NULL;

    os_unfair_lock_lock(&m->lock);
    if (m->valid) {
        if (m->runLoopSource && !CFRunLoopSourceIsValid(m->runLoopSource)) {
            old = m->runLoopSource;
            m->runLoopSource = NULL;
        }
        if (!m->runLoopSource) {
            m->runLoopSource = (CFRunLoopSourceRef)CFRetain(made);
            waiting = m->ready != 0;
        }
        result = (CFRunLoopSourceRef)CFRetain(m->runLoopSource);
    }
    os_unfair_lock_unlock(&m->lock);

    if (waiting)
        CFRunLoopSourceSignal(result);
    if (old)
        CFRelease(old);
    CFRelease(made);
    return result;
}
