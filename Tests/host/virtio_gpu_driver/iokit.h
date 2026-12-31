/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOST_IOKIT_H
#define HOST_IOKIT_H

/*
 * As much of IOKit as Kernel/Extensions/VirtIOGPU/src uses, for a test on the host:
 * written from the published headers' declarations. One thread, so a gate is a call.
 * Every allocation and every step that can fail asks may() first, and what the
 * device can reach comes from the model's memory and is poisoned when it is freed.
 */

#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "model.h"

typedef uint8_t UInt8;
typedef uint16_t UInt16;
typedef int16_t SInt16;
typedef uint32_t UInt32;
typedef int32_t SInt32;
typedef uint64_t UInt64;
typedef int8_t SInt8;
typedef int IOReturn;
typedef int kern_return_t;
typedef UInt32 IOOptionBits;
typedef UInt32 IOItemCount;
typedef uint64_t IOByteCount;
typedef uint64_t IOPhysicalAddress;
typedef uint64_t IOPhysicalLength;
typedef uint64_t mach_vm_address_t;
typedef uint64_t AbsoluteTime;
typedef uint64_t io_user_reference_t;
typedef io_user_reference_t OSAsyncReference64[8];
typedef unsigned char Boolean;
typedef void *task_t;

#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0
#define NSEC_PER_USEC 1000ull
#define PAGE_MASK 4095
#define page_size 4096
#define round_page(x) (((x) + 4095) & ~4095ull)
#define IOMin(a, b) ((a) < (b) ? (a) : (b))
#define LITTLE_ENDIAN 1234
#define KERNEL 1

/* IOReturn.h */
#define kIOReturnSuccess 0
#define kIOReturnError ((int)0xe00002bc)
#define kIOReturnNoMemory ((int)0xe00002bd)
#define kIOReturnNoResources ((int)0xe00002be)
#define kIOReturnNoDevice ((int)0xe00002c0)
#define kIOReturnBadArgument ((int)0xe00002c2)
#define kIOReturnExclusiveAccess ((int)0xe00002c5)
#define kIOReturnUnsupported ((int)0xe00002c7)
#define kIOReturnIOError ((int)0xe00002ca)
#define kIOReturnBusy ((int)0xe00002d5)
#define kIOReturnOffline ((int)0xe00002d7)
#define kIOReturnNotOpen ((int)0xe00002cd)
#define kIOReturnNotPrivileged ((int)0xe00002c1)
#define kIOReturnNotReady ((int)0xe00002d8)
#define kIOReturnAborted ((int)0xe00002eb)
#define kIOReturnUnsupportedMode ((int)0xe00002e6)

enum {
    kIODirectionOut = 2,
    kIODirectionInOut = 3,
    kIOMemoryPhysicallyContiguous = 0x10,
    kIOMemoryKernelUserShared = 0x20,
    kIOMemoryMapperNone = 0x800,
    kIOMapInhibitCache = 0x100,
    kIOMapDefaultCache = 0,
    kIOPCIConfigBaseAddress0 = 0x10,
    kIOInterruptTypePCIMessagedX = 0x20000,
};

/* Each step that can fail asks here; the test chooses the one that does. */
extern int steps, failing;
static inline bool may()
{
    return steps++ != failing;
}

#define OSDeclareDefaultStructors(type)                                                            \
  public:                                                                                          \
    type() {}                                                                                      \
                                                                                                   \
  protected:                                                                                       \
    ~type() override {}
#define OSDefineMetaClassAndStructors(type, parent)
#define OSDynamicCast(type, object) dynamic_cast<type *>(object)
#define OSTypeAlloc(type) (may() ? new (std::nothrow) type : NULL)

/* A member as a plain function whose first argument is the object. */
template <auto F> struct Member;
template <class C, class R, class... A, R (C::*F)(A...)> struct Member<F> {
    static R call(class OSObject *self, A... a);
};
#define OSMemberFunctionCast(type, self, function) ((type)(&Member<function>::call))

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
    virtual bool init() { return true; }
    void retain() const { references++; }
    void release() const
    {
        if (--references == 0)
            const_cast<OSObject *>(this)->free();
    }
    virtual void free() { delete this; }

  protected:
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

template <class C, class R, class... A, R (C::*F)(A...)> R Member<F>::call(OSObject *self, A... a)
{
    return (static_cast<C *>(self)->*F)(a...);
}

class OSDictionary : public OSObject {};
class OSBoolean : public OSObject {};
extern OSBoolean *const kOSBooleanTrue, *const kOSBooleanFalse;
class OSSymbol : public OSObject {};
class OSData : public OSObject {
  public:
    UInt64 value;
    unsigned getLength() const { return sizeof(value); }
    const void *getBytesNoCopy() const { return &value; }
};

/* Memory. */
extern struct model model;
uint8_t *model_allocate(size_t size); /* of the model's memory, NULL: too much */
void model_release(uint8_t *memory, size_t size);
extern void *const kernel_task;

extern uint8_t registers[]; /* what the driver writes to and reads from */
extern size_t register_bytes;
class IOMemoryMap : public OSObject {
  public:
    IOByteCount getLength() { return register_bytes; }
    mach_vm_address_t getVirtualAddress() { return (mach_vm_address_t)registers; }
};
class IOMemoryDescriptor : public OSObject {
  public:
    virtual IOPhysicalAddress getPhysicalSegment(IOByteCount offset, IOPhysicalLength *length,
                                                 IOOptionBits options = 0) = 0;
    virtual IOByteCount getLength() const = 0;
};
class IODeviceMemory : public IOMemoryDescriptor {
  public:
    UInt64 base, size;
    IOPhysicalAddress getPhysicalSegment(IOByteCount, IOPhysicalLength *, IOOptionBits) override
    {
        return base;
    }
    IOByteCount getLength() const override { return size; }
};
class IOBufferMemoryDescriptor : public IOMemoryDescriptor {
  public:
    static IOBufferMemoryDescriptor *inTaskWithOptions(void *task, IOOptionBits options,
                                                       size_t size, size_t alignment);
    static IOBufferMemoryDescriptor *inTaskWithPhysicalMask(void *task, IOOptionBits options,
                                                            size_t size, mach_vm_address_t mask);
    bool allocate(size_t size, bool contiguous);
    void free() override;
    void *getBytesNoCopy() { return memory; }
    /* In two pieces, unless it was asked for in one. */
    IOPhysicalAddress getPhysicalSegment(IOByteCount offset, IOPhysicalLength *length,
                                         IOOptionBits options = 0) override;
    IOByteCount getLength() const override { return size; }

  private:
    uint8_t *memory;
    size_t size;
    bool contiguous;
};
class IOSubMemoryDescriptor : public IOMemoryDescriptor {
  public:
    static IOSubMemoryDescriptor *withSubRange(IOMemoryDescriptor *of, IOByteCount offset,
                                               IOByteCount length, IOOptionBits options);
    void free() override;
    IOPhysicalAddress getPhysicalSegment(IOByteCount offset, IOPhysicalLength *length,
                                         IOOptionBits options) override
    {
        return parent->getPhysicalSegment(offset, length, options);
    }
    IOByteCount getLength() const override { return parent->getLength(); }

  private:
    IOMemoryDescriptor *parent;
};
static inline void *IOMallocZeroData(size_t size)
{
    if (!may())
        return NULL;
    objects++;
    return calloc(1, size);
}
static inline void IOFreeData(void *p, size_t)
{
    objects--;
    ::free(p);
}

/* The registry and the platform. */
#define gIODTPlane NULL
class IORegistryEntry : public OSObject {
  public:
    static IORegistryEntry *fromPath(const char *path, const void *plane);
    OSData *getProperty(const char *name) const;
    void setProperty(const char *, OSObject *) {}
    void setProperty(const char *, unsigned long long, unsigned) {}
};
struct PE_Video {
    unsigned long v_baseAddr, v_rowBytes, v_width, v_height, v_depth, v_display;
    unsigned long v_scale;
};
enum { kPEDisableScreen = 1, kPEEnableScreen, kPEAcquireScreen, kPEReleaseScreen };
enum { kPEPanicBegin = 5, kPEPanicEnd = 6 };
#define kPEScaleFactor1x 1
#define kIOPlatformPanicActionKey "IOPlatformPanicAction"
extern const OSSymbol *gIOPlatformPanicActionKey;
class Platform {
  public:
    PE_Video video; /* where the kernel draws its text */
    int getConsoleInfo(PE_Video *info)
    {
        *info = video;
        return 0;
    }
    int setConsoleInfo(PE_Video *info, unsigned)
    {
        if (info)
            video = *info;
        return 0;
    }
};
extern Platform platform;

class IOService : public IORegistryEntry {
  public:
    virtual bool start(IOService *) { return may(); }
    virtual void stop(IOService *) {}
    virtual bool terminate(IOOptionBits = 0) { return true; }
    bool attach(IOService *) { return may(); }
    void detach(IOService *) {}
    bool isInactive() const { return false; }
    static Platform *getPlatform() { return &platform; }
    virtual IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *)
    {
        return kIOReturnUnsupported;
    }
    virtual IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, class IOUserClient **)
    {
        return kIOReturnUnsupported;
    }
};

class IOPCIDevice : public IOService {
  public:
    IODeviceMemory *bar;
    bool leads; /* the device may use the bus */
    void setMemoryEnable(bool) {}
    void setBusLeadEnable(bool on) { leads = on; }
    IOMemoryMap *mapDeviceMemoryWithRegister(UInt8, IOOptionBits);
    UInt32 configRead32(UInt8 offset);
    IOReturn getInterruptType(int source, int *type)
    {
        *type = kIOInterruptTypePCIMessagedX;
        return source == 0 ? kIOReturnSuccess : kIOReturnNoResources;
    }
    IOItemCount getDeviceMemoryCount() { return 1; }
    IODeviceMemory *getDeviceMemoryWithIndex(unsigned) { return bar; }
};

/* An IOMMU, when there is one. */
class IOMapper : public IOService {
  public:
    static IOMapper *gSystem;
    static void checkForSystemMapper() {}
    static IOMapper *copyMapperForDevice(IOService *device);
};

/* Events. */
class IOEventSource : public OSObject {
  public:
    OSObject *owner;
};
class IOWorkLoop : public OSObject {
  public:
    static IOWorkLoop *workLoop();
    IOReturn addEventSource(IOEventSource *source)
    {
        int i = 0;

        if (!may())
            return kIOReturnNoResources;
        while (sources[i])
            i++;
        sources[i] = source;
        source->retain();
        return kIOReturnSuccess;
    }
    IOReturn removeEventSource(IOEventSource *source);
    void free() override;

  private:
    IOEventSource *sources[4];
};
class IOCommandGate : public IOEventSource {
  public:
    typedef IOReturn (*Action)(OSObject *, void *, void *, void *, void *);
    static IOCommandGate *commandGate(OSObject *owner);
    IOReturn runAction(Action action, void *a, void *b, void *c, void *d)
    {
        return action(owner, a, b, c, d);
    }
};
class IOTimerEventSource : public IOEventSource {
  public:
    typedef void (*Action)(OSObject *, IOTimerEventSource *);
    static IOTimerEventSource *timerEventSource(OSObject *owner, Action action);
    void free() override;
    void wakeAtTime(AbsoluteTime when) { due = when; }
    void cancelTimeout() { due = 0; }
    void fire()
    {
        due = 0;
        action(owner, this);
    }
    Action action;
    UInt64 due;
};
extern bool eager; /* the device interrupts as soon as it may */
class IOInterruptEventSource : public IOEventSource {
  public:
    typedef void (*Action)(OSObject *, IOInterruptEventSource *, int);
    static IOInterruptEventSource *interruptEventSource(OSObject *owner, Action action,
                                                        IOService *provider, int index);
    void free() override;
    void enable()
    {
        on = true;
        if (eager)
            fire();
    }
    void disable() { on = false; }
    void fire()
    {
        if (on)
            action(owner, this, 1);
    }
    Action action;
    bool on;
};

/* Time. */
uint64_t mach_absolute_time(void);
static inline void absolutetime_to_nanoseconds(uint64_t from, uint64_t *to)
{
    *to = from;
}
static inline void clock_interval_to_absolutetime_interval(UInt32 n, unsigned long long unit,
                                                           uint64_t *to)
{
    *to = n * unit;
}
/* The device works while the driver waits. */
static inline void IODelay(unsigned)
{
    const struct vgpu_host host = model_host(&model);

    host.pause(host.context);
}
static inline void IOSleep(unsigned)
{
    IODelay(0);
}
static inline void IOLog(const char *, ...) {}
int sysctlbyname(const char *name, void *old, size_t *length, void *now, size_t size);

/* The family. What it does itself is not part of the test. */
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <IOKit/graphics/IOGraphicsTypesPrivate.h>
#define kIODDCBlockTypeEDID 0
typedef void (*IOFBInterruptProc)(OSObject *target, void *ref);
class IOFramebuffer : public IOService {
  public:
    virtual bool isConsoleDevice() { return false; }
    virtual IODeviceMemory *getApertureRange(IOPixelAperture) = 0;
    virtual const char *getPixelFormats() = 0;
    virtual IOItemCount getDisplayModeCount() = 0;
    virtual IOReturn getDisplayModes(IODisplayModeID *) = 0;
    virtual IOReturn getInformationForDisplayMode(IODisplayModeID, IODisplayModeInformation *) = 0;
    virtual UInt64 getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex) = 0;
    virtual IOReturn getPixelInformation(IODisplayModeID, IOIndex, IOPixelAperture,
                                         IOPixelInformation *) = 0;
    virtual IOReturn getCurrentDisplayMode(IODisplayModeID *, IOIndex *) = 0;
    virtual IOReturn setDisplayMode(IODisplayModeID, IOIndex) = 0;
    virtual IOReturn getStartupDisplayMode(IODisplayModeID *, IOIndex *) = 0;
    virtual IOReturn getTimingInfoForDisplayMode(IODisplayModeID, IOTimingInformation *) = 0;
    virtual IOReturn connectFlags(IOIndex, IODisplayModeID, IOOptionBits *) = 0;
    virtual IOReturn getAttribute(IOSelect, uintptr_t *) { return kIOReturnUnsupported; }
    virtual IOReturn setAttribute(IOSelect, uintptr_t) { return kIOReturnUnsupported; }
    virtual IOReturn getAttributeForConnection(IOIndex, IOSelect, uintptr_t *)
    {
        return kIOReturnUnsupported;
    }
    virtual bool hasDDCConnect(IOIndex) { return false; }
    virtual IOReturn getDDCBlock(IOIndex, UInt32, IOSelect, IOOptionBits, UInt8 *, IOByteCount *)
    {
        return kIOReturnUnsupported;
    }
    virtual IOReturn setCursorImage(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setCursorState(SInt32, SInt32, bool) { return kIOReturnUnsupported; }
    virtual IOReturn registerForInterruptType(IOSelect, IOFBInterruptProc, OSObject *, void *,
                                              void **)
    {
        return kIOReturnUnsupported;
    }
    virtual IOReturn unregisterInterrupt(void *) { return kIOReturnUnsupported; }
    virtual IOReturn setInterruptState(void *, UInt32) { return kIOReturnUnsupported; }
    /* A white square of 16 pixels. */
    bool convertCursorImage(void *, IOHardwareCursorDescriptor *, IOHardwareCursorInfo *info)
    {
        info->cursorWidth = info->cursorHeight = 16;
        memset(info->hardwareCursorData, 0xff, 16 * 16 * 4);
        return true;
    }
};

/* Connections. */
#define kIOClientPrivilegeAdministrator "root"
#define kIOUserClientEntitlementsKey "IOUserClientEntitlements"
#define kIOUserClientDefaultLockingKey "IOUserClientDefaultLocking"
#define kIOUserClientDefaultLockingSetPropertiesKey "IOUserClientDefaultLockingSetProperties"
#define kIOUserClientDefaultLockingSingleThreadExternalMethodKey                                   \
    "IOUserClientDefaultLockingSingleThreadExternalMethod"
#define kIOUCVariableStructureSize 0xffffffffu
struct IOExternalMethodArguments {
    unsigned asyncWakePort;
    io_user_reference_t *asyncReference;
    const uint64_t *scalarInput;
    const void *structureInput;
    uint32_t structureInputSize;
    IOMemoryDescriptor *structureInputDescriptor;
    void *structureOutput;
};
struct IOExternalMethodArgumentsOpaque;
struct IOExternalMethodDispatch2022 {
    IOReturn (*function)(OSObject *, void *, IOExternalMethodArguments *);
    uint32_t scalarsIn, structureIn, scalarsOut, structureOut;
    bool async;
    const char *entitlement;
};
extern int answers;
extern IOReturn answered;
class IOUserClient : public IOService {
  public:
    static IOReturn clientHasPrivilege(void *, const char *) { return kIOReturnSuccess; }
    /* What the task has been signed with, for the caller to release. NULL: not that key. */
    static OSObject *copyClientEntitlement(task_t, const char *key);
    virtual bool initWithTask(task_t, void *, UInt32, OSDictionary *) { return may() && init(); }
    virtual IOReturn clientClose() { return kIOReturnSuccess; }
    virtual IOReturn clientMemoryForType(UInt32, IOOptionBits *, IOMemoryDescriptor **)
    {
        return kIOReturnUnsupported;
    }
    static IOReturn sendAsyncResult64(OSAsyncReference64 reference, IOReturn result,
                                      io_user_reference_t *arguments, UInt32 count);
    static IOReturn releaseAsyncReference64(OSAsyncReference64) { return kIOReturnSuccess; }
};
class IOUserClient2022 : public IOUserClient {
  public:
    virtual IOReturn externalMethod(uint32_t, IOExternalMethodArgumentsOpaque *)
    {
        return kIOReturnUnsupported;
    }
    IOReturn dispatchExternalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *args,
                                    const IOExternalMethodDispatch2022 *methods, size_t count,
                                    OSObject *target, void *reference)
    {
        if (selector >= count)
            return kIOReturnBadArgument;
        return methods[selector].function(target, reference, (IOExternalMethodArguments *)args);
    }
};

#endif
