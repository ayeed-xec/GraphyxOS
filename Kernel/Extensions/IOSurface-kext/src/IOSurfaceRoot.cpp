/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "IOSurfaceKernel.h"

#define super IOService

OSDefineMetaClassAndFinalStructors(IOSurfaceRoot, IOService);
OSDefineMetaClassAndFinalStructors(IOSurfaceRight, OSObject);

bool IOSurfaceRoot::start(IOService *provider)
{
    if (!super::start(provider))
        return false;
    _lock = IOLockAlloc();
    if (!_lock) {
        super::stop(provider);
        return false;
    }
    registerService();
    return true;
}

void IOSurfaceRoot::free()
{
    if (_lock)
        IOLockFree(_lock);
    super::free();
}

IOReturn IOSurfaceRoot::add(IOSurface *surface)
{
    IOLockLock(_lock);
    if (_count == kIOSurfaceNumberMax) {
        IOLockUnlock(_lock);
        return kIOReturnNoSpace;
    }
    for (;;) { /* a number comes again only after all others */
        _last = _last == kIOSurfaceNumberMax ? 1 : _last + 1;
        const IOSurface *other = *bucket(_last);
        while (other && other->number != _last)
            other = other->next;
        if (!other)
            break;
    }
    surface->number = _last;
    surface->holds = 1;
    surface->retain();
    surface->next = *bucket(_last);
    *bucket(_last) = surface;
    _count++;
    IOLockUnlock(_lock);
    return kIOReturnSuccess;
}

IOSurface *IOSurfaceRoot::copyHeld(UInt32 number, bool onlyIfGlobal)
{
    IOSurface *surface;

    IOLockLock(_lock);
    surface = *bucket(number);
    while (surface && surface->number != number)
        surface = surface->next;
    if (surface && (!onlyIfGlobal || surface->isGlobal()))
        surface->holds++;
    else
        surface = NULL;
    IOLockUnlock(_lock);
    return surface;
}

void IOSurfaceRoot::hold(IOSurface *surface)
{
    IOLockLock(_lock);
    surface->holds++;
    IOLockUnlock(_lock);
}

void IOSurfaceRoot::unhold(IOSurface *surface)
{
    bool last;

    IOLockLock(_lock);
    last = --surface->holds == 0;
    if (last) {
        IOSurface **where = bucket(surface->number);

        while (*where != surface)
            where = &(*where)->next;
        *where = surface->next;
        _count--;
    }
    IOLockUnlock(_lock);
    if (last)
        surface->release();
}

#undef super
#define super OSObject

IOSurfaceRight *IOSurfaceRight::withSurface(IOSurfaceRoot *root, IOSurface *surface)
{
    IOSurfaceRight *right = OSTypeAlloc(IOSurfaceRight);

    if (!right)
        return NULL;
    if (!right->init() || surface->rightMade() != kIOReturnSuccess) {
        right->release();
        return NULL;
    }
    root->hold(surface);
    root->retain();
    right->_root = root;
    right->_surface = surface;
    return right;
}

void IOSurfaceRight::free()
{
    if (_surface) {
        _surface->rightGone();
        _root->unhold(_surface);
        _root->release();
    }
    super::free();
}

/* What Kernel/kext.sh names in the module's kmod_info. */
extern "C" kern_return_t IOSurface_start(struct kmod_info *, void *);
extern "C" kern_return_t IOSurface_stop(struct kmod_info *, void *);

extern "C" kern_return_t IOSurface_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t IOSurface_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
