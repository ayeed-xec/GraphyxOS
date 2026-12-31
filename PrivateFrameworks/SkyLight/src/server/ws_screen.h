// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One display: when its next frame is due and which part of it must be drawn (ADR-592). It
// draws nothing itself and knows nothing of windows. One thread uses it.

#ifndef WS_SCREEN_H
#define WS_SCREEN_H

#include "ws_pacer.h"
#include "ws_region.h"
#include "ws_shadow.h"

// A buffer up to this many frames old is brought up to date; one that is older, or whose
// contents are not known, is drawn whole. Three buffers in turn give an age of at most 3.
#define WS_SCREEN_AGE_MAX 4u

// The places dirty in one display. When there is no memory for them it is the whole display.
struct ws_dirty {
    struct ws_region region;
    bool all;
};

struct ws_screen {
    struct ws_display display;
    struct ws_pacer pacer;
    struct ws_shadow shadow;                      // for the display's scale
    struct ws_dirty owed;                         // changed since the last frame was started
    struct ws_dirty drawing;                      // what belongs to the frame that is started
    struct ws_dirty past[WS_SCREEN_AGE_MAX - 1u]; // changed in the frame before that, and so on
    uint32_t past_count;
    uint64_t last_frame;     // what the last frame was named, or what the first must be later than
    struct ws_region whole;  // the display, kept so that drawing all of it needs no memory
    struct ws_region redraw; // see ws_screen_redraw
};

// All of the display is dirty, for a frame after `now` whose name is later than `last_frame`, 0 for
// none. budget_ns as in ws_server_config. After a failure ws_screen_free is harmless.
enum ws_status ws_screen_init(struct ws_screen *screen, const struct ws_display *display,
                              uint64_t budget_ns, uint64_t last_frame, uint64_t now);
void ws_screen_free(struct ws_screen *screen);

// The rectangle changed at `now`: a frame will come. false, with nothing done, when no point of
// it is on the display. Cannot fail.
bool ws_screen_damage(struct ws_screen *screen, struct ws_rect rect, uint64_t now);
void ws_screen_damage_all(struct ws_screen *screen, uint64_t now);

// Starts the frame that is due at `now` and returns its name: the refresh it is for, always
// later than the last one's. 0 when none is due. Then ws_screen_frame_done or
// ws_screen_frame_failed follows. What becomes dirty in between is for the frame after it.
uint64_t ws_screen_frame_due(struct ws_screen *screen, uint64_t now);
// The rectangle belongs to the frame that was started, too.
void ws_screen_frame_damage(struct ws_screen *screen, struct ws_rect rect);
// What to draw into a buffer of this age (ws_server.h) so that it shows the present: rectangles
// that do not overlap, all within the display. Valid until the next call.
const struct ws_region *ws_screen_redraw(struct ws_screen *screen, uint32_t age);
void ws_screen_frame_done(struct ws_screen *screen, uint64_t frame);
// No frame came of it: everything stays dirty, for the next refresh after `now`.
void ws_screen_frame_failed(struct ws_screen *screen, uint64_t now);

#endif
