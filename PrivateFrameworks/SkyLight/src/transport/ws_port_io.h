// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The calls to IOKit that the displays and the devices both make. The window server has no IOKit
// framework, which would bring CoreFoundation with it.

#ifndef WS_PORT_IO_H
#define WS_PORT_IO_H

#include <mach/mach.h>

mach_port_t ws_io_main(void); // null without IOKit

kern_return_t ws_io_open(mach_port_t service, uint32_t type, mach_port_t *out);
void ws_io_close(mach_port_t connection); // may be null, as what the next ones get
void ws_io_release(mach_port_t object);

mach_port_t ws_io_port_create(void); // with no right to send to it. Null: no memory
void ws_io_port_destroy(mach_port_t port);

// Every service of `class_name` to which `kind` happens, as an iterator that must be read until it
// is empty before `port` gets a message for the next. Null: it failed.
mach_port_t ws_io_notify(mach_port_t io, const char *kind, const char *class_name,
                         mach_port_t port);

#endif
