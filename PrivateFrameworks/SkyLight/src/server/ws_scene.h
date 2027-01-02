// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The windows, who owns them, their order, and what a change makes dirty. One thread
// uses a scene. It knows nothing of messages, pixels or devices.

#ifndef WS_SCENE_H
#define WS_SCENE_H

#include "ws_region.h"

#define WS_SCENE_MAX_WINDOWS_PER_CLIENT 4096u

// A window number is the epoch in the top 7 bits and a rising count in the low 24, from 1,
// with bit 31 always 0. Numbers are never used twice within an epoch.
#define WS_EPOCH_MAX 127u
#define WS_EPOCH_SHIFT 24u

struct ws_window {
    ws_window_id id;
    ws_client_id client;
    struct ws_rect bounds; // all zero until first set
    int32_t level;         // any value, as on macOS
    float alpha;           // 0..1
    uint32_t flags;        // enum ws_window_flags
    bool on_screen;        // ordered in; says nothing of being covered
    bool was_on_screen;    // ordered in at least once
    bool visible;          // on screen and some point of it on a display and uncovered, at the
                           // last ws_scene_update_visibility
    uint32_t surface;      // the client's number for it; 0 when it has no contents
    uint32_t surface_width;
    uint32_t surface_height;
};

struct ws_book;  // ws_book.h
struct ws_scene; // opaque

// epoch is 1..WS_EPOCH_MAX. NULL when there is no memory or the epoch is wrong.
struct ws_scene *ws_scene_create(uint32_t epoch);
void ws_scene_destroy(struct ws_scene *scene);

// From now on `book` has the order of the windows on screen, whatever changes it, and what it has
// now is the last server's: its windows have their places until they are back (ws_scene_apply). A
// window that its client destroys or orders out, or that is on screen when its client goes, loses
// it. Before the first window, and once: else WS_ERR_INVALID. The book must outlive the scene.
enum ws_status ws_scene_keep_order(struct ws_scene *scene, struct ws_book *book);

// How many more windows this epoch has numbers for.
uint32_t ws_scene_numbers_left(const struct ws_scene *scene);

// The areas of all displays in global points. Copies the array. WS_ERR_INVALID for an empty
// one or one that fails ws_rect_valid, WS_ERR_LIMIT past WS_DISPLAYS_MAX; none at all is
// allowed. Makes all of every display dirty, also when nothing differs, and forgets damage
// elsewhere.
enum ws_status ws_scene_set_displays(struct ws_scene *scene, const struct ws_rect *displays,
                                     size_t count);

// A new window has empty bounds, level 0, alpha 1, no flags, no contents, and is off the
// screen. WS_ERR_LIMIT when the client has WS_SCENE_MAX_WINDOWS_PER_CLIENT, restored ones
// included, or the epoch's numbers are used up.
enum ws_status ws_scene_window_create(struct ws_scene *scene, ws_client_id client,
                                      ws_window_id *out);

// Gives a client back a number it had, of an earlier epoch or of this one. The window
// starts as a new one. WS_ERR_INVALID for a number that was never given out: count 0,
// epoch 0, a later epoch, or this one above its count. WS_ERR_NOT_OWNER for one in use.
enum ws_status ws_scene_window_restore(struct ws_scene *scene, ws_client_id client,
                                       ws_window_id id);

// Does all the ops in order, or none. On failure *failed (when not NULL) is the index of
// the op at fault, 0 for WS_ERR_NO_MEMORY, and the scene, its damage and its reports are as
// before. On success *failed is not written. Each op is checked in this order: kind, window
// exists (WS_ERR_NOT_FOUND, also after its DESTROY), owner (WS_ERR_NOT_OWNER), values
// (WS_ERR_INVALID). Rules:
//   - the remembered places are one list, front to back, of the windows on screen, whatever
//     their levels. The shown order is that list sorted by level, highest first, keeping
//     the list's order within a level. SET_LEVEL never changes the list;
//   - ORDER takes the window out of the list, then puts it next to `relative`, or in front
//     of (ABOVE) or behind (BELOW) all others when that is 0. The levels may differ.
//     `relative` may be another client's window. When it is one of the client's own it must be
//     on screen at that point of the commit: else WS_ERR_INVALID. When it is not the
//     client's own and is gone or off the screen, ORDER acts as with 0, since the client
//     could not know. The window itself, an unknown place, or OUT with a relative is
//     WS_ERR_INVALID. OUT of a window that is off the screen does nothing;
//   - the first ORDER of a restored window, when it is ABOVE 0, gives it back the place among the
//     others that it had with the last server, if that is known: a client restores its windows so,
//     from back to front, and other clients do the same at the same time. Where its own order says
//     otherwise, that holds: the window is not behind one it ordered so before;
//   - alpha is limited to 0..1; a NaN or an infinity is WS_ERR_INVALID, as on the wire;
//   - surface numbers belong to their client, so the same number of two clients is two
//     surfaces. Whether a surface exists is for the caller to check first;
//   - SET_SURFACE trusts `damage`. All of the window is dirty instead when it had no contents,
//     loses them, or their size in pixels changes. Damage with a side of 0 means no change.
//     Damage outside the surface or with a negative side (compare in 64 bits), or a surface
//     with a zero side, is WS_ERR_INVALID; so is surface 0 with anything else not 0;
//   - unknown flags and bounds that fail ws_rect_valid are WS_ERR_INVALID.
enum ws_status ws_scene_apply(struct ws_scene *scene, ws_client_id client, const struct ws_op *ops,
                              size_t count, size_t *failed);

// The client is gone: all its windows go, and its reports not yet taken. None of its
// surfaces is reported; the caller unmaps them all. Cannot fail: when there is no memory for
// damage, all of every display becomes dirty, which needs none.
void ws_scene_client_gone(struct ws_scene *scene, ws_client_id client);

// Brings `visible` up to date. It looks at every window on screen, whoever has it, so it is for
// once a frame and not for every change: a client must not pay for what another one shows. Does
// nothing when nothing changed. A window is covered only by on-screen windows in front of it that
// are WS_WINDOW_OPAQUE, have alpha 1 and have contents; the answer is exact, and takes time as
// ws_cover.h says. On WS_ERR_NO_MEMORY nothing has changed, and the next call tries again; it needs
// no memory when no window or no display is there.
enum ws_status ws_scene_update_visibility(struct ws_scene *scene);

// Valid until the next call that changes the scene. NULL when there is none.
const struct ws_window *ws_scene_find(const struct ws_scene *scene, ws_window_id id);

// The windows on screen, front to back. Writes at most `capacity` and returns how many
// there are in all.
size_t ws_scene_front_to_back(const struct ws_scene *scene, const struct ws_window **out,
                              size_t capacity);

// Moves what must be drawn again, in global points, into `out` (replacing it), and starts a
// fresh collection. On failure the damage stays and `out` is as it was. Damage covers at
// least what changed and is never more than 64 rectangles; it is brought back to that
// bound while it is collected, so no commit or client exit can grow it without limit. It
// lies within the displays,
// except that more than 64 are replaced by their bounds, which may take in places on none.
// Only a window that is on screen at the op makes damage; a change or a destroy of one that
// is not ordered in is silent, and ordering one in dirties what it shows then.
// With WS_WINDOW_SHADOW, WS_SHADOW_MARGIN points around the bounds are dirty too whenever the
// whole window is (order, bounds, level, alpha, flags, first or last contents, its end), but
// not for damage inside its contents. The grown rectangle may fail ws_rect_valid: cut it to
// the displays first.
enum ws_status ws_scene_take_damage(struct ws_scene *scene, struct ws_region *out);

// Windows whose `visible` is not what was last reported, one a call; a new window counts as
// reported not visible, and one that changed and changed back is not reported. Those on
// screen come first, front to back, then the others in no order to rely on. A window that a client
// destroyed is not reported. It says what the last ws_scene_update_visibility found, and allocates
// nothing. A successful ws_scene_apply ends the reports; the next update has them again. Draining
// to the end takes time linear in the number of reports, also when windows were made since.
bool ws_scene_next_visibility(struct ws_scene *scene, ws_window_id *window, bool *visible);

// Surfaces that stopped being any window's contents, one a call, in the order they were let
// go. A window that is ordered out keeps its contents (claim 37). What counts is the state
// after the whole commit: a surface set and replaced within it is reported too, and one that
// is some window's contents again at the end is not, and an unread report of it is
// withdrawn. Setting the same surface again releases nothing. Allocates nothing: room for a
// report is kept from the time a surface is set.
bool ws_scene_next_released(struct ws_scene *scene, ws_client_id *client, uint32_t *surface);

#endif
