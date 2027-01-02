// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the server maps of the memory that programs give it (ws_port_memory.h), and of their
// IOSurfaces (ws_port_iosurface.h).

#ifndef WS_PORT_MAPPING_H
#define WS_PORT_MAPPING_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stdint.h>

struct ws_port_mapping {
    mach_vm_address_t address;
    mach_vm_size_t size;      // whole pages
    mach_vm_address_t pixels; // the first one
    uint32_t iosurface;       // its number, 0 for a memory entry
};

// Whole pages for `size`, or 0 when that is not a number.
mach_vm_size_t ws_port_mapping_size(uint64_t size);
// Maps the first `size` bytes of what `right` names, for reading only. false when it is not
// memory, has not so many bytes, or is of a kind whose reading can fail later: a file's or
// purgeable. The right stays the caller's.
bool ws_port_map(mach_port_t right, uint64_t size, struct ws_port_mapping *out);
void ws_port_unmap(const struct ws_port_mapping *mapping);

#endif
