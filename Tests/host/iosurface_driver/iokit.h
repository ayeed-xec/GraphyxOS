/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOST_IOKIT_H
#define HOST_IOKIT_H

/*
 * As much of IOKit as Kernel/Extensions/IOSurface-kext/src uses, for a test on the host:
 * written from the published headers' declarations. One thread; a lock that is taken
 * twice, or in another order than the driver's, ends the test. Every allocation that
 * can fail asks may() first.
 */

#include <new>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef uint32_t UInt32;
typedef uint64_t UInt64;
typedef int IOReturn;
typedef UInt32 IOOptionBits;
typedef uint64_t IOByteCount;
typedef uint32_t mach_port_name_t;
typedef struct task *task_t;
#define TASK_NULL ((task_t)NULL)
extern task_t const kernel_task;

#define MACH_PORT_NULL 0
#define MACH_PORT_VALID(name) ((name) != 0 && (name) != UINT32_MAX)

/* IOReturn.h */
typedef int kern_return_t;
#define KERN_SUCCESS 0
#define kIOReturnSuccess 0
#define kIOReturnError ((int)0xe00002bc)
#define kIOReturnNoMemory ((int)0xe00002bd)
#define kIOReturnNoResources ((int)0xe00002be)
#define kIOReturnBadArgument ((int)0xe00002c2)
#define kIOReturnVMError ((int)0xe00002c8)
#define kIOReturnBusy ((int)0xe00002d5)
#define kIOReturnNotReady ((int)0xe00002d8)
#define kIOReturnNotAttached ((int)0xe00002d9)
#define kIOReturnNoSpace ((int)0xe00002db)
#define kIOReturnNotPermitted ((int)0xe00002e2)
#define kIOReturnNotFound ((int)0xe00002f0)

enum {
    kIODirectionIn = 1,
    kIODirectionOut = 2,
    kIODirectionInOut = 3,
    kIOMemoryPageable = 0x400,
    kIOMemoryPurgeable = 0x40000,
    kIOMemoryKernelUserShared = 0x10000,
    kIOMapReadOnly = 0x1000,
    kIOMapCacheShift = 8,
    kIOCopybackInnerCache = 5,
    kIOMemoryPurgeableKeepCurrent = 1,
    kIOMemoryPurgeableNonVolatile = 2,
    kIOMemoryPurgeableVolatile = 3,
    kIOMemoryPurgeableEmpty = 4,
};

extern int steps, failing; /* each step that can fail; the test chooses the one that does */
static inline bool may()
{
    return steps++ != failing;
}

#define APPLE_KEXT_OVERRIDE override
#define OSDeclareFinalStructors(type)                                                              \
  public:                                                                                          \
    type() {}                                                                                      \
                                                                                                   \
  protected:                                                                                       \
    ~type() override {}
#define OSDefineMetaClassAndFinalStructors(type, parent)                                           \
    static_assert(sizeof(type) >= sizeof(parent), "a class of its parent's")
#define OSDynamicCast(type, object) dynamic_cast<type *>(object)
#define OSTypeAlloc(type) (may() ? new (std::nothrow) type : NULL)

extern int objects;
class OSObject {
  public:
    /* Zeroed, as the kernel does it (and built with -fno-lifetime-dse). */
    static void *operator new(size_t size, const std::nothrow_t &) noexcept
    {
        return calloc(1, size);
    }
    static void operator delete(void *p) { ::free(p); }
    static void operator delete(void *p, const std::nothrow_t &) { ::free(p); }
    virtual bool init() { return may(); }
    void retain() const { references++; }
    void release() const
    {
        if (--references == 0)
            const_cast<OSObject *>(this)->free();
    }
    int getRetainCount() const { return references; }

  protected:
    virtual void free() { delete this; }
    OSObject() : references(1) { objects++; }
    virtual ~OSObject() { objects--; }

  private:
    mutable int references;
};
#define OSSafeReleaseNULL(object)                                                                  \
    do {                                                                                           \
        if (object)                                                                                \
            (object)->release();                                                                   \
        (object) = NULL;                                                                           \
    } while (0)

class OSDictionary : public OSObject {};
class OSBoolean : public OSObject {};
extern OSBoolean *const kOSBooleanTrue, *const kOSBooleanFalse;
class OSData : public OSObject {
  public:
    static OSData *withCapacity(unsigned int capacity);
    bool appendBytes(const void *from, unsigned int count); /* NULL: zeroes */
    unsigned int getLength() const { return length; }
    const void *getBytesNoCopy() const { return bytes; }

  protected:
    void free() override;

  private:
    uint8_t *bytes;
    unsigned int length;
};

/* Locks. */
struct IOLock {
    bool held;
    unsigned int rank; /* a client's, the root's, a surface's: in the order they are made */
};
IOLock *IOLockAlloc();
void IOLockFree(IOLock *lock);
void IOLockLock(IOLock *lock);
void IOLockUnlock(IOLock *lock);

#define IOMallocType(type) ((type *)calloc(1, sizeof(type)))
#define IOFreeType(p, type) ::free((type *)(p))

/* Memory. */
class IOMemoryDescriptor : public OSObject {
  public:
    IOByteCount getLength() const { return size; }
    IOReturn prepare(UInt32 direction);
    IOReturn complete(UInt32 direction);
    IOByteCount readBytes(IOByteCount offset, void *to, IOByteCount count);
    IOByteCount writeBytes(IOByteCount offset, const void *from, IOByteCount count);
    static IOMemoryDescriptor *withBytes(void *bytes, IOByteCount count); /* of the test */

  protected:
    void free() override;
    uint8_t *memory;
    IOByteCount size;
    bool borrowed;
    int prepared;
};
class IOBufferMemoryDescriptor : public IOMemoryDescriptor {
  public:
    static IOBufferMemoryDescriptor *inTaskWithOptions(task_t task, IOOptionBits options,
                                                       size_t size, size_t alignment);
    void *getBytesNoCopy() { return in_kernel ? memory : NULL; }
    IOReturn setPurgeable(IOOptionBits state, IOOptionBits *old);
    IOReturn setOwnership(task_t owner, int tag, IOOptionBits options);
    IOOptionBits purgeable; /* the test makes it empty */
    IOOptionBits options;
    task_t owner;

  private:
    bool in_kernel;
};

/* Services and connections. */
#define kIOUserClientEntitlementsKey "IOUserClientEntitlements"
#define kIOUserClientDefaultLockingKey "IOUserClientDefaultLocking"
#define kIOUserClientDefaultLockingSetPropertiesKey "IOUserClientDefaultLockingSetProperties"
#define kIOUserClientDefaultLockingSingleThreadExternalMethodKey                                   \
    "IOUserClientDefaultLockingSingleThreadExternalMethod"
class IOService : public OSObject {
  public:
    virtual bool start(IOService *) { return may(); }
    virtual void stop(IOService *) {}
    void setProperty(const char *, OSObject *) { settings++; }
    void registerService() {}
    bool isInactive() const { return inactive; }
    virtual bool terminate(IOOptionBits = 0);
    int settings;
    bool inactive;
    IOService *under;
};

struct IOExternalMethodArguments {
    const uint64_t *scalarInput;
    uint32_t scalarInputCount;
    const void *structureInput;
    uint32_t structureInputSize;
    IOMemoryDescriptor *structureInputDescriptor;
    uint64_t *scalarOutput;
    uint32_t scalarOutputCount;
    void *structureOutput;
    uint32_t structureOutputSize;
    IOMemoryDescriptor *structureOutputDescriptor;
};
struct IOExternalMethodArgumentsOpaque : IOExternalMethodArguments {};
struct IOExternalMethodDispatch2022 {
    IOReturn (*function)(OSObject *target, void *reference, IOExternalMethodArguments *arguments);
    uint32_t checkScalarInputCount;
    uint32_t checkStructureInputSize;
    uint32_t checkScalarOutputCount;
    uint32_t checkStructureOutputSize;
    bool allowAsync;
    const char *checkEntitlement;
};
#define kIOUCVariableStructureSize 0xffffffffu
typedef IOReturn (IOService::*IOTrap)(void *, void *, void *, void *, void *, void *);
struct IOExternalTrap {
    IOService *object;
    IOTrap func;
};

class IOUserClient2022 : public IOService {
  public:
    virtual IOExternalTrap *getTargetAndTrapForIndex(IOService **target, UInt32 index) = 0;
    virtual bool initWithTask(task_t, void *, UInt32, OSDictionary *) { return init(); }
    virtual IOReturn clientClose() { return kIOReturnSuccess; }
    virtual IOReturn clientMemoryForType(UInt32, IOOptionBits *, IOMemoryDescriptor **) = 0;
    virtual IOReturn externalMethod(uint32_t, IOExternalMethodArgumentsOpaque *) = 0;
    static IOReturn copyPortNameForObjectInTask(task_t task, OSObject *object,
                                                mach_port_name_t *name);
    static IOReturn copyObjectForPortNameInTask(task_t task, mach_port_name_t name,
                                                OSObject **object);

  protected:
    IOReturn dispatchExternalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *arguments,
                                    const IOExternalMethodDispatch2022 methods[], size_t count,
                                    OSObject *target, void *reference);
};

#endif
