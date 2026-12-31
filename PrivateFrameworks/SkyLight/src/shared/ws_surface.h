/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_surface.h: the kernel-free core of WS-21 — the surface registry with use
 * counts, per-program limits and the death path. The design is
 * Docs/design/WS21-IOSURFACE.md. On the machine the kernel owns the counter
 * and this table maps its numbers; here the table owns the counter, so the
 * lifetime rules can be proven on the host before the kernel part exists.
 *
 * The map contract is the one ws_server.h pins: the mapped memory is
 * height * row_bytes bytes for width logical pixels; a reader takes a use and
 * keeps its view until it releases, even if the surface is unmapped or its
 * creator dies in between. Bytes a reader still holds stay charged to the
 * program and to the table's total until the last use is released.
 *
 * The table is the whole state: there is no global variable, so two tables
 * share nothing.
 *
 * Every allocation can fail: the call reports WS_ERR_NO_MEMORY and the state
 * is unchanged. Every number from a program is hostile: the limits refuse
 * before memory is taken, the shape is checked before it is multiplied, and a
 * surface number that is not in the caller's own table does not exist.
 */

#ifndef WS_SURFACE_H
#define WS_SURFACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"

#define WS_SURFACE_PER_CLIENT 24
#define WS_SURFACE_WIDTH_MAX 16384u
#define WS_SURFACE_HEIGHT_MAX 16384u
#define WS_SURFACE_ROW_BYTES_MAX 262144u
#define WS_SURFACE_BYTES_PER_CLIENT (96u * 1024 * 1024)
#define WS_SURFACE_BYTES_TOTAL (512u * 1024 * 1024)

struct ws_surface_table;

/*
 * One program's registry. bytes_used tracks the pixel memory its live
 * surfaces and draining reader views hold; bytes_total is this table's own
 * running total under the same rule, bounded by WS_SURFACE_BYTES_TOTAL.
 */
enum ws_status ws_surface_table_create(struct ws_surface_table **out);
void ws_surface_table_destroy(struct ws_surface_table *t);

/*
 * Create a surface of the given shape. width and height must be 1..
 * WS_SURFACE_WIDTH_MAX/HEIGHT_MAX; row_bytes must be at least width * 4, a
 * multiple of 4 and at most WS_SURFACE_ROW_BYTES_MAX; height * row_bytes must
 * not overflow size_t. Returns WS_ERR_INVALID for a bad shape before anything
 * is taken, and WS_ERR_LIMIT when the program already holds
 * WS_SURFACE_PER_CLIENT surfaces or the bytes would pass the program's or the
 * table's byte limit. *number is 0 on failure and is not written when number
 * itself is NULL.
 */
enum ws_status ws_surface_create(struct ws_surface_table *t, uint32_t width, uint32_t height,
                                 uint32_t row_bytes, uint32_t *number);

/*
 * Map a surface of this table: *pixels receives memory of exactly
 * height * row_bytes bytes (owned by the surface) and a use is taken so the
 * view stays valid until ws_surface_use_release. Returns WS_ERR_INVALID for a
 * number the table does not hold.
 */
enum ws_status ws_surface_map(struct ws_surface_table *t, uint32_t number, const void **pixels,
                              size_t *bytes);

/* Drop one use taken by ws_surface_map. The memory frees and the bytes leave
 * the program and table totals when the last use of an unmapped surface goes. */
void ws_surface_use_release(struct ws_surface_table *t, uint32_t number);

/* Unmap: the surface leaves the table now; readers' uses keep their view and
 * its bytes stay charged until the last release. */
void ws_surface_unmap(struct ws_surface_table *t, uint32_t number);

/* The creator died: every surface it still holds is unmapped in one pass. */
void ws_surface_client_dead(struct ws_surface_table *t);

/* The live count and mapped bytes of this table's program. */
size_t ws_surface_count(const struct ws_surface_table *t);
size_t ws_surface_bytes(const struct ws_surface_table *t);
size_t ws_surface_bytes_total(const struct ws_surface_table *t);

#endif /* WS_SURFACE_H */
