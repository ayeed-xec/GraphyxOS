// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The second kind of memory that a program shares (ADR-653): an IOSurface, by the send right that
// IOSurfaceCreateMachPort makes. Only the server has this.

#ifndef WS_PORT_IOSURFACE_H
#define WS_PORT_IOSURFACE_H

#include "../shared/ws_table.h"
#include "../shared/ws_wire.h"
#include "ws_port_mapping.h"

// Maps the surface that `right` names, for reading only, and counts as one that uses it, so that
// its memory cannot be given away. false when it is no surface, is not of the width, height and
// row length in `info`, has other pixels than the server draws, has planes, or is of more than
// `max` bytes. `mapped` is the server's table of them. The right stays the caller's.
bool ws_port_iosurface_map(struct ws_table *mapped, mach_port_t right,
                           const struct ws_surface_info *info, uint64_t max,
                           struct ws_port_mapping *out);
void ws_port_iosurface_unmap(struct ws_table *mapped, const struct ws_port_mapping *mapping);

#endif
