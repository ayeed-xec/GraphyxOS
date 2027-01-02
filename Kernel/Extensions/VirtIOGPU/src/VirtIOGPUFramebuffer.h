/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef VIRTIOGPUFRAMEBUFFER_H
#define VIRTIOGPUFRAMEBUFFER_H

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/graphics/IOFramebuffer.h>
#include <IOKit/graphics/IOFramebufferModes.h>
#include <IOKit/graphics/IOFramebufferSwap.h>
#include <IOKit/pci/IOPCIDevice.h>

#include "virtio_gpu.h"

class VirtIOGPUFramebuffer;

/*
 * A picture in RAM, in as many pieces as there are. What is drawn in place, with
 * nobody saying when, has a second memory beside it that the device reads.
 */
class PixelMemory : public OSObject {
    OSDeclareDefaultStructors(PixelMemory);

  public:
    static PixelMemory *withSize(UInt32 width, UInt32 height, bool drawnInPlace = false);
    /* Only for one drawn in place: false when nothing changed. */
    bool copyChanges(struct vgpu_rect *changed);
    void free() override;

    UInt32 width, height;
    UInt32 device; /* what the device calls it, 0: it does not know it */
    IOBufferMemoryDescriptor *pixels;
    IOBufferMemoryDescriptor *sent;    /* what the device reads, NULL: the pixels */
    IOBufferMemoryDescriptor *entries; /* struct vgpu_entry, contiguous */
    UInt64 entriesBus;
    UInt32 entryCount;
};

/* The connection of IOFramebufferSwap.h. */
class VirtIOGPUSwapClient : public IOUserClient2022 {
    OSDeclareDefaultStructors(VirtIOGPUSwapClient);

  public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
                                 IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArgumentsOpaque *args) override;

    /* Answers a present once, and lets the caller's port go. */
    static void answer(OSAsyncReference64 reference, IOReturn result, UInt64 cookie);

  private:
    static IOReturn getInfo(OSObject *target, void *reference, IOExternalMethodArguments *args);
    static IOReturn present(OSObject *target, void *reference, IOExternalMethodArguments *args);

    VirtIOGPUFramebuffer *_owner;
};

/*
 * A virtio-gpu device as an IOFramebuffer (ADR-614 to ADR-616). The device has no
 * memory of its own that is seen on the screen: the framebuffer the family maps is
 * RAM. A timer looks there 60 times a second while the kernel or a program draws,
 * and less often when nobody does, and sends the rows that changed. A swap client's buffers go when
 * they are finished instead.
 *
 * The family calls with its own locks held; everything that touches the device then
 * runs on this driver's work loop, which never calls into the family's locks.
 */
class VirtIOGPUFramebuffer : public IOFramebuffer {
    OSDeclareDefaultStructors(VirtIOGPUFramebuffer);

  public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    bool isConsoleDevice() override;
    IODeviceMemory *getApertureRange(IOPixelAperture aperture) override;
    const char *getPixelFormats() override;
    IOItemCount getDisplayModeCount() override;
    IOReturn getDisplayModes(IODisplayModeID *modes) override;
    IOReturn getInformationForDisplayMode(IODisplayModeID mode,
                                          IODisplayModeInformation *info) override;
    UInt64 getPixelFormatsForDisplayMode(IODisplayModeID mode, IOIndex depth) override;
    IOReturn getPixelInformation(IODisplayModeID mode, IOIndex depth, IOPixelAperture aperture,
                                 IOPixelInformation *info) override;
    IOReturn getCurrentDisplayMode(IODisplayModeID *mode, IOIndex *depth) override;
    IOReturn setDisplayMode(IODisplayModeID mode, IOIndex depth) override;
    IOReturn getStartupDisplayMode(IODisplayModeID *mode, IOIndex *depth) override;
    IOReturn getTimingInfoForDisplayMode(IODisplayModeID mode, IOTimingInformation *info) override;
    IOReturn connectFlags(IOIndex connection, IODisplayModeID mode, IOOptionBits *flags) override;
    IOReturn getAttribute(IOSelect attribute, uintptr_t *value) override;
    IOReturn setAttribute(IOSelect attribute, uintptr_t value) override;
    IOReturn getAttributeForConnection(IOIndex connection, IOSelect attribute,
                                       uintptr_t *value) override;
    bool hasDDCConnect(IOIndex connection) override;
    IOReturn getDDCBlock(IOIndex connection, UInt32 number, IOSelect type, IOOptionBits options,
                         UInt8 *data, IOByteCount *length) override;
    IOReturn setCursorImage(void *image) override;
    IOReturn setCursorState(SInt32 x, SInt32 y, bool visible) override;
    IOReturn registerForInterruptType(IOSelect type, IOFBInterruptProc proc, OSObject *target,
                                      void *ref, void **interrupt) override;
    IOReturn unregisterInterrupt(void *interrupt) override;
    IOReturn setInterruptState(void *interrupt, UInt32 state) override;
    IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties,
                           IOUserClient **client) override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3,
                                  void *p4) override;

    /* For the swap client, from any thread. */
    IOReturn swapOpen(VirtIOGPUSwapClient *client);
    void swapClose(VirtIOGPUSwapClient *client);
    /* For the one that is open; anybody else gets kIOReturnNotOpen. */
    IOReturn swapInfo(VirtIOGPUSwapClient *client, IOFBSwapInfo *info);
    struct SwapMemory {
        UInt32 buffer;
        IOMemoryDescriptor *memory;
    };
    IOReturn swapMemory(VirtIOGPUSwapClient *client, SwapMemory *memory);
    struct SwapFrame {
        UInt32 buffer, generation;
        UInt64 cookie;
        UInt32 count;
        struct vgpu_rect rects[kIOFBSwapMaxRects];
        OSAsyncReference64 reference;
    };
    IOReturn swapPresent(VirtIOGPUSwapClient *client, SwapFrame *frame);

  private:
    enum {
        kFrameUS = 16667,            /* 60 pictures a second */
        kStillUS = 6 * kFrameUS,     /* how often to look when nobody draws, */
        kStillFrames = 30,           /* which is after so many looks without a change */
        kTrustUS = 10 * 1000 * 1000, /* a device that fails twice in this time is off */
        kNoBuffer = UINT32_MAX,
    };
    enum { kVBLInterrupt, kConnectInterrupt, kInterrupts };
    /* What to run with the work loop's gate closed. */
    typedef IOReturn (VirtIOGPUFramebuffer::*Work)(void *a, void *b);
    IOReturn gated(Work work, void *a = NULL, void *b = NULL);
    IOReturn runGated(void *work, void *a, void *b, void *);

    /* What the core asks of its host. */
    struct HostContext {
        VirtIOGPUFramebuffer *self;
        bool panic;
        UInt32 waits;
    };
    static uint32_t readRegister(void *context, int region, uint32_t offset, uint32_t size);
    static void writeRegister(void *context, int region, uint32_t offset, uint32_t size,
                              uint32_t value);
    static uint64_t microseconds(void *context);
    static void pause(void *context);
    static void barrier(void *context);
    static uint32_t readConfiguration(void *context, uint32_t offset);
    struct vgpu_host host(HostContext *context);

    bool findDevice();
    bool findConsole();
    bool findMapper();
    bool setUpMemory();
    bool setUpEvents();
    IOReturn begin(void *, void *);
    IOReturn quiesce(void *, void *);
    IOReturn announce(PixelMemory *memory);
    void retire(PixelMemory *memory);
    PE_Video consoleVideo() const;
    void giveConsole();
    void leaveConsole();
    bool connected() const;
    void readModes();
    int showScreen();
    bool hasMode(IODisplayModeID mode);

    /* With the gate closed. */
    void interruptOccurred(IOInterruptEventSource *source, int count);
    void timerFired(IOTimerEventSource *timer);
    void look();
    void take(const struct vgpu_events *events);
    void settle();
    void frameDone(const struct vgpu_events *events);
    void abortFrame(IOReturn result);
    bool checked(int result);
    void recover();
    void turnOff();
    void displayChanged();
    void dropSwapBuffers();
    void wakeTimer(UInt32 within = kFrameUS);
    void sendChanges();
    IOReturn takeModes(void *, void *);
    IOReturn readBlock(void *data, void *number);
    IOReturn sendCursor();
    IOReturn changeMode(void *mode, void *);
    IOReturn changePower(void *on, void *);
    IOReturn loadCursor(void *image, void *);
    IOReturn placeCursor(void *place, void *);
    IOReturn watch(void *registration, void *interrupt);
    IOReturn copyScreen(void *memory, void *);
    IOReturn openSwap(void *client, void *);
    IOReturn closeSwap(void *client, void *);
    IOReturn describeSwap(void *client, void *info);
    IOReturn copySwapMemory(void *client, void *memory);
    IOReturn presentSwap(void *client, void *frame);

    void panicBegin();
    void panicShow();

    IOPCIDevice *_pci;
    IOMemoryMap *_bars[6];
    volatile UInt8 *_regions[VGPU_REGIONS];
    struct vgpu_layout _layout;
    IOWorkLoop *_loop;
    IOCommandGate *_gate;
    IOInterruptEventSource *_interrupt;
    IOTimerEventSource *_timer;
    IOBufferMemoryDescriptor *_queues;
    HostContext _context;
    struct vgpu _core;
    bool _off, _dark, _stopping;
    bool _displayLate; /* the display changed, and is to be read */
    bool _console;
    bool _translated; /* an IOMMU stands between this device and the memory */
    UInt64 _lastFailure;
    UInt64 _nextTick; /* absolute time, 0: the timer is not set */
    UInt64 _lastLook; /* microseconds: when the framebuffer was compared */
    UInt32 _still;    /* so many looks found no change, up to kStillFrames */
    bool _behind;     /* the device may not have what was copied for it */

    struct framebuffer_mode _modes[FRAMEBUFFER_MODES];
    UInt32 _modeCount;
    UInt64 _mostBytes;    /* no mode has a larger picture */
    PixelMemory *_screen; /* the framebuffer of the family, never NULL once started */

    struct Interrupt {
        IOFBInterruptProc proc;
        OSObject *target;
        void *ref;
        bool enabled;
    } _interrupts[kInterrupts];

    PixelMemory *_cursor;
    UInt32 _hotX, _hotY;
    bool _cursorShown, _cursorLate;

    VirtIOGPUSwapClient *_client;
    PixelMemory *_swap[kIOFBSwapMaxBuffers];
    UInt32 _generation;
    UInt32 _onScreen; /* a swap buffer, or kNoBuffer for the family's */
    UInt32 _inFlight; /* a swap buffer on its way, or kNoBuffer */
    UInt64 _cookie;
    OSAsyncReference64 _reference;

    IOBufferMemoryDescriptor *_panicQueues;
    HostContext _panicContext;
    struct vgpu _panicCore;
    UInt32 _panicBuffer;
};

#endif
