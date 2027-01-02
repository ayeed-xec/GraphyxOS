/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IOSURFACEKERNEL_H
#define IOSURFACEKERNEL_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#include "IOSurfaceShared.h"

extern "C" {
#include "surface_layout.h"
#include "surface_state.h"
}

/* Docs/design/IOSURFACE.md. Locks, in the order they are taken: a client's, the
 * root's, a surface's. */

/* One surface. Its size, planes and memory never change. */
class IOSurface : public OSObject {
    OSDeclareFinalStructors(IOSurface);

  public:
    static IOReturn make(const IOSurfaceCreateRequest *request, task_t owner, IOSurface **surface);

    IOReturn lock(surface_holder *holder, bool readOnly);
    IOReturn unlock(surface_holder *holder, bool readOnly);
    IOReturn use(surface_holder *holder);
    IOReturn unuse(surface_holder *holder);
    IOReturn setPurgeable(UInt32 asked, UInt32 *before);
    IOReturn setValues(OSData *values, UInt32 edition);
    OSData *copyValues(UInt32 *edition); /* NULL: there are none */
    void holderGone(surface_holder *holder);
    IOReturn rightMade();
    void rightGone();

    void getInfo(IOSurfaceInfo *info) const;
    IOMemoryDescriptor *memory() const { return _pixels; }
    IOMemoryDescriptor *stateMemory() const { return _page; }
    bool isGlobal() const { return (_flags & kIOSurfaceCreateGlobal) != 0; }

    /* Of the root, under its lock. */
    IOSurface *next;
    UInt32 number;
    UInt32 holds;

  protected:
    void free() APPLE_KEXT_OVERRIDE;

  private:
    IOReturn makeWithRequest(const IOSurfaceCreateRequest *request, task_t owner);
    void lookIfEmptied();

    IOLock *_lock;
    surface_layout _layout;
    surface_state _state;
    IOBufferMemoryDescriptor *_pixels;
    IOBufferMemoryDescriptor *_page;
    OSData *_values;
    UInt32 _edition;
    UInt32 _pixelFormat;
    UInt32 _cacheMode;
    UInt32 _flags;
};

/* The service, and the table of all surfaces. One is in it while something holds it. */
class IOSurfaceRoot : public IOService {
    OSDeclareFinalStructors(IOSurfaceRoot);

  public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;

    IOReturn add(IOSurface *surface);                      /* with one hold */
    IOSurface *copyHeld(UInt32 number, bool onlyIfGlobal); /* with a hold more, or NULL */
    void hold(IOSurface *surface);                         /* by who has a hold */
    void unhold(IOSurface *surface);

  private:
    enum { kBuckets = 1024 };
    IOSurface **bucket(UInt32 number) { return &_buckets[number % kBuckets]; }

    IOLock *_lock;
    IOSurface *_buckets[kBuckets];
    UInt32 _last;
    UInt32 _count;
};

/* What a send right names. The kernel has the only reference and lets it go with the
 * last right, so its end is the right's. */
class IOSurfaceRight : public OSObject {
    OSDeclareFinalStructors(IOSurfaceRight);

  public:
    static IOSurfaceRight *withSurface(IOSurfaceRoot *root, IOSurface *surface);
    IOSurface *surface() const { return _surface; }

  protected:
    void free() APPLE_KEXT_OVERRIDE;

  private:
    IOSurfaceRoot *_root;
    IOSurface *_surface;
};

/* The connection of one process. */
class IOSurfaceClient : public IOUserClient2022 {
    OSDeclareFinalStructors(IOSurfaceClient);

  public:
    bool initWithTask(task_t task, void *security, UInt32 type,
                      OSDictionary *properties) APPLE_KEXT_OVERRIDE;
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    IOReturn clientClose() APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
                                 IOMemoryDescriptor **memory) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t selector,
                            IOExternalMethodArgumentsOpaque *args) APPLE_KEXT_OVERRIDE;
    IOExternalTrap *getTargetAndTrapForIndex(IOService **target, UInt32 index) APPLE_KEXT_OVERRIDE;

  private:
    enum { kBuckets = 64, kSurfacesMax = 16384 };
    struct Entry { /* of a surface it has, with one hold for all its references */
        Entry *next;
        IOSurface *surface;
        surface_holder holder;
        UInt32 references;
    };

    Entry **find(UInt64 number);                                    /* where it hangs, or NULL */
    IOReturn addReference(IOSurface *surface, IOSurfaceInfo *info); /* takes the hold */
    void removeEntry(Entry **where);
    /* what(entry) under the lock, or kIOReturnNotFound */
    template <typename What> IOReturn withEntry(UInt64 number, What what);
    IOSurface *copySurface(UInt64 number);

    static IOReturn create(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn lookup(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn lookupPort(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn releaseSurface(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn makePort(OSObject *target, void *, IOExternalMethodArguments *args);
    IOReturn lock(void *number, void *read, void *, void *, void *, void *);
    IOReturn unlock(void *number, void *read, void *, void *, void *, void *);
    IOReturn use(void *number, void *, void *, void *, void *, void *);
    IOReturn unuse(void *number, void *, void *, void *, void *, void *);
    static IOReturn setPurgeable(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn setValues(OSObject *target, void *, IOExternalMethodArguments *args);
    static IOReturn copyValues(OSObject *target, void *, IOExternalMethodArguments *args);

    IOLock *_lock;
    IOSurfaceRoot *_root;
    task_t _task;
    Entry *_buckets[kBuckets];
    UInt32 _count;
};

#endif
