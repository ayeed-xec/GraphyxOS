// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The framebuffers of the machine, as IOKit has them: Apple's server connection for the modes and
// what happens to a display, and the swap connection (IOFramebufferSwap.h, ADR-616) for its
// buffers where the driver has one. It decides nothing: that is ws_port_displays.

#ifndef WS_PORT_DEVICE_H
#define WS_PORT_DEVICE_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_swap.h"

struct ws_devices; // opaque: who watches for new ones
struct ws_device;  // opaque: one framebuffer that is ours

struct ws_devices *ws_devices_create(void); // NULL: no memory, or no IOKit
void ws_devices_destroy(struct ws_devices *devices);
// A message comes to this port when there may be another one.
mach_port_t ws_devices_port(const struct ws_devices *devices);
// The next framebuffer that came, not opened yet; true with NULL when there is no other. false: no
// memory, and it is still there to be asked for.
bool ws_devices_next(struct ws_devices *devices, struct ws_device **out);

enum ws_device_opening {
    WS_DEVICE_OPENED,
    // Somebody else has it, or memory is short: ask again. A server that was killed is somebody
    // else until the kernel has ended its connections, which it does after its parent was told.
    WS_DEVICE_HELD,
    WS_DEVICE_LOST, // the framebuffer has gone
};
// Until it is OPENED only this, ws_device_port, ws_device_read and ws_device_close are allowed.
enum ws_device_opening ws_device_open(struct ws_device *device);
void ws_device_close(struct ws_device *device);
// Everything that happens to the device is a message to this port.
mach_port_t ws_device_port(const struct ws_device *device);

enum ws_device_event_kind {
    WS_DEVICE_NOTHING,
    WS_DEVICE_SHOWN,  // the frame `number` is on the screen
    WS_DEVICE_FAILED, // it will not be
    WS_DEVICE_PLUG,   // a display came, went or wants another size: ws_device_plugged
    WS_DEVICE_SLEEP,  // ws_device_acknowledge with `number` when nothing is sent any more
    WS_DEVICE_WAKE,   // and here before the next frame is
    WS_DEVICE_GONE,   // for good
};
struct ws_device_event {
    enum ws_device_event_kind kind;
    uint64_t number;
};
struct ws_device_event ws_device_read(const struct ws_device *device,
                                      const mach_msg_header_t *message);
void ws_device_acknowledge(struct ws_device *device, uint64_t number);
// Looks at the display that is there now, and sets the mode it likes best.
void ws_device_plugged(struct ws_device *device);
// Sets a mode of that size; 0 by 0 is the one the display likes best. false: it has none. Otherwise
// the buffers are gone, also when the display did not take it.
bool ws_device_set_mode(struct ws_device *device, uint32_t width, uint32_t height);

struct ws_device_picture {
    uint32_t width, height;
    uint32_t refresh_mhz; // thousandths of a hertz, never 0
    size_t row_bytes;
    uint32_t count; // of buffers
    uint32_t seen;  // the buffer on the screen, or `count`
    void *pixels[WS_SWAP_BUFFERS_MAX];
};
enum ws_device_state {
    WS_DEVICE_ON,
    WS_DEVICE_OFF,     // no display is there; PLUG tells of one
    WS_DEVICE_TROUBLE, // it may work later
};
// The buffers of the mode there is now. Those of the call before are gone. There are none unless it
// is ON.
enum ws_device_state ws_device_picture(struct ws_device *device, struct ws_device_picture *out);

struct ws_device_rect { // of pixels, within the picture; as struct IOFBSwapRect
    uint32_t x, y, width, height;
};
#define WS_DEVICE_RECTS_MAX 16u

enum ws_device_result {
    WS_DEVICE_TAKEN, // SHOWN or FAILED comes with this number
    WS_DEVICE_DONE,  // it is on the screen, and no message comes
    WS_DEVICE_LATER, // it has no room now
    WS_DEVICE_STALE, // the buffers are of another mode, or the display is off: ws_device_picture
};
// Shows a buffer. `rects` is what changed in it since it was last given here.
enum ws_device_result ws_device_present(struct ws_device *device, uint32_t buffer, uint64_t number,
                                        const struct ws_device_rect *rects, uint32_t count);

#endif
