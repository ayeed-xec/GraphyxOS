/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef PATTERN_H
#define PATTERN_H

#include <stdint.h>

/*
 * The pictures display.c draws and Tests/boot/display/look.c looks for, by number.
 * Neighbours differ, and so do rows, columns and pictures, so a byte too few, a
 * wrong row length or half of another picture shows. As 0x00RRGGBB.
 */
static inline uint32_t pattern_pixel(uint32_t picture, uint32_t x, uint32_t y)
{
    const uint32_t mixed = (x + 1) * 0x9e3779b1u ^ (y + 1) * 0x85ebca77u ^ picture * 0xc2b2ae3du;

    return (mixed ^ mixed >> 15) & 0xffffff;
}

#endif
