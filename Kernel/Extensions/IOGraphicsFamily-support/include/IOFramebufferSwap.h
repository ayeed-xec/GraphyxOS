/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IOFRAMEBUFFERSWAP_H
#define IOFRAMEBUFFERSWAP_H

#include <stdint.h>

/*
 * Showing finished pictures without tearing (ADR-616): a type of connection to an
 * IOFramebuffer, beside kIOFBServerConnectType and kIOFBSharedConnectType. For
 * programs and the kernel.
 *
 * IOServiceOpen(framebuffer, task, kIOFBSwapConnectType, &connect) gives the one
 * connection there is, to a process that was signed with kIOFBSwapEntitlement as true;
 * any other gets kIOReturnNotPrivileged, root as well. A driver that cannot swap
 * answers kIOReturnBadArgument or kIOReturnUnsupported: then the picture is drawn in
 * the memory of the server connection.
 *
 *  1. kIOFBSwapGetInfo makes the buffers of the mode and describes them.
 *  2. IOConnectMapMemory64 with memory type n maps buffer n, cached.
 *  3. Draw in a buffer that is not on the screen, then kIOFBSwapPresent it.
 *  4. When its message comes, the buffer is on the screen and the one before it
 *     is free to draw in.
 *
 * Whoever looks at the display sees one picture or the other, never a mixture.
 * When the connection closes, or its process dies, the server connection's memory
 * is shown again.
 */

enum { kIOFBSwapConnectType = 0x73776170 }; /* 'swap' */
#define kIOFBSwapEntitlement "org.graphyx.iographics.swap"

#define kIOFBSwapMaxBuffers 3
#define kIOFBSwapMaxRects 16

/* What kIOFBSwapGetInfo returns. */
struct IOFBSwapInfo {
    uint32_t version;    /* 1 */
    uint32_t generation; /* of the buffers: another mode, another generation */
    uint32_t width, height;
    uint32_t bytesPerRow;
    uint32_t bitsPerPixel;
    uint32_t bufferCount;
    uint32_t onScreen; /* the buffer on the screen, or kIOFBSwapNoBuffer */
    uint64_t bytesPerBuffer;
    char pixelFormat[64]; /* as in IOPixelInformation */
};
#define kIOFBSwapNoBuffer UINT32_MAX

struct IOFBSwapRect {
    uint32_t x, y, width, height;
};

enum {
    /* struct out: IOFBSwapInfo. */
    kIOFBSwapGetInfo,
    /*
     * Asynchronous. Scalars in: buffer, generation, a number of the caller's.
     * Struct in: up to kIOFBSwapMaxRects rectangles of the buffer that changed
     * since this buffer was last presented; none at all shows it as it was. The
     * first time a buffer is presented all of it is taken, whatever they say, and
     * again after a frame of it that failed.
     *
     * The message carries the result and two arguments: the caller's number, and
     * the mach_absolute_time at which the display had the picture. A result of
     * kIOReturnAborted is a frame that the mode or the device changed under.
     *
     * Returned at once: kIOReturnBusy while a frame is on its way,
     * kIOReturnNotReady for a generation that is gone (ask for the info again),
     * kIOReturnBadArgument for the buffer on the screen, a buffer that does not
     * exist or a rectangle outside of it, kIOReturnOffline when no display is
     * there or it is off.
     */
    kIOFBSwapPresent,
    kIOFBSwapMethods
};

#endif
