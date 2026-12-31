/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef GOPFRAMEBUFFER_H
#define GOPFRAMEBUFFER_H

#include <IOKit/graphics/IOFramebuffer.h>

#include "gop_framebuffer.h"

/*
 * The display as the firmware left it: one mode, one buffer (ADR-613). It stands
 * on the PCI device whose memory the picture is in, so that a driver that knows
 * the device wins the match, or else on the loader's node.
 */
class GOPFramebuffer : public IOFramebuffer {
    OSDeclareDefaultStructors(GOPFramebuffer);

  public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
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
    IOReturn getAttributeForConnection(IOIndex connection, IOSelect attribute,
                                       uintptr_t *value) override;
    bool hasDDCConnect(IOIndex connection) override;
    IOReturn getDDCBlock(IOIndex connection, UInt32 number, IOSelect type, IOOptionBits options,
                         UInt8 *data, IOByteCount *length) override;
    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3,
                                  void *p4) override;

  private:
    enum { kMode = 1, kMaxRanges = 8 };

    bool readNode(IOService *provider);

    struct gop_mode _mode;
    UInt8 _edid[512];
    UInt32 _edidLength;
    IOMemoryMap *_panicMap;
};

#endif
