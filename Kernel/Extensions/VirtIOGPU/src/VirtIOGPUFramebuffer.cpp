/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "VirtIOGPUFramebuffer.h"

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOKitKeysPrivate.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMapper.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOSubMemoryDescriptor.h>
#include <IOKit/graphics/IOGraphicsTypesPrivate.h>
#include <kern/clock.h>
#include <sys/sysctl.h>

#define super IOFramebuffer

OSDefineMetaClassAndStructors(VirtIOGPUFramebuffer, IOFramebuffer)

    /* The device's format B8G8R8X8, as a 32-bit number. */
    static const uint32_t kMasks[3] = {0xff0000, 0xff00, 0xff};

/* A mode is its size: the numbers stay the same when the list changes. */
static IODisplayModeID modeOf(UInt32 width, UInt32 height)
{
    static_assert(VGPU_MAX_SIZE < 1 << 15, "a size has 15 bits");
    return (IODisplayModeID)(width << 15 | height);
}

static struct framebuffer_mode sizeOf(IODisplayModeID mode)
{
    return {(UInt32)mode >> 15, (UInt32)mode & 0x7fff};
}

/* What the core asks of its host. */

uint32_t VirtIOGPUFramebuffer::readRegister(void *context, int region, uint32_t offset,
                                            uint32_t size)
{
    volatile UInt8 *at = ((HostContext *)context)->self->_regions[region] + offset;

    return size == 1   ? *at
           : size == 2 ? *(volatile uint16_t *)(volatile void *)at
                       : *(volatile uint32_t *)(volatile void *)at;
}

void VirtIOGPUFramebuffer::writeRegister(void *context, int region, uint32_t offset, uint32_t size,
                                         uint32_t value)
{
    volatile UInt8 *at = ((HostContext *)context)->self->_regions[region] + offset;

    if (size == 1)
        *at = (UInt8)value;
    else if (size == 2)
        *(volatile uint16_t *)(volatile void *)at = (uint16_t)value;
    else
        *(volatile uint32_t *)(volatile void *)at = value;
}

uint64_t VirtIOGPUFramebuffer::microseconds(void *)
{
    uint64_t ns;

    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / NSEC_PER_USEC;
}

/* Most answers are there at once; a slow device does not get the processor. */
void VirtIOGPUFramebuffer::pause(void *context)
{
    HostContext *host = (HostContext *)context;

    if (host->panic || ++host->waits % 16 != 0)
        IODelay(10);
    else
        IOSleep(1);
}

void VirtIOGPUFramebuffer::barrier(void *)
{
#if defined(__arm64__)
    __asm__ volatile("dmb osh" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

uint32_t VirtIOGPUFramebuffer::readConfiguration(void *context, uint32_t offset)
{
    return ((IOPCIDevice *)context)->configRead32((UInt8)offset);
}

struct vgpu_host VirtIOGPUFramebuffer::host(HostContext *context)
{
    context->self = this;
    return {context, readRegister, writeRegister, microseconds, pause, barrier, _translated};
}

/* One caller at a time, on the work loop. */
IOReturn VirtIOGPUFramebuffer::gated(Work work, void *a, void *b)
{
    return _gate->runAction(
        OSMemberFunctionCast(IOCommandGate::Action, this, &VirtIOGPUFramebuffer::runGated), &work,
        a, b, NULL);
}

IOReturn VirtIOGPUFramebuffer::runGated(void *work, void *a, void *b, void *)
{
    return (this->**(Work *)work)(a, b);
}

/* Start and stop. */

bool VirtIOGPUFramebuffer::findDevice()
{
    _pci->setMemoryEnable(true);
    if (virtio_gpu_layout(readConfiguration, _pci, &_layout) != VGPU_OK) {
        IOLog("VirtIOGPU: no registers that this driver knows\n");
        return false;
    }
    for (int i = 0; i < VGPU_REGIONS; i++) {
        const struct vgpu_region *region = &_layout.region[i];
        IOMemoryMap *bar = _bars[region->bar];

        if (!bar)
            bar = _bars[region->bar] = _pci->mapDeviceMemoryWithRegister(
                kIOPCIConfigBaseAddress0 + region->bar * 4u, kIOMapInhibitCache);
        if (!bar || (UInt64)region->offset + region->length > bar->getLength()) {
            IOLog("VirtIOGPU: cannot map the registers\n");
            return false;
        }
        _regions[i] = (volatile UInt8 *)bar->getVirtualAddress() + region->offset;
    }
    return true;
}

/*
 * Is this the display the kernel's text belongs to? It is when the firmware had its
 * picture in this device, and when the firmware had none, as with a virtio-gpu
 * without VGA (ADR-613).
 */
bool VirtIOGPUFramebuffer::findConsole()
{
    IORegistryEntry *node = IORegistryEntry::fromPath("/framebuffer", gIODTPlane);
    const OSData *data;
    PE_Video console = {};
    UInt64 base, now;
    bool ours = false;

    if (!node)
        return true;
    data = OSDynamicCast(OSData, node->getProperty("base"));
    if (data && data->getLength() == sizeof(base)) {
        memcpy(&base, data->getBytesNoCopy(), sizeof(base));
        /* The PCI family may have moved the device's memory since, and has told the
         * kernel's console then. The lowest bits say that an address is physical. */
        getPlatform()->getConsoleInfo(&console);
        now = (console.v_baseAddr & 1) != 0 ? console.v_baseAddr & ~3UL : base;
        for (UInt32 i = 0; i < _pci->getDeviceMemoryCount() && !ours; i++) {
            IODeviceMemory *memory = _pci->getDeviceMemoryWithIndex(i);
            UInt64 start = memory ? memory->getPhysicalSegment(0, NULL, kIOMemoryMapperNone) : 0;

            ours = memory && ((base >= start && base - start < memory->getLength()) ||
                              (now >= start && now - start < memory->getLength()));
        }
    }
    node->release();
    return ours;
}

/* All our addresses are physical (kIOMemoryMapperNone). */
bool VirtIOGPUFramebuffer::findMapper()
{
    IOMapper *mapper;

    IOMapper::checkForSystemMapper();
    if (IOMapper::gSystem)
        return true;
    mapper = IOMapper::copyMapperForDevice(_pci);
    if (!mapper)
        return false;
    mapper->release();
    return true;
}

bool VirtIOGPUFramebuffer::setUpMemory()
{
    static const IOOptionBits options =
        kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone;
    const mach_vm_address_t mask = ~(mach_vm_address_t)PAGE_MASK;

    _queues = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, options,
                                                               VGPU_MEMORY_SIZE, mask);
    _panicQueues = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, options,
                                                                    VGPU_MEMORY_SIZE, mask);
    return _queues && _panicQueues;
}

/* The PCI family made the message interrupts and owns their table (ADR-201). */
bool VirtIOGPUFramebuffer::setUpEvents()
{
    int type;

    _loop = IOWorkLoop::workLoop();
    _gate = _loop ? IOCommandGate::commandGate(this) : NULL;
    if (!_gate || _loop->addEventSource(_gate) != kIOReturnSuccess)
        return false;
    _timer = IOTimerEventSource::timerEventSource(
        this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &VirtIOGPUFramebuffer::timerFired));
    if (!_timer || _loop->addEventSource(_timer) != kIOReturnSuccess)
        return false;
    for (int i = 0; !_interrupt && _pci->getInterruptType(i, &type) == kIOReturnSuccess; i++) {
        if (type & kIOInterruptTypePCIMessagedX)
            _interrupt = IOInterruptEventSource::interruptEventSource(
                this,
                OSMemberFunctionCast(IOInterruptEventSource::Action, this,
                                     &VirtIOGPUFramebuffer::interruptOccurred),
                _pci, i);
    }
    /* Without interrupts the timer asks for the answers. */
    if (_interrupt && _loop->addEventSource(_interrupt) != kIOReturnSuccess)
        OSSafeReleaseNULL(_interrupt);
    return true;
}

bool VirtIOGPUFramebuffer::start(IOService *provider)
{
    _pci = OSDynamicCast(IOPCIDevice, provider);
    if (!_pci)
        return false;
    _pci->retain();
    _generation = 1;
    _onScreen = _inFlight = kNoBuffer;
    if (!findDevice() || !setUpMemory() || !setUpEvents()) {
        IOLog("VirtIOGPU: the driver does not start\n");
        return false;
    }
    _translated = findMapper();
    _console = findConsole();
    _pci->setBusLeadEnable(true);
    if (gated(&VirtIOGPUFramebuffer::begin) != kIOReturnSuccess) {
        (void)gated(&VirtIOGPUFramebuffer::quiesce);
        return false;
    }
    /* Not before there is a core to ask: a device may interrupt at any time. */
    if (_interrupt)
        _interrupt->enable();
    setProperty(kIOFBMemoryIsCachedKey, kOSBooleanTrue);
    setProperty(kIOPlatformPanicActionKey, 0ull, 32);
    if (!super::start(provider)) {
        (void)gated(&VirtIOGPUFramebuffer::quiesce);
        if (_interrupt)
            _interrupt->disable();
        leaveConsole();
        return false;
    }
    IOLog("VirtIOGPU: %u x %u, %u modes, %s%s\n", _screen->width, _screen->height, _modeCount,
          connected() ? "a display" : "no display", _interrupt ? "" : ", no interrupts");
    return true;
}

/* The first picture, black, before anything asks for one. */
IOReturn VirtIOGPUFramebuffer::begin(void *, void *)
{
    const struct vgpu_host first = host(&_context);
    size_t length = sizeof(_mostBytes);
    int result;

    virtio_gpu_init(
        &_core, &first,
        {_queues->getBytesNoCopy(), _queues->getPhysicalSegment(0, NULL, kIOMemoryMapperNone)},
        &_layout, _interrupt ? 0 : VGPU_NO_VECTOR);
    result = virtio_gpu_start(&_core);
    if (result == VGPU_OK)
        result = virtio_gpu_read_display(&_core);
    if (result != VGPU_OK) {
        IOLog("VirtIOGPU: the device does not start (%d)\n", result);
        return kIOReturnIOError;
    }
    /* A picture has at most a sixteenth of the memory: with what the device reads and
     * the three buffers of a swap client it is less than a third. What cannot be had now is no mode
     * later. */
    if (sysctlbyname("hw.memsize", &_mostBytes, &length, NULL, 0) != 0)
        _mostBytes = 1ull << 30;
    _mostBytes /= 16;
    readModes();
    while (!(_screen = PixelMemory::withSize(_modes[0].width, _modes[0].height, true))) {
        const UInt64 bytes = framebuffer_mode_bytes(_modes[0]);

        if (bytes > _mostBytes)
            return kIOReturnNoMemory;
        _mostBytes = bytes - 1;
        readModes();
    }
    if (announce(_screen) != kIOReturnSuccess || !checked(showScreen()) || _off) {
        IOLog("VirtIOGPU: the device shows nothing\n");
        return kIOReturnIOError;
    }
    /* Without a hardware pointer the family draws one. */
    _cursor = PixelMemory::withSize(VGPU_CURSOR_SIZE, VGPU_CURSOR_SIZE);
    if (_cursor && virtio_gpu_create_cursor(&_core, _cursor->entriesBus, _cursor->entryCount,
                                            &_cursor->device) != VGPU_OK) {
        /* A device that failed may read it until quiesce(). */
        if (_core.failed)
            return kIOReturnIOError;
        OSSafeReleaseNULL(_cursor);
    }
    if (_console)
        giveConsole();
    wakeTimer();
    return kIOReturnSuccess;
}

/* The framebuffer as the kernel's console knows one. This mapping of it is there as
 * long as the memory. */
PE_Video VirtIOGPUFramebuffer::consoleVideo() const
{
    PE_Video video = {};

    video.v_baseAddr = (unsigned long)_screen->pixels->getBytesNoCopy();
    video.v_width = _screen->width;
    video.v_height = _screen->height;
    video.v_rowBytes = _screen->width * 4ul;
    video.v_depth = 32;
    video.v_scale = kPEScaleFactor1x;
    return video;
}

/* The kernel's text goes to our memory from here on; the family does the same
 * again with its own mapping once somebody opens the display (ADR-615). The console
 * makes its buffers, without which it does not scroll, when it acquires a screen, and
 * it acquires none while it has one, even if that one is only "no video". */
void VirtIOGPUFramebuffer::giveConsole()
{
    PE_Video video = consoleVideo();

    getPlatform()->setConsoleInfo(NULL, kPEDisableScreen);
    getPlatform()->setConsoleInfo(NULL, kPEReleaseScreen);
    getPlatform()->setConsoleInfo(&video, kPEEnableScreen);
    getPlatform()->setConsoleInfo(NULL, kPEAcquireScreen);
}

/* The kernel keeps the address it draws at, and cannot be told that there is none:
 * the memory stays. */
void VirtIOGPUFramebuffer::leaveConsole()
{
    if (!_console)
        return;
    getPlatform()->setConsoleInfo(NULL, kPEDisableScreen);
    getPlatform()->setConsoleInfo(NULL, kPEReleaseScreen);
    _screen->retain();
}

/* The device reads and writes no memory after this. */
IOReturn VirtIOGPUFramebuffer::quiesce(void *, void *)
{
    _stopping = true;
    _timer->cancelTimeout();
    if (_core.memory.address)
        (void)virtio_gpu_stop(&_core);
    abortFrame(kIOReturnAborted);
    _pci->setBusLeadEnable(false);
    _off = true;
    return kIOReturnSuccess;
}

void VirtIOGPUFramebuffer::stop(IOService *provider)
{
    (void)gated(&VirtIOGPUFramebuffer::quiesce);
    leaveConsole();
    super::stop(provider);
    if (_interrupt)
        _interrupt->disable();
}

void VirtIOGPUFramebuffer::free()
{
    if (_loop) {
        if (_interrupt)
            _loop->removeEventSource(_interrupt);
        if (_timer) {
            _timer->cancelTimeout();
            _loop->removeEventSource(_timer);
        }
        if (_gate)
            _loop->removeEventSource(_gate);
    }
    OSSafeReleaseNULL(_interrupt);
    OSSafeReleaseNULL(_timer);
    OSSafeReleaseNULL(_gate);
    OSSafeReleaseNULL(_loop);
    OSSafeReleaseNULL(_screen);
    OSSafeReleaseNULL(_cursor);
    for (UInt32 i = 0; i < kIOFBSwapMaxBuffers; i++)
        OSSafeReleaseNULL(_swap[i]);
    OSSafeReleaseNULL(_queues);
    OSSafeReleaseNULL(_panicQueues);
    for (UInt32 i = 0; i < 6; i++)
        OSSafeReleaseNULL(_bars[i]);
    OSSafeReleaseNULL(_pci);
    super::free();
}

/* The device, with the gate closed. */

/* False after an error. What the device did not refuse but got wrong is mended. */
bool VirtIOGPUFramebuffer::checked(int result)
{
    if (_off)
        return false;
    if (result == VGPU_FAILED)
        recover();
    else if (result == VGPU_GONE)
        turnOff();
    return result == VGPU_OK;
}

/* One reset brings the state back. A device that needs another one soon after is
 * not worth more of the machine's time. */
void VirtIOGPUFramebuffer::recover()
{
    const UInt64 now = microseconds(NULL);

    if (_off)
        return;
    abortFrame(kIOReturnAborted);
    if (_lastFailure != 0 && now - _lastFailure < kTrustUS) {
        turnOff();
        return;
    }
    _lastFailure = now;
    IOLog("VirtIOGPU: the device does not work; it is started again\n");
    if (virtio_gpu_start(&_core) != VGPU_OK) {
        turnOff();
        return;
    }
    /* What happened to the display meanwhile the device does not say again. */
    _displayLate = true;
    wakeTimer();
}

void VirtIOGPUFramebuffer::turnOff()
{
    if (_off)
        return;
    IOLog("VirtIOGPU: the device is let go; the display is off\n");
    _off = true;
    abortFrame(kIOReturnAborted);
    (void)virtio_gpu_stop(&_core);
    /* A device that did not hear the reset still cannot reach any memory. */
    _pci->setBusLeadEnable(false);
    if (_interrupts[kConnectInterrupt].proc && !_stopping)
        _interrupts[kConnectInterrupt].proc(_interrupts[kConnectInterrupt].target,
                                            _interrupts[kConnectInterrupt].ref);
}

IOReturn VirtIOGPUFramebuffer::announce(PixelMemory *memory)
{
    if (!checked(virtio_gpu_create(&_core, memory->width, memory->height, memory->entriesBus,
                                   memory->entryCount, &memory->device)))
        return kIOReturnIOError;
    return kIOReturnSuccess;
}

/* The memory is released only when the device cannot read it any more. */
void VirtIOGPUFramebuffer::retire(PixelMemory *memory)
{
    int result;

    if (memory->device != 0 && !_off) {
        settle();
        result = virtio_gpu_destroy(&_core, memory->device);
        if (result == VGPU_GONE)
            turnOff();
        else if (result != VGPU_OK && result != VGPU_INVALID)
            recover();
    }
    memory->device = 0;
    memory->release();
}

/* What belongs on the screen now, all of it. */
int VirtIOGPUFramebuffer::showScreen()
{
    struct vgpu_rect changed;
    int result;

    if (_dark)
        return VGPU_OK;
    if (_onScreen != kNoBuffer)
        return virtio_gpu_show(&_core, _swap[_onScreen]->device);
    (void)_screen->copyChanges(&changed);
    result = virtio_gpu_show(&_core, _screen->device);
    _behind = result != VGPU_OK;
    return result;
}

/* Somebody may have drawn in the framebuffer, and nobody says so. No frame is on its
 * way. */
void VirtIOGPUFramebuffer::sendChanges()
{
    struct vgpu_rect rows = {0, 0, _screen->width, _screen->height}, changed;

    _lastLook = microseconds(NULL);
    if (_screen->copyChanges(&changed)) {
        if (!_behind)
            rows = changed;
    }
    else if (!_behind) {
        if (_still < kStillFrames)
            _still++;
        return;
    }
    _still = 0;
    _behind = true;
    (void)checked(virtio_gpu_present(&_core, _screen->device, &rows, 1, 0));
}

bool VirtIOGPUFramebuffer::connected() const
{
    return !_off && _core.connected;
}

void VirtIOGPUFramebuffer::readModes()
{
    if (_core.connected || _modeCount == 0)
        _modeCount =
            framebuffer_modes(_core.preferred_width, _core.preferred_height, _mostBytes, _modes);
}

bool VirtIOGPUFramebuffer::hasMode(IODisplayModeID mode)
{
    for (UInt32 i = 0; i < _modeCount; i++) {
        if (modeOf(_modes[i].width, _modes[i].height) == mode)
            return true;
    }
    /* The mode that is set stays one when another display is plugged in. */
    return modeOf(_screen->width, _screen->height) == mode;
}

/* Time and interrupts. */

void VirtIOGPUFramebuffer::wakeTimer(UInt32 within)
{
    UInt64 period, now = mach_absolute_time();

    clock_interval_to_absolutetime_interval(within, NSEC_PER_USEC, &period);
    if (_off || _stopping || (_nextTick > now && _nextTick - now <= period))
        return;
    /* 60 times a second and not a little less; what was missed is not made up. */
    _nextTick = _nextTick != 0 && _nextTick <= now && now - _nextTick < period ? _nextTick + period
                                                                               : now + period;
    _timer->wakeAtTime(*(AbsoluteTime *)&_nextTick);
}

void VirtIOGPUFramebuffer::interruptOccurred(IOInterruptEventSource *, int)
{
    look();
}

void VirtIOGPUFramebuffer::timerFired(IOTimerEventSource *)
{
    const Interrupt vbl = _interrupts[kVBLInterrupt];
    bool direct, still;

    look();
    if (_off || _stopping)
        return;
    if (vbl.proc && vbl.enabled)
        vbl.proc(vbl.target, vbl.ref);
    if (_cursorLate) {
        _cursorLate = false;
        (void)sendCursor();
        if (_off)
            return;
    }
    direct = !_dark && _onScreen == kNoBuffer && _inFlight == kNoBuffer;
    /* The timer may run for another reason, and is never quite on time. */
    still = _still == kStillFrames && microseconds(NULL) - _lastLook < kStillUS - kFrameUS / 2;
    if (direct && !_core.frame.active && !still)
        sendChanges();
    if ((direct && _still < kStillFrames) || _core.frame.active || _cursorLate || _displayLate ||
        !_interrupt || (vbl.proc && vbl.enabled))
        wakeTimer();
    else if (direct)
        wakeTimer(kStillUS);
}

/* What the device says happened. */
void VirtIOGPUFramebuffer::look()
{
    struct vgpu_events events;
    int result;

    if (_off || _stopping)
        return;
    result = virtio_gpu_poll(&_core, &events);
    take(&events);
    if (checked(result) && _displayLate)
        displayChanged();
}

/*
 * A display that changed is read at the next look, not here: whoever waits for a
 * frame is in the middle of something, possibly of reading the display, and a
 * device can say so as often as it likes.
 */
void VirtIOGPUFramebuffer::take(const struct vgpu_events *events)
{
    if (events->frame)
        frameDone(events);
    if (events->display) {
        _displayLate = true;
        wakeTimer();
    }
}

/* Until no frame is on its way; the core has a limit for each command. */
void VirtIOGPUFramebuffer::settle()
{
    struct vgpu_events events;
    int result;

    if (_off)
        return;
    result = virtio_gpu_finish(&_core, &events);
    take(&events);
    (void)checked(result);
}

void VirtIOGPUFramebuffer::frameDone(const struct vgpu_events *events)
{
    const UInt32 buffer = _inFlight;

    if (buffer == kNoBuffer) {
        _behind = events->frame_error != VGPU_OK;
        return;
    }
    _inFlight = kNoBuffer;
    if (events->frame_error == VGPU_OK) {
        _onScreen = buffer;
    }
    else {
        /* The device may have gone half way. The picture of before is put back
         * before the client hears of it and draws again. */
        const int result = showScreen();

        if (result == VGPU_REFUSED)
            recover();
        else
            (void)checked(result);
    }
    VirtIOGPUSwapClient::answer(
        _reference, events->frame_error == VGPU_OK ? kIOReturnSuccess : kIOReturnIOError, _cookie);
}

void VirtIOGPUFramebuffer::abortFrame(IOReturn result)
{
    if (_inFlight == kNoBuffer)
        return;
    _inFlight = kNoBuffer;
    VirtIOGPUSwapClient::answer(_reference, result, _cookie);
}

/* Plugged in, unplugged, or another size. The family asks for the rest. */
void VirtIOGPUFramebuffer::displayChanged()
{
    const UInt32 scanout = _core.scanout;

    _displayLate = false;
    settle();
    if (_off || !checked(virtio_gpu_read_display(&_core)))
        return;
    if (_core.scanout != scanout && _cursor)
        (void)sendCursor();
    /* Before anybody opened the display nobody asks. */
    if (!_interrupts[kConnectInterrupt].proc)
        readModes();
    /* Another output of the device shows nothing yet. */
    if (_core.connected && _core.shown == 0)
        (void)checked(showScreen());
    if (_interrupts[kConnectInterrupt].proc)
        _interrupts[kConnectInterrupt].proc(_interrupts[kConnectInterrupt].target,
                                            _interrupts[kConnectInterrupt].ref);
}

/* Modes. */

bool VirtIOGPUFramebuffer::isConsoleDevice()
{
    return _console;
}

IOReturn VirtIOGPUFramebuffer::copyScreen(void *memory, void *)
{
    /* The kernel makes IODeviceMemory of other descriptors too. This one keeps the
     * pixels for as long as anybody has them mapped. */
    *(IODeviceMemory **)memory = (IODeviceMemory *)IOSubMemoryDescriptor::withSubRange(
        _screen->pixels, 0, _screen->pixels->getLength(), kIODirectionInOut);
    return kIOReturnSuccess;
}

IODeviceMemory *VirtIOGPUFramebuffer::getApertureRange(IOPixelAperture aperture)
{
    IODeviceMemory *memory = NULL;

    if (aperture == kIOFBSystemAperture)
        (void)gated(&VirtIOGPUFramebuffer::copyScreen, &memory);
    return memory;
}

const char *VirtIOGPUFramebuffer::getPixelFormats()
{
    return IO32BitDirectPixels "\0";
}

/* The list changes only when the family has heard of a new display, with its lock
 * held, so that these two agree. */
IOItemCount VirtIOGPUFramebuffer::getDisplayModeCount()
{
    return _modeCount;
}

IOReturn VirtIOGPUFramebuffer::getDisplayModes(IODisplayModeID *modes)
{
    for (UInt32 i = 0; i < _modeCount; i++)
        modes[i] = modeOf(_modes[i].width, _modes[i].height);
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::takeModes(void *, void *)
{
    readModes();
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::getInformationForDisplayMode(IODisplayModeID mode,
                                                            IODisplayModeInformation *info)
{
    const struct framebuffer_mode size = sizeOf(mode);
    IOOptionBits flags;

    if (connectFlags(0, mode, &flags) != kIOReturnSuccess)
        return kIOReturnUnsupportedMode;
    framebuffer_mode_information(info, size.width, size.height, flags);
    return kIOReturnSuccess;
}

UInt64 VirtIOGPUFramebuffer::getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex)
{
    return 1;
}

IOReturn VirtIOGPUFramebuffer::getPixelInformation(IODisplayModeID mode, IOIndex depth,
                                                   IOPixelAperture aperture,
                                                   IOPixelInformation *info)
{
    const struct framebuffer_mode size = sizeOf(mode);

    if (depth != 0 || aperture != kIOFBSystemAperture || !hasMode(mode))
        return kIOReturnUnsupportedMode;
    framebuffer_pixel_information(info, size.width, size.height, size.width * 4, 32, kMasks);
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::getCurrentDisplayMode(IODisplayModeID *mode, IOIndex *depth)
{
    if (mode)
        *mode = modeOf(_screen->width, _screen->height);
    if (depth)
        *depth = 0;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::getStartupDisplayMode(IODisplayModeID *mode, IOIndex *depth)
{
    *mode = modeOf(_modes[0].width, _modes[0].height);
    *depth = 0;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::setDisplayMode(IODisplayModeID mode, IOIndex depth)
{
    if (depth != 0)
        return kIOReturnUnsupportedMode;
    return gated(&VirtIOGPUFramebuffer::changeMode, &mode);
}

/* The new picture is there before the old one goes: when anything fails, the old
 * one is still shown. */
IOReturn VirtIOGPUFramebuffer::changeMode(void *mode, void *)
{
    const struct framebuffer_mode size = sizeOf(*(IODisplayModeID *)mode);
    PixelMemory *memory, *old = _screen;
    const UInt32 shown = _onScreen;

    if (!hasMode(*(IODisplayModeID *)mode))
        return kIOReturnUnsupportedMode;
    if (size.width == _screen->width && size.height == _screen->height)
        return kIOReturnSuccess;
    if (_off)
        return kIOReturnOffline;
    memory = PixelMemory::withSize(size.width, size.height, true);
    if (!memory)
        return kIOReturnNoMemory;
    settle();
    if (_off || announce(memory) != kIOReturnSuccess) {
        memory->release();
        return kIOReturnIOError;
    }
    _screen = memory;
    _onScreen = kNoBuffer;
    if (!checked(showScreen())) {
        _screen = old;
        _onScreen = shown;
        retire(memory);
        if (!_off)
            (void)checked(showScreen());
        return kIOReturnIOError;
    }
    dropSwapBuffers();
    retire(old);
    wakeTimer();
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::getTimingInfoForDisplayMode(IODisplayModeID mode,
                                                           IOTimingInformation *info)
{
    const struct framebuffer_mode size = sizeOf(mode);

    if (!hasMode(mode))
        return kIOReturnUnsupportedMode;
    framebuffer_timing_information(info, size.width, size.height);
    return kIOReturnSuccess;
}

/* The connection: a display that takes any size, and an EDID when it has one. */

IOReturn VirtIOGPUFramebuffer::connectFlags(IOIndex, IODisplayModeID mode, IOOptionBits *flags)
{
    if (!hasMode(mode))
        return kIOReturnUnsupportedMode;
    *flags = kDisplayModeValidFlag | kDisplayModeSafeFlag;
    if (mode == modeOf(_modes[0].width, _modes[0].height))
        *flags |= kDisplayModeDefaultFlag | kDisplayModeNativeFlag;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::getAttributeForConnection(IOIndex connection, IOSelect attribute,
                                                         uintptr_t *value)
{
    switch (attribute) {
    case kConnectionEnable:
        *value = connected();
        return kIOReturnSuccess;
    case kConnectionChanged:
        return gated(&VirtIOGPUFramebuffer::takeModes);
    case kConnectionFlags:
        *value = 0;
        return kIOReturnSuccess;
    case kConnectionSupportsHLDDCSense:
        return hasDDCConnect(connection) ? kIOReturnSuccess : kIOReturnUnsupported;
    default:
        return super::getAttributeForConnection(connection, attribute, value);
    }
}

bool VirtIOGPUFramebuffer::hasDDCConnect(IOIndex)
{
    return connected() && _core.edid_length != 0;
}

IOReturn VirtIOGPUFramebuffer::readBlock(void *data, void *number)
{
    const UInt32 block = *(UInt32 *)number;

    if (!connected() || block == 0 || block > _core.edid_length / 128)
        return kIOReturnUnsupported;
    memcpy(data, _core.edid + (block - 1) * 128, 128);
    return kIOReturnSuccess;
}

/* Blocks are counted from 1. */
IOReturn VirtIOGPUFramebuffer::getDDCBlock(IOIndex, UInt32 number, IOSelect type, IOOptionBits,
                                           UInt8 *data, IOByteCount *length)
{
    UInt8 block[128];
    IOReturn result;

    if (type != kIODDCBlockTypeEDID)
        return kIOReturnUnsupported;
    result = gated(&VirtIOGPUFramebuffer::readBlock, block, &number);
    if (result != kIOReturnSuccess)
        return result;
    *length = IOMin(*length, sizeof(block));
    memcpy(data, block, *length);
    return kIOReturnSuccess;
}

/* Attributes. */

IOReturn VirtIOGPUFramebuffer::getAttribute(IOSelect attribute, uintptr_t *value)
{
    if (attribute != kIOHardwareCursorAttribute)
        return super::getAttribute(attribute, value);
    *value = _cursor ? kIOFBHWCursorSupported : 0;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::setAttribute(IOSelect attribute, uintptr_t value)
{
    if (attribute != kIOPowerStateAttribute)
        return super::setAttribute(attribute, value);
    return gated(&VirtIOGPUFramebuffer::changePower, &value);
}

/* 0 is off, 1 is asleep and 2 is on: only the last one shows a picture. */
IOReturn VirtIOGPUFramebuffer::changePower(void *state, void *)
{
    const bool dark = *(uintptr_t *)state < 2;

    if (_off || _stopping || dark == _dark)
        return kIOReturnSuccess;
    settle();
    if (_off)
        return kIOReturnSuccess;
    _dark = dark;
    (void)checked(dark ? virtio_gpu_blank(&_core) : showScreen());
    wakeTimer();
    return kIOReturnSuccess;
}

/* The pointer: an image the device lays over the picture. */

struct CursorImage {
    const UInt32 *pixels;
    UInt32 width, height, hotX, hotY;
};

IOReturn VirtIOGPUFramebuffer::setCursorImage(void *image)
{
    static const IOByteCount size = VGPU_CURSOR_SIZE * VGPU_CURSOR_SIZE * 4;
    IOHardwareCursorDescriptor descriptor = {};
    IOHardwareCursorInfo info = {};
    IOReturn result = kIOReturnUnsupported;
    struct CursorImage converted;
    UInt32 *pixels;

    if (!_cursor)
        return kIOReturnUnsupported;
    pixels = (UInt32 *)IOMallocZeroData(size);
    if (!pixels)
        return kIOReturnNoMemory;
    descriptor.majorVersion = kHardwareCursorDescriptorMajorVersion;
    descriptor.minorVersion = kHardwareCursorDescriptorMinorVersion;
    descriptor.width = descriptor.height = VGPU_CURSOR_SIZE;
    descriptor.bitDepth = 32;
    descriptor.supportedSpecialEncodings = kTransparentEncodedPixel;
    info.majorVersion = kHardwareCursorInfoMajorVersion;
    info.minorVersion = kHardwareCursorInfoMinorVersion;
    info.hardwareCursorData = (UInt8 *)pixels;
    if (convertCursorImage(image, &descriptor, &info) && info.cursorWidth <= VGPU_CURSOR_SIZE &&
        info.cursorHeight <= VGPU_CURSOR_SIZE) {
        converted = {pixels, info.cursorWidth, info.cursorHeight, info.cursorHotSpotX,
                     info.cursorHotSpotY};
        result = gated(&VirtIOGPUFramebuffer::loadCursor, &converted);
    }
    IOFreeData(pixels, size);
    return result;
}

IOReturn VirtIOGPUFramebuffer::loadCursor(void *image, void *)
{
    const struct CursorImage *from = (const struct CursorImage *)image;
    UInt32 *to = (UInt32 *)_cursor->pixels->getBytesNoCopy();

    if (_off)
        return kIOReturnOffline;
    bzero(to, VGPU_CURSOR_SIZE * VGPU_CURSOR_SIZE * 4);
    for (UInt32 row = 0; row < from->height; row++)
        memcpy(to + row * VGPU_CURSOR_SIZE, from->pixels + row * from->width, from->width * 4);
    _hotX = IOMin(from->hotX, VGPU_CURSOR_SIZE - 1);
    _hotY = IOMin(from->hotY, VGPU_CURSOR_SIZE - 1);
    if (_cursorShown)
        return sendCursor();
    return kIOReturnSuccess;
}

/* The device takes few pointer commands at a time. The timer sends the last one
 * again that found no room, so the pointer ends where it belongs. */
IOReturn VirtIOGPUFramebuffer::sendCursor()
{
    const int result =
        virtio_gpu_set_cursor(&_core, _cursorShown ? _cursor->device : 0, _hotX, _hotY);

    if (result == VGPU_BUSY) {
        _cursorLate = true;
        wakeTimer();
        return kIOReturnSuccess;
    }
    return checked(result) ? kIOReturnSuccess : kIOReturnIOError;
}

struct CursorPlace {
    SInt32 x, y;
    bool visible;
};

IOReturn VirtIOGPUFramebuffer::setCursorState(SInt32 x, SInt32 y, bool visible)
{
    struct CursorPlace place = {x, y, visible};

    if (!_cursor)
        return kIOReturnUnsupported;
    return gated(&VirtIOGPUFramebuffer::placeCursor, &place);
}

/* The family gives the corner of the image, the device wants the hot spot. */
IOReturn VirtIOGPUFramebuffer::placeCursor(void *where, void *)
{
    const struct CursorPlace *place = (const struct CursorPlace *)where;
    const SInt32 x = place->x + (SInt32)_hotX, y = place->y + (SInt32)_hotY;
    int result;

    if (_off)
        return kIOReturnOffline;
    result = virtio_gpu_move_cursor(&_core, x < 0 ? 0 : (UInt32)x, y < 0 ? 0 : (UInt32)y);
    if (place->visible != _cursorShown) {
        _cursorShown = place->visible;
        return sendCursor();
    }
    if (result == VGPU_BUSY) {
        _cursorLate = true;
        wakeTimer();
        return kIOReturnSuccess;
    }
    return checked(result) ? kIOReturnSuccess : kIOReturnIOError;
}

/* What the family wants to hear of. */

IOReturn VirtIOGPUFramebuffer::watch(void *registration, void *interrupt)
{
    Interrupt *watched = (Interrupt *)interrupt;

    if (registration)
        *watched = *(const Interrupt *)registration;
    else
        bzero(watched, sizeof(*watched));
    wakeTimer();
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::registerForInterruptType(IOSelect type, IOFBInterruptProc proc,
                                                        OSObject *target, void *ref,
                                                        void **interrupt)
{
    Interrupt registration = {proc, target, ref, true};
    Interrupt *watched = type == kIOFBVBLInterruptType       ? &_interrupts[kVBLInterrupt]
                         : type == kIOFBConnectInterruptType ? &_interrupts[kConnectInterrupt]
                                                             : NULL;

    if (!watched)
        return super::registerForInterruptType(type, proc, target, ref, interrupt);
    if (watched->proc)
        return kIOReturnBusy;
    *interrupt = watched;
    return gated(&VirtIOGPUFramebuffer::watch, &registration, watched);
}

IOReturn VirtIOGPUFramebuffer::unregisterInterrupt(void *interrupt)
{
    if (interrupt != &_interrupts[kVBLInterrupt] && interrupt != &_interrupts[kConnectInterrupt])
        return super::unregisterInterrupt(interrupt);
    return gated(&VirtIOGPUFramebuffer::watch, NULL, interrupt);
}

IOReturn VirtIOGPUFramebuffer::setInterruptState(void *interrupt, UInt32 state)
{
    Interrupt registration;

    if (interrupt != &_interrupts[kVBLInterrupt] && interrupt != &_interrupts[kConnectInterrupt])
        return super::setInterruptState(interrupt, state);
    registration = *(Interrupt *)interrupt;
    registration.enabled = state != 0;
    return gated(&VirtIOGPUFramebuffer::watch, &registration, interrupt);
}

/* Swapping buffers (ADR-616). */

/* Whoever swaps sees and decides what is on the screen. Being root is not enough. */
static bool may_swap(task_t task)
{
    OSObject *entitlement = IOUserClient::copyClientEntitlement(task, kIOFBSwapEntitlement);
    const bool may = entitlement == kOSBooleanTrue;

    OSSafeReleaseNULL(entitlement);
    return may;
}

IOReturn VirtIOGPUFramebuffer::newUserClient(task_t task, void *security, UInt32 type,
                                             OSDictionary *properties, IOUserClient **client)
{
    VirtIOGPUSwapClient *connection;

    if (type != kIOFBSwapConnectType)
        return IOService::newUserClient(task, security, type, properties, client);
    if (!may_swap(task))
        return kIOReturnNotPrivileged;
    if (isInactive())
        return kIOReturnNoDevice;
    connection = OSTypeAlloc(VirtIOGPUSwapClient);
    if (!connection)
        return kIOReturnNoMemory;
    if (!connection->initWithTask(task, security, type, properties) || !connection->attach(this)) {
        connection->release();
        return kIOReturnNoResources;
    }
    if (!connection->start(this)) {
        connection->detach(this);
        connection->release();
        return kIOReturnExclusiveAccess;
    }
    *client = connection;
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::swapOpen(VirtIOGPUSwapClient *client)
{
    return gated(&VirtIOGPUFramebuffer::openSwap, client);
}

IOReturn VirtIOGPUFramebuffer::openSwap(void *client, void *)
{
    if (_client)
        return kIOReturnExclusiveAccess;
    _client = (VirtIOGPUSwapClient *)client;
    return kIOReturnSuccess;
}

void VirtIOGPUFramebuffer::swapClose(VirtIOGPUSwapClient *client)
{
    (void)gated(&VirtIOGPUFramebuffer::closeSwap, client);
}

IOReturn VirtIOGPUFramebuffer::closeSwap(void *client, void *)
{
    if (_client != client)
        return kIOReturnBadArgument;
    _client = NULL;
    settle();
    if (_onScreen != kNoBuffer) {
        _onScreen = kNoBuffer;
        if (!_off)
            (void)checked(showScreen());
    }
    dropSwapBuffers();
    wakeTimer();
    return kIOReturnSuccess;
}

/* None of them is on the screen or on its way to it. */
void VirtIOGPUFramebuffer::dropSwapBuffers()
{
    PixelMemory *memory;

    _onScreen = kNoBuffer;
    _generation++;
    for (UInt32 i = 0; i < kIOFBSwapMaxBuffers; i++) {
        memory = _swap[i];
        _swap[i] = NULL;
        if (memory)
            retire(memory);
    }
}

/* A call of a client may still be on its way in when the client has closed. */

IOReturn VirtIOGPUFramebuffer::swapInfo(VirtIOGPUSwapClient *client, IOFBSwapInfo *info)
{
    return gated(&VirtIOGPUFramebuffer::describeSwap, client, info);
}

IOReturn VirtIOGPUFramebuffer::describeSwap(void *client, void *out)
{
    IOFBSwapInfo *info = (IOFBSwapInfo *)out;

    if (!client || client != _client)
        return kIOReturnNotOpen;
    if (_off || _stopping)
        return kIOReturnOffline;
    for (UInt32 i = 0; i < kIOFBSwapMaxBuffers; i++) {
        PixelMemory *memory;

        if (_swap[i])
            continue;
        memory = PixelMemory::withSize(_screen->width, _screen->height);
        if (!memory || announce(memory) != kIOReturnSuccess) {
            const IOReturn result = memory ? kIOReturnIOError : kIOReturnNoMemory;

            OSSafeReleaseNULL(memory);
            dropSwapBuffers();
            return result;
        }
        _swap[i] = memory;
    }
    bzero(info, sizeof(*info));
    info->version = 1;
    info->generation = _generation;
    info->width = _screen->width;
    info->height = _screen->height;
    info->bytesPerRow = _screen->width * 4;
    info->bitsPerPixel = 32;
    info->bufferCount = kIOFBSwapMaxBuffers;
    info->onScreen = _onScreen == kNoBuffer ? kIOFBSwapNoBuffer : _onScreen;
    info->bytesPerBuffer = _swap[0]->pixels->getLength();
    strlcpy(info->pixelFormat, IO32BitDirectPixels, sizeof(info->pixelFormat));
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::swapMemory(VirtIOGPUSwapClient *client, SwapMemory *memory)
{
    return gated(&VirtIOGPUFramebuffer::copySwapMemory, client, memory);
}

IOReturn VirtIOGPUFramebuffer::copySwapMemory(void *client, void *wanted)
{
    SwapMemory *memory = (SwapMemory *)wanted;

    if (!client || client != _client)
        return kIOReturnNotOpen;
    if (memory->buffer >= kIOFBSwapMaxBuffers)
        return kIOReturnBadArgument;
    if (!_swap[memory->buffer])
        return kIOReturnNotReady;
    memory->memory = _swap[memory->buffer]->pixels;
    memory->memory->retain();
    return kIOReturnSuccess;
}

IOReturn VirtIOGPUFramebuffer::swapPresent(VirtIOGPUSwapClient *client, SwapFrame *frame)
{
    return gated(&VirtIOGPUFramebuffer::presentSwap, client, frame);
}

IOReturn VirtIOGPUFramebuffer::presentSwap(void *client, void *asked)
{
    SwapFrame *frame = (SwapFrame *)asked;
    int result;

    if (!client || client != _client)
        return kIOReturnNotOpen;
    if (!connected() || _dark || _stopping)
        return kIOReturnOffline;
    if (frame->generation != _generation || !_swap[frame->buffer])
        return kIOReturnNotReady;
    if (_inFlight != kNoBuffer)
        return kIOReturnBusy;
    if (frame->buffer == _onScreen)
        return kIOReturnBadArgument;
    /* The last picture of the framebuffer may still be on its way. */
    settle();
    if (_off)
        return kIOReturnOffline;
    result =
        virtio_gpu_present(&_core, _swap[frame->buffer]->device, frame->rects, frame->count, 1);
    if (result == VGPU_INVALID)
        return kIOReturnBadArgument;
    if (result == VGPU_BUSY)
        return kIOReturnBusy;
    if (!checked(result))
        return kIOReturnIOError;
    _inFlight = frame->buffer;
    _cookie = frame->cookie;
    bcopy(frame->reference, _reference, sizeof(_reference));
    /* It also sees that the device answers in time. */
    wakeTimer();
    return kIOReturnSuccess;
}

/*
 * A panic (ADR-615): one processor, no interrupts, and the work loop may have been
 * in the middle of anything. A second instance of the core on memory of its own
 * resets the device and shows the framebuffer; the kernel then draws its text
 * there, and once it is complete it is sent again.
 */

void VirtIOGPUFramebuffer::panicBegin()
{
    const struct vgpu_host last = host(&_panicContext);
    PixelMemory *screen = _screen;
    PE_Video video;

    if (!_console || !screen || _off || _panicContext.panic)
        return;
    _panicContext.panic = true;
    virtio_gpu_init(&_panicCore, &last,
                    {_panicQueues->getBytesNoCopy(),
                     _panicQueues->getPhysicalSegment(0, NULL, kIOMemoryMapperNone)},
                    &_layout, VGPU_NO_VECTOR);
    if (virtio_gpu_start(&_panicCore) == VGPU_OK) {
        _panicCore.scanout = _core.scanout;
        if (virtio_gpu_create(&_panicCore, screen->width, screen->height, screen->entriesBus,
                              screen->entryCount, &_panicBuffer) != VGPU_OK)
            _panicBuffer = 0;
    }
    /* What the console drew in may be gone, in the middle of a change of the mode. */
    video = consoleVideo();
    getPlatform()->setConsoleInfo(&video, kPEAcquireScreen);
    panicShow();
}

void VirtIOGPUFramebuffer::panicShow()
{
    struct vgpu_rect changed;

    (void)_screen->copyChanges(&changed);
    if (_panicBuffer != 0)
        (void)virtio_gpu_show(&_panicCore, _panicBuffer);
}

IOReturn VirtIOGPUFramebuffer::callPlatformFunction(const OSSymbol *name, bool wait, void *p1,
                                                    void *p2, void *p3, void *p4)
{
    if (name != gIOPlatformPanicActionKey)
        return super::callPlatformFunction(name, wait, p1, p2, p3, p4);
    if ((UInt32)(uintptr_t)p2 == kPEPanicBegin)
        panicBegin();
    else
        panicShow();
    return kIOReturnSuccess;
}

/* What Kernel/kext.sh names in the module's kmod_info. */
extern "C" kern_return_t VirtIOGPU_start(struct kmod_info *, void *);
extern "C" kern_return_t VirtIOGPU_stop(struct kmod_info *, void *);

extern "C" kern_return_t VirtIOGPU_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t VirtIOGPU_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
