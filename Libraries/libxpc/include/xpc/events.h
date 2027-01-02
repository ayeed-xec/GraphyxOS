// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Event streams (xpc_events(3)). A job says in its property list which events start it
 * (LaunchEvents); launchd keeps them and starts the job when one comes. The handler is called
 * on the queue with each event of the stream: a dictionary whose XPC_EVENT_KEY_NAME is the name
 * that the property list or xpc_set_event gave the entry, next to what the publisher sent. An
 * event counts as handled when the handler returns. Call it once for a stream, early: launchd
 * keeps the events for the job until it asks.
 */

#ifndef XPC_EVENTS_H
#define XPC_EVENTS_H

#include <xpc/base.h>
#include <xpc/connection.h>

XPC_BEGIN_DECLS

#define XPC_EVENT_KEY_NAME "XPCEventName"
XPC_EXPORT void xpc_set_event_stream_handler(const char *stream, dispatch_queue_t queue,
                                             xpc_handler_t handler);
/*
 * Adds the caller's own entry name to the stream, or replaces it; a NULL descriptor removes it.
 * The descriptor is a dictionary of plain values, whose meaning is the publisher's.
 */
XPC_EXPORT void xpc_set_event(const char *stream, const char *name, xpc_object_t descriptor);

XPC_END_DECLS

#endif
