/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "GOPFramebuffer.h"

#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOKitKeysPrivate.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/graphics/IOFramebufferModes.h>
#include <IOKit/pci/IOPCIDevice.h>

#define super IOFramebuffer

OSDefineMetaClassAndStructors(GOPFramebuffer, IOFramebuffer)

    static struct gop_property property(const IORegistryEntry *node, const char *name)
{
    const OSData *data = OSDynamicCast(OSData, node->getProperty(name));

    if (!data)
        return {NULL, 0};
    return {data->getBytesNoCopy(), data->getLength()};
}

/* The mode the loader handed over, if its memory is the provider's. */
bool GOPFramebuffer::readNode(IOService *provider)
{
    IORegistryEntry *node = IORegistryEntry::fromPath("/framebuffer", gIODTPlane);
    struct gop_range ranges[kMaxRanges];
    UInt32 count = 0;
    struct gop_property edid;
    PE_Video console;
    bool ok;

    if (!node)
        return false;
    const struct gop_node properties = {property(node, "base"),      property(node, "size"),
                                        property(node, "width"),     property(node, "height"),
                                        property(node, "row-bytes"), property(node, "depth"),
                                        property(node, "masks")};

    ok = gop_mode_read(&properties, &_mode);
    if (ok && OSDynamicCast(IOPCIDevice, provider)) {
        for (UInt32 i = 0; i < provider->getDeviceMemoryCount() && count < kMaxRanges; i++) {
            IODeviceMemory *memory = provider->getDeviceMemoryWithIndex(i);

            if (memory)
                ranges[count++] = {memory->getPhysicalSegment(0, NULL, kIOMemoryMapperNone),
                                   memory->getLength()};
        }
        bzero(&console, sizeof(console));
        getPlatform()->getConsoleInfo(&console);
        /* The lowest bits say that the address is a physical one. */
        ok = gop_mode_place(&_mode, ranges, count,
                            (console.v_baseAddr & 1) != 0 && console.v_width == _mode.width &&
                                    console.v_height == _mode.height &&
                                    console.v_rowBytes == _mode.row_bytes
                                ? console.v_baseAddr & ~3UL
                                : 0);
    }
    edid = property(node, "edid");
    if (ok && edid.bytes && edid.length % 128 == 0 && edid.length <= sizeof(_edid)) {
        memcpy(_edid, edid.bytes, edid.length);
        _edidLength = edid.length;
    }
    node->release();
    return ok;
}

IOService *GOPFramebuffer::probe(IOService *provider, SInt32 *score)
{
    if (!super::probe(provider, score) || !readNode(provider))
        return NULL;
    return this;
}

bool GOPFramebuffer::start(IOService *provider)
{
    IOPCIDevice *device = OSDynamicCast(IOPCIDevice, provider);
    IODeviceMemory *memory;

    if (device)
        device->setMemoryEnable(true);
    /* The family drops its mapping while it sets the mode, and a panic waits for
     * nobody: this one stays. */
    memory = IODeviceMemory::withRange(_mode.base, _mode.length);
    if (memory) {
        _panicMap = memory->map(kIOMapWriteCombineCache);
        memory->release();
    }
    /* A panic asks for the screen: see callPlatformFunction. */
    setProperty(kIOPlatformPanicActionKey, 0ull, 32);
    if (!super::start(provider))
        return false;
    IOLog("GOPFramebuffer: %u x %u, %u bits, at 0x%llx\n", _mode.width, _mode.height, _mode.depth,
          _mode.base);
    return true;
}

void GOPFramebuffer::free()
{
    OSSafeReleaseNULL(_panicMap);
    super::free();
}

/* The firmware's picture is where the kernel drew its first text. */
bool GOPFramebuffer::isConsoleDevice()
{
    return true;
}

IODeviceMemory *GOPFramebuffer::getApertureRange(IOPixelAperture aperture)
{
    if (aperture != kIOFBSystemAperture)
        return NULL;
    return IODeviceMemory::withRange(_mode.base, _mode.length);
}

const char *GOPFramebuffer::getPixelFormats()
{
    /* Names one after the other, each ended by a 0, and an empty one: the array
     * has 64 bytes and a name at most 32. */
    return _mode.format;
}

IOItemCount GOPFramebuffer::getDisplayModeCount()
{
    return 1;
}

IOReturn GOPFramebuffer::getDisplayModes(IODisplayModeID *modes)
{
    modes[0] = kMode;
    return kIOReturnSuccess;
}

IOReturn GOPFramebuffer::getInformationForDisplayMode(IODisplayModeID mode,
                                                      IODisplayModeInformation *info)
{
    if (mode != kMode)
        return kIOReturnUnsupportedMode;
    framebuffer_mode_information(info, _mode.width, _mode.height,
                                 kDisplayModeValidFlag | kDisplayModeSafeFlag |
                                     kDisplayModeDefaultFlag | kDisplayModeNativeFlag);
    return kIOReturnSuccess;
}

UInt64 GOPFramebuffer::getPixelFormatsForDisplayMode(IODisplayModeID, IOIndex)
{
    return 1;
}

IOReturn GOPFramebuffer::getPixelInformation(IODisplayModeID mode, IOIndex depth,
                                             IOPixelAperture aperture, IOPixelInformation *info)
{
    if (mode != kMode || depth != 0 || aperture != kIOFBSystemAperture)
        return kIOReturnUnsupportedMode;
    framebuffer_pixel_information(info, _mode.width, _mode.height, _mode.row_bytes, _mode.depth,
                                  _mode.masks);
    return kIOReturnSuccess;
}

IOReturn GOPFramebuffer::getCurrentDisplayMode(IODisplayModeID *mode, IOIndex *depth)
{
    if (mode)
        *mode = kMode;
    if (depth)
        *depth = 0;
    return kIOReturnSuccess;
}

IOReturn GOPFramebuffer::setDisplayMode(IODisplayModeID mode, IOIndex depth)
{
    return mode == kMode && depth == 0 ? kIOReturnSuccess : kIOReturnUnsupportedMode;
}

IOReturn GOPFramebuffer::getStartupDisplayMode(IODisplayModeID *mode, IOIndex *depth)
{
    return getCurrentDisplayMode(mode, depth);
}

IOReturn GOPFramebuffer::getTimingInfoForDisplayMode(IODisplayModeID mode,
                                                     IOTimingInformation *info)
{
    if (mode != kMode)
        return kIOReturnUnsupportedMode;
    framebuffer_timing_information(info, _mode.width, _mode.height);
    return kIOReturnSuccess;
}

IOReturn GOPFramebuffer::connectFlags(IOIndex, IODisplayModeID mode, IOOptionBits *flags)
{
    if (mode != kMode)
        return kIOReturnUnsupportedMode;
    *flags = kDisplayModeValidFlag | kDisplayModeSafeFlag | kDisplayModeDefaultFlag;
    return kIOReturnSuccess;
}

IOReturn GOPFramebuffer::getAttributeForConnection(IOIndex connection, IOSelect attribute,
                                                   uintptr_t *value)
{
    switch (attribute) {
    case kConnectionEnable:
        *value = 1;
        return kIOReturnSuccess;
    case kConnectionFlags:
        *value = 0;
        return kIOReturnSuccess;
    case kConnectionSupportsHLDDCSense:
        return hasDDCConnect(connection) ? kIOReturnSuccess : kIOReturnUnsupported;
    default:
        return super::getAttributeForConnection(connection, attribute, value);
    }
}

bool GOPFramebuffer::hasDDCConnect(IOIndex)
{
    return _edidLength != 0;
}

/* Blocks are counted from 1. */
IOReturn GOPFramebuffer::getDDCBlock(IOIndex, UInt32 number, IOSelect type, IOOptionBits,
                                     UInt8 *data, IOByteCount *length)
{
    if (type != kIODDCBlockTypeEDID || number == 0 || number > _edidLength / 128)
        return kIOReturnUnsupported;
    if (*length > 128)
        *length = 128;
    memcpy(data, _edid + (number - 1) * 128, *length);
    return kIOReturnSuccess;
}

/* A panic: the kernel's text takes the screen from whoever has it (ADR-615). */
IOReturn GOPFramebuffer::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2,
                                              void *p3, void *p4)
{
    PE_Video video = {};

    if (name != gIOPlatformPanicActionKey)
        return super::callPlatformFunction(name, wait, p1, p2, p3, p4);
    if ((UInt32)(uintptr_t)p2 != kPEPanicBegin || !_panicMap)
        return kIOReturnSuccess;
    video.v_baseAddr = _panicMap->getVirtualAddress();
    video.v_width = _mode.width;
    video.v_height = _mode.height;
    video.v_rowBytes = _mode.row_bytes;
    video.v_depth = _mode.depth;
    video.v_scale = kPEScaleFactor1x;
    getPlatform()->setConsoleInfo(&video, kPEAcquireScreen);
    return kIOReturnSuccess;
}

/* What Kernel/kext.sh names in the module's kmod_info. */
extern "C" kern_return_t GOPFramebuffer_start(struct kmod_info *, void *);
extern "C" kern_return_t GOPFramebuffer_stop(struct kmod_info *, void *);

extern "C" kern_return_t GOPFramebuffer_start(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}

extern "C" kern_return_t GOPFramebuffer_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
