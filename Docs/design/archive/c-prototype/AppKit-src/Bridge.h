/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The seam between the Objective-C object model and the C core.
 *
 * AppKit's public surface is Objective-C classes (AppKit/NSView.h and the rest
 * of include/AppKit). The behaviour behind them -- the view tree, the
 * compositor, the control state machine, the window and the event queue -- is
 * the C core that already passes Tests/apps/ui-runtime. This header is the only
 * place the two meet, and it is deliberately boring: opaque handles, no
 * structures shared across the seam, no name that exists in either public
 * header.
 *
 * Why a bridge instead of including the C surface from the .m files: an
 * Objective-C class and a C struct cannot both be called NSView in one
 * translation unit. The core's tags are distinct for that reason; the public C
 * aliases (NSView == struct View and friends) stay in the C half of
 * AppKit/AppKit.h so no existing caller changes.
 *
 * Every function here is safe on NULL, so an Objective-C method never needs a
 * nil guard of its own.
 */
#ifndef BRIDGE_H
#define BRIDGE_H

#include <CoreGraphics/CoreGraphics.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Draw callback: an Objective-C target and selector travel as a boxed pair so
 * the bridge needs no knowledge of classes. */
typedef void (*DrawFunc)(void *context, CGContextRef cg);

/* Views ---------------------------------------------------------------- */

void *bridge_view_create(CGRect frame);
void bridge_view_release(void *view);
void bridge_view_add_subview(void *parent, void *child);
void bridge_view_remove_from_superview(void *view);
void *bridge_view_superview(void *view);
size_t bridge_view_subview_count(void *view);
void *bridge_view_subview_at(void *view, size_t index);
CGRect bridge_view_frame(void *view);
void bridge_view_set_frame(void *view, CGRect frame);
CGRect bridge_view_bounds(void *view);
CGRect bridge_view_frame_in_window(void *view);
void bridge_view_set_hidden(void *view, bool hidden);
bool bridge_view_is_hidden(void *view);
void bridge_view_set_needs_display(void *view, bool needed);
bool bridge_view_needs_display(void *view);
void bridge_view_set_background(void *view, CGFloat r, CGFloat g, CGFloat b, CGFloat a);
void bridge_view_set_draw_func(void *view, DrawFunc draw, void *context);
void *bridge_view_hit_test(void *view, CGPoint point);

/* The Objective-C object that owns a C view. The tree is the core's, so a
 * parent, a hit or an indexed subview comes back as a C pointer; the class layer
 * stores itself here once in -init and finds it again on the way out. NULL on
 * views the core created by itself. */
void bridge_view_set_object(void *view, void *object);
void *bridge_view_object(void *view);

void bridge_window_set_object(void *window, void *object);
void *bridge_window_object(void *window);

/* Controls ------------------------------------------------------------- */

/* A button is a view plus the button half of the control state machine. */
void *bridge_button_create(CGRect frame, const char *title);
void bridge_button_set_title(void *button, const char *title);
const char *bridge_button_title(void *button);
void bridge_button_set_checkbox(void *button, bool checkbox);
bool bridge_button_is_checkbox(void *button);
void bridge_button_set_state(void *button, bool on);
bool bridge_button_get_state(void *button);
void bridge_button_set_enabled(void *button, bool enabled);
bool bridge_button_is_enabled(void *button);
/* Fires the target-action pair, the thing a click does. */
void bridge_control_fire_action(void *control);

/* Control target-action: the Objective-C side passes its object and selector,
 * the bridge calls back through this shape. */
typedef void (*ActionFunc)(void *target, void *sender);
void bridge_control_set_action(void *control, void *target, ActionFunc action);

/* Windows -------------------------------------------------------------- */

void *bridge_window_create(CGRect content_rect, const char *title);
void bridge_window_release(void *window);
void bridge_window_set_content_view(void *window, void *view);
void *bridge_window_content_view(void *window);
void bridge_window_set_title(void *window, const char *title);
const char *bridge_window_title(void *window);
CGRect bridge_window_frame(void *window);
void bridge_window_set_frame(void *window, CGRect frame);
void bridge_window_make_key_and_order_front(void *window);
void bridge_window_order_out(void *window);
bool bridge_window_is_visible(void *window);
void bridge_window_close(void *window);
CGFloat bridge_window_titlebar_height(void);

/* Application ---------------------------------------------------------- */

void *bridge_application_shared(void);
void bridge_application_set_object(void *application, void *object);
void *bridge_application_object(void *application);
void bridge_application_add_window(void *application, void *window);
size_t bridge_application_window_count(void *application);
void *bridge_application_window_at(void *application, size_t index);
void *bridge_application_key_window(void *application);
size_t bridge_application_run(void *application);
void bridge_application_stop(void *application);
bool bridge_application_is_running(void *application);

#ifdef __cplusplus
}
#endif

#endif /* BRIDGE_H */
