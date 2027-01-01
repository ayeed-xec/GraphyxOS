// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The memory of a surface on both sides (ADR-653). A program shares it by a send right; which
// kind of right, the server learns from the kernel and not from the message: a memory entry, which
// is here, or an IOSurface (ws_port_iosurface.h).

#ifndef WS_PORT_MEMORY_H
#define WS_PORT_MEMORY_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- in a program ----

// Memory that can be a surface: the `memory` of ws_client_add_surface. It has holders; the
// one who makes it is the first. ws_client_add_surface takes over a hold when it returns WS_OK,
// and the transport lets go of it when the client half forgets the memory.
struct ws_port_memory;

// New memory, all zero, that the program reads and writes and the server only reads. NULL: no
// memory, or `size` is 0.
struct ws_port_memory *ws_port_memory_create(size_t size);
// Memory that something else made and maps. `right` goes with every ADD_SURFACE and is taken over
// also when this fails.
struct ws_port_memory *ws_port_memory_create_with_right(mach_port_t right);
void *ws_port_memory_address(const struct ws_port_memory *memory);     // NULL for the second kind
mach_port_t ws_port_memory_right(const struct ws_port_memory *memory); // stays its own
void ws_port_memory_retain(struct ws_port_memory *memory);
void ws_port_memory_release(struct ws_port_memory *memory); // NULL is allowed

// ---- in the server ----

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
