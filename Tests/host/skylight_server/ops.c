// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ops.h"

struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_BOUNDS, .window = window};
    op.u.bounds = (struct ws_rect){x, y, width, height};
    return op;
}

struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative)
{
    struct ws_op op = {.kind = WS_OP_ORDER, .window = window};
    op.u.order.place = place;
    op.u.order.relative = relative;
    return op;
}

struct ws_op op_level(ws_window_id window, int32_t level)
{
    struct ws_op op = {.kind = WS_OP_SET_LEVEL, .window = window};
    op.u.level = level;
    return op;
}

struct ws_op op_alpha(ws_window_id window, float alpha)
{
    struct ws_op op = {.kind = WS_OP_SET_ALPHA, .window = window};
    op.u.alpha = alpha;
    return op;
}

struct ws_op op_flags(ws_window_id window, uint32_t flags)
{
    struct ws_op op = {.kind = WS_OP_SET_FLAGS, .window = window};
    op.u.flags = flags;
    return op;
}

struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_SURFACE, .window = window};
    op.u.contents.surface = surface;
    op.u.contents.width = width;
    op.u.contents.height = height;
    op.u.contents.damage = (struct ws_rect){0, 0, (int32_t)width, (int32_t)height};
    return op;
}

struct ws_op op_destroy(ws_window_id window)
{
    return (struct ws_op){.kind = WS_OP_DESTROY, .window = window};
}
