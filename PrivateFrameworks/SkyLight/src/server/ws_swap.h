// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The buffers of one display: which one is drawn in, sent to the device and seen (ADR-656). It
// makes no calls and has no clock, so every order of events can be tested on a host.
//
// A buffer goes FREE, DRAWN, READY, SENT, SEEN and is FREE again when another one is seen. One is
// drawn and one is on its way at a time. Frames are sent in the order they were drawn, and none is
// left out: the device is told what changed in a buffer since that buffer was last sent.

#ifndef WS_SWAP_H
#define WS_SWAP_H

#include "../shared/ws_types.h"

#define WS_SWAP_BUFFERS_MAX 3u

enum ws_swap_state {
    WS_SWAP_FREE,
    WS_SWAP_DRAWN, // between begin and end
    WS_SWAP_READY, // waits to be sent
    WS_SWAP_SENT,  // the device has not answered yet
    WS_SWAP_SEEN,
};

struct ws_swap {
    uint32_t count;
    uint64_t frames; // that were drawn without failing
    uint64_t done;   // the newest frame that is seen, by its refresh; 0 for none
    uint64_t told;   // the newest one that ws_swap_refresh gave
    struct {
        enum ws_swap_state state;
        uint64_t frame; // which of `frames` is in it; 0 when what is in it is not known
        uint64_t vsync_ns;
    } buffers[WS_SWAP_BUFFERS_MAX];
};

// Buffers with nothing known in them: at the start, and after the device made others or set its
// mode again. `seen` is the one on the screen, or `count` when none is. With one buffer it is a
// picture in memory that is copied to the screen, so it is free when it was seen. `count` is 1 to
// WS_SWAP_BUFFERS_MAX. Frames of the buffers before are forgotten; the next one has a later name,
// and stands for them.
void ws_swap_init(struct ws_swap *swap, uint32_t count, uint32_t seen);

// A buffer to draw in, and its age as begin_frame wants it. It is the free one that needs the
// least. false: none is free, or one is being drawn.
bool ws_swap_begin(struct ws_swap *swap, uint32_t *buffer, uint32_t *age);
// The buffer of the last begin is drawn, for the refresh `vsync_ns`; 0 when that failed. false:
// none is being drawn, and nothing is done.
bool ws_swap_end(struct ws_swap *swap, uint64_t vsync_ns);

// The buffer to send now. false: none is ready, or one is on its way.
bool ws_swap_next(const struct ws_swap *swap, uint32_t *buffer);
// The device took that buffer.
void ws_swap_sent(struct ws_swap *swap, uint32_t buffer);
// The device's answer. When it has shown the frame, the buffer seen before is free. Otherwise the
// frame is ready to be sent again. false: no frame is on its way.
bool ws_swap_answer(struct ws_swap *swap, bool shown);

// Whether a refresh has something to report: a frame that is drawn and was not told yet.
bool ws_swap_waits(const struct ws_swap *swap);
// `shown` for ws_server_vsync at the refresh `vsync_ns`: the newest frame that is seen, or 0 when
// that was told before. A frame meant for a later refresh waits for that one: the times may be up
// to half of `refresh_ns` apart.
uint64_t ws_swap_refresh(struct ws_swap *swap, uint64_t vsync_ns, uint64_t refresh_ns);

#endif
