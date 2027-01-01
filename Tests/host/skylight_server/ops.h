// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The operations of a commit, by name.

#ifndef OPS_H
#define OPS_H

#include "ws_types.h"

struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height);
struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative);
struct ws_op op_level(ws_window_id window, int32_t level);
struct ws_op op_alpha(ws_window_id window, float alpha);
struct ws_op op_flags(ws_window_id window, uint32_t flags);
struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height);
struct ws_op op_destroy(ws_window_id window);

#endif
