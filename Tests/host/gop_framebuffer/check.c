/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gop_framebuffer.h"

static int checks, failed;

#define CHECK(condition, what)                                                                     \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failed++;                                                                              \
            printf("FAIL line %d: %s: %s\n", __LINE__, #condition, what);                          \
        }                                                                                          \
    } while (0)

struct values {
    uint64_t base, size;
    uint32_t width, height, row_bytes, depth, masks[3];
};

static const struct values GOOD = {0x80000000, 1280 * 800 * 4,          1280, 800, 1280 * 4,
                                   32,         {0xff0000, 0xff00, 0xff}};

static struct gop_node node_of(const struct values *v)
{
    return (struct gop_node){{&v->base, 8},      {&v->size, 8},  {&v->width, 4}, {&v->height, 4},
                             {&v->row_bytes, 4}, {&v->depth, 4}, {v->masks, 12}};
}

static bool reads(struct values v, struct gop_mode *mode)
{
    const struct gop_node node = node_of(&v);

    return gop_mode_read(&node, mode);
}

static void check_read(void)
{
    struct gop_mode mode;
    struct values v = GOOD;
    struct gop_node node;

    CHECK(reads(v, &mode) && mode.length == 1280 * 800 * 4 && mode.component_bits == 8 &&
              strcmp(mode.format, "--------RRRRRRRRGGGGGGGGBBBBBBBB") == 0,
          "a good node");
    v.size = 0;
    CHECK(reads(v, &mode), "a firmware that names no size");
    v = GOOD;
    v.depth = 16;
    v.masks[0] = 0xf800, v.masks[1] = 0x7e0, v.masks[2] = 0x1f;
    CHECK(reads(v, &mode) && mode.component_bits == 6, "16 bits");

    /* Each property missing, too short and too long. */
    for (int i = 0; i < 7; i++) {
        struct gop_property *p;

        node = node_of(&GOOD);
        p = &((struct gop_property[]){node.base, node.size, node.width, node.height, node.row_bytes,
                                      node.depth, node.masks})[i];
        for (int kind = 0; kind < 3; kind++) {
            struct gop_property changed = *p;

            if (kind == 0)
                changed.bytes = NULL;
            else
                changed.length += kind == 1 ? -1u : 1u;
            node = node_of(&GOOD);
            *(i == 0   ? &node.base
              : i == 1 ? &node.size
              : i == 2 ? &node.width
              : i == 3 ? &node.height
              : i == 4 ? &node.row_bytes
              : i == 5 ? &node.depth
                       : &node.masks) = changed;
            CHECK(!gop_mode_read(&node, &mode), "a broken property");
        }
    }
#define BAD(field, value, what)                                                                    \
    v = GOOD;                                                                                      \
    v.field = (value);                                                                             \
    CHECK(!reads(v, &mode), what)
    BAD(base, 0, "no address");
    BAD(base, UINT64_MAX - 1000, "an address that wraps");
    BAD(size, 1280 * 800 * 4 - 1, "a picture larger than its memory");
    BAD(width, 127, "too narrow");
    BAD(width, 1281, "wider than a row");
    BAD(width, 0x40000500, "a width that wraps");
    BAD(height, 0, "no lines");
    BAD(height, 801, "more lines than memory");
    BAD(height, UINT32_MAX, "wild");
    BAD(row_bytes, 5119, "a row that is too short");
    BAD(row_bytes, 5121, "a row that is not whole pixels");
    BAD(row_bytes, UINT32_MAX - 3, "wild");
    BAD(depth, 24, "24 bits");
    BAD(depth, 0, "no bits");
    BAD(masks[1], 0x1ff00, "colours that share bits");
}

static void check_place(void)
{
    static const struct gop_range ranges[] = {
        {0x1000, 0}, {0x80000000, 1280 * 800 * 4}, {0xc0000000, 16 << 20}, {UINT64_MAX - 99, 100}};
    struct gop_mode mode;

    CHECK(reads(GOOD, &mode) && gop_mode_place(&mode, ranges, 4, 0) && mode.base == 0x80000000,
          "the device has it");
    mode.base++;
    CHECK(!gop_mode_place(&mode, ranges, 4, 0), "one byte beyond");
    mode.base = 0x7fffffff;
    CHECK(!gop_mode_place(&mode, ranges, 4, 0), "one byte before");
    CHECK(!gop_mode_place(&mode, ranges, 0, 0), "no memory");
    CHECK(gop_mode_place(&mode, ranges, 4, 0xc0000000) && mode.base == 0xc0000000, "moved");
    mode.base = 0x7fffffff;
    CHECK(!gop_mode_place(&mode, ranges, 4, 0xc1000000 - 4096) && mode.base == 0x7fffffff,
          "moved to where it does not fit");
    CHECK(!gop_mode_place(&mode, ranges, 4, UINT64_MAX - 50), "a wild console");
}

/* Whatever the node says, a mode that is taken is inside the device's memory. */
static void check_anything(void)
{
    static const uint32_t edges[] = {0,
                                     1,
                                     2,
                                     3,
                                     4,
                                     127,
                                     128,
                                     640,
                                     2560,
                                     4096,
                                     16384,
                                     16385,
                                     65536,
                                     1u << 18,
                                     1u << 30,
                                     1u << 31,
                                     UINT32_MAX - 3,
                                     UINT32_MAX};
    const struct gop_range range = {0x80000000, 16 << 20};
    int taken = 0;

    srand(3);
    for (int i = 0; i < 2000000; i++) {
        struct values v = GOOD;
        struct gop_mode mode;

        for (int j = rand() % 4; j >= 0; j--) {
            uint32_t edge = edges[(size_t)rand() % (sizeof(edges) / sizeof(edges[0]))];

            switch (rand() % 6) {
            case 0:
                v.base = rand() % 2 ? 0x80000000ull + edge : (uint64_t)edge << 32;
                break;
            case 1:
                v.size = rand() % 2 ? edge : 0;
                break;
            case 2:
                v.width = edge;
                break;
            case 3:
                v.height = edge;
                break;
            case 4:
                v.row_bytes = edge;
                break;
            default:
                v.depth = rand() % 2 ? 16 : edge;
                break;
            }
        }
        if (!reads(v, &mode) || !gop_mode_place(&mode, &range, 1, 0))
            continue;
        taken++;
        if (mode.base < range.base ||
            mode.base + (uint64_t)mode.row_bytes * mode.height > range.base + range.length ||
            (uint64_t)mode.width * mode.depth / 8 > mode.row_bytes || mode.width < 128)
            CHECK(false, "outside of the memory");
    }
    CHECK(taken > 10000, "some are taken");
}

int main(void)
{
    check_read();
    check_place();
    check_anything();
    printf("gop_framebuffer: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
