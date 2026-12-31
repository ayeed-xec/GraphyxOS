/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <mach/vm_statistics.h>

#include "IOSurfaceKernel.h"

#define super OSObject

OSDefineMetaClassAndFinalStructors(IOSurface, OSObject);

static_assert(kIOSurfaceSharedPlanes == SURFACE_PLANES_MAX, "the same planes");
static_assert(sizeof(IOSurfaceState) == sizeof(surface_page) &&
                  offsetof(IOSurfaceState, seed) == offsetof(surface_page, seed) &&
                  offsetof(IOSurfaceState, inUse) == offsetof(surface_page, in_use),
              "the framework reads what the state writes");

static IOReturn answerOf(enum surface_result result)
{
    switch (result) {
    case SURFACE_OK:
        return kIOReturnSuccess;
    case SURFACE_NOT_PERMITTED:
        return kIOReturnNotPermitted;
    case SURFACE_NOT_READY:
        return kIOReturnNotReady;
    case SURFACE_NO_SPACE:
        return kIOReturnNoSpace;
    case SURFACE_BAD:
        break;
    }
    return kIOReturnBadArgument;
}

static void planeIn(const IOSurfacePlaneInfo *in, surface_plane *out)
{
    out->width = in->width;
    out->height = in->height;
    out->element_width = in->elementWidth;
    out->element_height = in->elementHeight;
    out->element_bytes = in->bytesPerElement;
    out->row_bytes = in->bytesPerRow;
    out->offset = in->offset;
    out->size = in->size;
}

static void planeOut(const surface_plane *in, IOSurfacePlaneInfo *out)
{
    out->width = in->width;
    out->height = in->height;
    out->elementWidth = in->element_width;
    out->elementHeight = in->element_height;
    out->bytesPerElement = in->element_bytes;
    out->bytesPerRow = in->row_bytes;
    out->offset = in->offset;
    out->size = in->size;
}

IOReturn IOSurface::make(const IOSurfaceCreateRequest *request, task_t owner, IOSurface **surface)
{
    IOSurface *made = OSTypeAlloc(IOSurface);
    IOReturn result = kIOReturnNoMemory;

    if (made && made->init())
        result = made->makeWithRequest(request, owner);
    if (result != kIOReturnSuccess)
        OSSafeReleaseNULL(made);
    *surface = made;
    return result;
}

IOReturn IOSurface::makeWithRequest(const IOSurfaceCreateRequest *request, task_t owner)
{
    surface_request wanted = {};

    if (request->cacheMode > kIOCopybackInnerCache ||
        (request->flags & ~(kIOSurfaceCreateGlobal | kIOSurfaceCreateOffsetsGiven |
                            kIOSurfaceCreateNoCasting)) != 0 ||
        request->planeCount > kIOSurfaceSharedPlanes)
        return kIOReturnBadArgument;
    planeIn(&request->whole, &wanted.whole);
    for (UInt32 i = 0; i < request->planeCount; i++)
        planeIn(&request->planes[i], &wanted.planes[i]);
    wanted.bytes = request->allocSize;
    wanted.plane_count = request->planeCount;
    wanted.offsets_given = (request->flags & kIOSurfaceCreateOffsetsGiven) != 0;
    if (!surface_layout_make(&wanted, &_layout))
        return kIOReturnBadArgument;
    _pixelFormat = request->pixelFormat;
    _cacheMode = request->cacheMode;
    _flags = request->flags;

    _lock = IOLockAlloc();
    /* Without an address in any task: who needs one maps it. New pages are zero. */
    _pixels = IOBufferMemoryDescriptor::inTaskWithOptions(
        TASK_NULL,
        kIODirectionInOut | kIOMemoryPageable | kIOMemoryPurgeable | kIOMemoryKernelUserShared |
            (request->cacheMode << kIOMapCacheShift),
        _layout.bytes, SURFACE_PAGE);
    _page = IOBufferMemoryDescriptor::inTaskWithOptions(
        kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, SURFACE_PAGE, SURFACE_PAGE);
    if (!_lock || !_pixels || !_page)
        return kIOReturnNoMemory;
    bzero(_page->getBytesNoCopy(), SURFACE_PAGE);
    surface_state_init(&_state, (surface_page *)_page->getBytesNoCopy());
    /* A kernel without this accounting says kIOReturnUnsupported, and it works without. */
    (void)_pixels->setOwnership(owner, VM_LEDGER_TAG_GRAPHICS, 0);
    return kIOReturnSuccess;
}

void IOSurface::free()
{
    OSSafeReleaseNULL(_pixels);
    OSSafeReleaseNULL(_page);
    OSSafeReleaseNULL(_values);
    if (_lock)
        IOLockFree(_lock);
    super::free();
}

void IOSurface::getInfo(IOSurfaceInfo *info) const
{
    bzero(info, sizeof(*info));
    planeOut(&_layout.whole, &info->whole);
    for (UInt32 i = 0; i < _layout.plane_count; i++)
        planeOut(&_layout.planes[i], &info->planes[i]);
    info->allocSize = _layout.bytes;
    info->planeCount = _layout.plane_count;
    info->pixelFormat = _pixelFormat;
    info->cacheMode = _cacheMode;
    info->identifier = number;
    info->flags = _flags;
}

IOReturn IOSurface::lock(surface_holder *holder, bool readOnly)
{
    IOLockLock(_lock);
    const enum surface_result result = surface_lock(&_state, holder, readOnly);
    IOLockUnlock(_lock);
    return answerOf(result);
}

IOReturn IOSurface::unlock(surface_holder *holder, bool readOnly)
{
    IOLockLock(_lock);
    const enum surface_result result = surface_unlock(&_state, holder, readOnly);
    IOLockUnlock(_lock);
    return answerOf(result);
}

IOReturn IOSurface::use(surface_holder *holder)
{
    IOLockLock(_lock);
    const enum surface_result result = surface_use(&_state, holder);
    IOLockUnlock(_lock);
    return answerOf(result);
}

IOReturn IOSurface::unuse(surface_holder *holder)
{
    IOLockLock(_lock);
    const enum surface_result result = surface_unuse(&_state, holder);
    IOLockUnlock(_lock);
    return answerOf(result);
}

void IOSurface::holderGone(surface_holder *holder)
{
    IOLockLock(_lock);
    surface_holder_gone(&_state, holder);
    IOLockUnlock(_lock);
}

IOReturn IOSurface::rightMade()
{
    IOLockLock(_lock);
    const enum surface_result result = surface_right_made(&_state);
    IOLockUnlock(_lock);
    return answerOf(result);
}

void IOSurface::rightGone()
{
    IOLockLock(_lock);
    surface_right_gone(&_state);
    IOLockUnlock(_lock);
}

/* The machine takes volatile memory without a word. */
void IOSurface::lookIfEmptied()
{
    IOOptionBits now = kIOMemoryPurgeableNonVolatile;

    if (_pixels->setPurgeable(kIOMemoryPurgeableKeepCurrent, &now) == kIOReturnSuccess &&
        now == kIOMemoryPurgeableEmpty)
        surface_emptied(&_state);
}

IOReturn IOSurface::setPurgeable(UInt32 asked, UInt32 *before)
{
    static const IOOptionBits states[] = {
        kIOMemoryPurgeableNonVolatile, /* SURFACE_NON_VOLATILE */
        kIOMemoryPurgeableVolatile,    /* SURFACE_VOLATILE */
        kIOMemoryPurgeableEmpty,       /* SURFACE_EMPTY */
    };
    IOOptionBits old = kIOMemoryPurgeableNonVolatile;
    IOReturn result;

    IOLockLock(_lock);
    lookIfEmptied();
    result = answerOf(surface_purge(&_state, asked, before));
    if (result == kIOReturnSuccess && asked != SURFACE_KEEP_CURRENT) {
        result = _pixels->setPurgeable(states[asked], &old);
        if (result != kIOReturnSuccess) {
            UInt32 failed;

            (void)surface_purge(&_state, *before, &failed);
        }
        else if (old == kIOMemoryPurgeableEmpty) {
            *before = SURFACE_EMPTY; /* also when it went since we looked */
        }
    }
    IOLockUnlock(_lock);
    return result;
}

IOReturn IOSurface::setValues(OSData *values, UInt32 edition)
{
    OSData *old = NULL;
    IOReturn result = kIOReturnBusy;

    IOLockLock(_lock);
    if (edition == _edition) {
        old = _values;
        values->retain();
        _values = values;
        _edition++;
        result = kIOReturnSuccess;
    }
    IOLockUnlock(_lock);
    OSSafeReleaseNULL(old);
    return result;
}

OSData *IOSurface::copyValues(UInt32 *edition)
{
    OSData *values;

    IOLockLock(_lock);
    values = _values;
    if (values)
        values->retain();
    *edition = _edition;
    IOLockUnlock(_lock);
    return values;
}
