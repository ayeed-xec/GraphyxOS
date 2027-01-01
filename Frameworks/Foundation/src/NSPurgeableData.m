/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSPurgeableData and the proxy of NSDiscardableContent.
 *
 * The bytes are a purgeable region of the VM. While the access count is above zero the region
 * is nonvolatile; when the last access ends it becomes volatile and the kernel may empty it
 * under memory pressure, without a call from here. -beginContentAccess makes it nonvolatile
 * again and learns from the kernel whether the pages were emptied meanwhile; if so, the content
 * is discarded for good and the access is refused.
 *
 * Open questions (f1d-probes.md, "purgeable"): whether macOS keeps small data in the heap, and
 * the exceptions it raises for use without an access.
 */

#include "FoundationPrivate.h"

#include <Foundation/NSInvocation.h>
#include <Foundation/NSMethodSignature.h>
#include <Foundation/NSProxy.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/vm_purgable.h>
#include <mach/vm_statistics.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <stdint.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

#pragma mark Proxy

/* NSProxy's public header does not declare the method every proxy overrides. */
@interface NSProxy (NSProxyDeallocation)
- (void)dealloc;
@end

/* Holds one content access of its target for as long as it lives and passes every message on,
   so that an object which knows nothing of content access can use the target. */
@interface NSAutoContentAccessingProxy : NSProxy {
    id _target;
}
@end

@implementation NSAutoContentAccessingProxy

/* A new proxy, owned by the caller, or nil when the content cannot be accessed.
   Open question (f1d-probes.md, "proxy"): nil for discarded content is the documented "still
   has content", not measured. */
static id newContentProxy(id target)
{
    NSAutoContentAccessingProxy *proxy;

    if (![target beginContentAccess])
        return nil;
    proxy = [NSAutoContentAccessingProxy alloc];
    proxy->_target = [target retain];
    return proxy;
}

- (void)dealloc
{
    [_target endContentAccess];
    [_target release];
    [super dealloc];
}

/* The fast way: the message is sent again to the target, with no invocation made. */
- (id)forwardingTargetForSelector:(SEL)selector
{
    (void)selector;
    return _target;
}

/* NSProxy answers -isKindOfClass:, -respondsToSelector: and -conformsToProtocol: through these
   two, so they are the target's answers. */
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return [_target methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    [invocation invokeWithTarget:_target];
}

@end

@implementation NSObject (NSDiscardableContentProxy)

/* Documented: a proxy when the receiver adopts NSDiscardableContent and still has content. */
- (id)autoContentAccessingProxy
{
    if (![self conformsToProtocol:@protocol(NSDiscardableContent)])
        return nil;
    return [newContentProxy(self) autorelease];
}

@end

#pragma mark Purgeable data

@implementation NSPurgeableData {
    uint8_t *_bytes;      /* the region, or NULL while nothing was ever stored */
    NSUInteger _length;   /* the bytes of the region past it are zero */
    NSUInteger _capacity; /* the size of the region */
    /* The count, the flag and the state of the region change together, from any thread: NSCache
       discards from whichever thread trims it. */
    os_unfair_lock _lock;
    int32_t _accessCount;
    BOOL _discarded;
}

static void raiseNoAccess(id self, SEL selector) __attribute__((noreturn));
static void raiseNoAccess(id self, SEL selector)
{
    /* Open question (f1d-probes.md, "purgeable"): the name and text on macOS. */
    _NSRaise(NSGenericException,
             @"*** -[%s %s]: <%s: %p> accessed outside successful -beginContentAccess and "
             @"-endContentAccess calls.",
             object_getClassName(self), sel_getName(selector), object_getClassName(self), self);
}

static void raiseNoMemory(const char *className, SEL selector, NSUInteger length)
    __attribute__((noreturn));
static void raiseNoMemory(const char *className, SEL selector, NSUInteger length)
{
    _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for %lu bytes", className,
             sel_getName(selector), (unsigned long)length);
}

static void raiseTooLong(const char *className, SEL selector, NSUInteger length)
    __attribute__((noreturn));
static void raiseTooLong(const char *className, SEL selector, NSUInteger length)
{
    /* Open question (f1d-probes.md, "purgeable"): the name and text on macOS. */
    _NSRaise(NSMallocException, @"*** -[%s %s]: length %lu is too large", className,
             sel_getName(selector), (unsigned long)length);
}

/* The functions below are called with the lock held, or before the object is shared. */

static void dropRegion(NSPurgeableData *self)
{
    if (self->_bytes != NULL)
        vm_deallocate(mach_task_self(), (vm_address_t)self->_bytes, (vm_size_t)self->_capacity);
    self->_bytes = NULL;
    self->_capacity = 0;
    self->_length = 0;
}

/* Sets the state of the region and gives the one it had. NO when the kernel refuses. */
static BOOL setRegionState(NSPurgeableData *self, int state, int *before)
{
    int value = state;

    if (vm_purgable_control(mach_task_self(), (vm_address_t)self->_bytes, VM_PURGABLE_SET_STATE,
                            &value) != KERN_SUCCESS)
        return NO;
    if (before != NULL)
        *before = value & VM_PURGABLE_STATE_MASK;
    return YES;
}

/* Room for `needed` bytes, which is not above LONG_MAX: a larger region with the bytes copied.
   A new region is zero and nonvolatile, and this is only called while an access is held. */
static BOOL reserve(NSPurgeableData *self, NSUInteger needed)
{
    NSUInteger wanted = self->_capacity + self->_capacity / 2;
    vm_address_t address = 0;
    vm_size_t size;

    if (needed <= self->_capacity)
        return YES;
    if (wanted < needed || wanted > (NSUInteger)LONG_MAX)
        wanted = needed;
    size = ((vm_size_t)wanted + vm_page_size - 1) & ~((vm_size_t)vm_page_size - 1);
    if (vm_allocate(mach_task_self(), &address, size, VM_FLAGS_ANYWHERE | VM_FLAGS_PURGABLE) !=
        KERN_SUCCESS)
        return NO;
    if (self->_length > 0)
        memcpy((void *)address, self->_bytes, self->_length);
    if (self->_bytes != NULL)
        vm_deallocate(mach_task_self(), (vm_address_t)self->_bytes, (vm_size_t)self->_capacity);
    self->_bytes = (uint8_t *)address;
    self->_capacity = (NSUInteger)size;
    return YES;
}

- (instancetype)init
{
    return [self initWithCapacity:0];
}

/* -initWithLength: and -initWithBytes:length: of NSMutableData come here. */
- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    const char *const className = object_getClassName(self);

    if (capacity > (NSUInteger)LONG_MAX) {
        [self release];
        raiseTooLong(className, _cmd, capacity);
    }
    self = [super initWithCapacity:capacity];
    if (self != nil) {
        _lock = OS_UNFAIR_LOCK_INIT;
        /* Documented: a new object has its content accessed once. */
        _accessCount = 1;
        if (!reserve(self, capacity)) {
            [self release];
            raiseNoMemory(className, _cmd, capacity);
        }
    }
    return self;
}

- (void)dealloc
{
    dropRegion(self);
    [super dealloc];
}

#pragma mark The primitives of NSMutableData

- (NSUInteger)length
{
    os_unfair_lock_lock(&_lock);
    BOOL const accessed = _accessCount > 0;
    NSUInteger const length = _length;
    os_unfair_lock_unlock(&_lock);
    if (!accessed)
        raiseNoAccess(self, _cmd);
    return length;
}

- (const void *)bytes
{
    os_unfair_lock_lock(&_lock);
    BOOL const accessed = _accessCount > 0;
    const void *const bytes = _bytes;
    os_unfair_lock_unlock(&_lock);
    if (!accessed)
        raiseNoAccess(self, _cmd);
    return bytes;
}

- (void *)mutableBytes
{
    return (void *)[self bytes];
}

- (void)setLength:(NSUInteger)length
{
    BOOL accessed, stored = NO;

    if (length > (NSUInteger)LONG_MAX)
        raiseTooLong(object_getClassName(self), _cmd, length);
    os_unfair_lock_lock(&_lock);
    accessed = _accessCount > 0;
    if (accessed && reserve(self, length)) {
        /* What is cut off is cleared, so that growing again shows zeros. */
        if (length < _length)
            memset(_bytes + length, 0, _length - length);
        _length = length;
        stored = YES;
    }
    os_unfair_lock_unlock(&_lock);
    if (!accessed)
        raiseNoAccess(self, _cmd);
    if (!stored)
        raiseNoMemory(object_getClassName(self), _cmd, length);
}

#pragma mark NSDiscardableContent

- (BOOL)beginContentAccess
{
    BOOL accessed = NO;

    os_unfair_lock_lock(&_lock);
    if (!_discarded && _accessCount == 0 && _bytes != NULL) {
        int before = VM_PURGABLE_NONVOLATILE;

        /* The kernel says here whether it emptied the region while it was volatile. A region
           that cannot be made nonvolatile cannot be promised to the caller either. */
        if (!setRegionState(self, VM_PURGABLE_NONVOLATILE, &before) ||
            before == VM_PURGABLE_EMPTY) {
            dropRegion(self);
            _discarded = YES;
        }
    }
    if (!_discarded) {
        _accessCount++;
        accessed = YES;
    }
    os_unfair_lock_unlock(&_lock);
    return accessed;
}

- (void)endContentAccess
{
    BOOL balanced;

    os_unfair_lock_lock(&_lock);
    balanced = _accessCount > 0;
    /* If the kernel refuses, the region stays nonvolatile, which loses nothing. */
    if (balanced && --_accessCount == 0 && _bytes != NULL)
        setRegionState(self, VM_PURGABLE_VOLATILE, NULL);
    os_unfair_lock_unlock(&_lock);
    if (!balanced) {
        /* Open question (f1d-probes.md, "purgeable"): what macOS does here. */
        _NSRaise(NSGenericException,
                 @"*** -[%s endContentAccess]: called without successful matching "
                 @"-beginContentAccess",
                 object_getClassName(self));
    }
}

- (void)discardContentIfPossible
{
    os_unfair_lock_lock(&_lock);
    if (_accessCount == 0 && !_discarded) {
        dropRegion(self);
        _discarded = YES;
    }
    os_unfair_lock_unlock(&_lock);
}

- (BOOL)isContentDiscarded
{
    BOOL discarded;

    os_unfair_lock_lock(&_lock);
    if (!_discarded && _accessCount == 0 && _bytes != NULL) {
        int state = VM_PURGABLE_NONVOLATILE;

        if (vm_purgable_control(mach_task_self(), (vm_address_t)_bytes, VM_PURGABLE_GET_STATE,
                                &state) == KERN_SUCCESS &&
            (state & VM_PURGABLE_STATE_MASK) == VM_PURGABLE_EMPTY) {
            dropRegion(self);
            _discarded = YES;
        }
    }
    discarded = _discarded;
    os_unfair_lock_unlock(&_lock);
    return discarded;
}

@end
