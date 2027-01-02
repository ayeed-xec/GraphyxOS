// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdio.h>
#include <string.h>

#include "surface_layout.h"

static unsigned long checks, failures;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures < 20)                                                                     \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);               \
        }                                                                                          \
    } while (0)

static struct surface_layout L;

static bool make(uint64_t width, uint64_t height, uint64_t element, uint64_t row, uint64_t bytes)
{
    return surface_layout_make(
        &(struct surface_request){
            .whole = {.width = width, .height = height, .element_bytes = element, .row_bytes = row},
            .bytes = bytes},
        &L);
}

// The lines of windowserver/drawing on a Mac (claims 31 and 32).
static void as_measured(void)
{
    for (uint64_t width = 1; width <= 300; width++) {
        CHECK(make(width, 10, 4, 0, 0));
        CHECK(L.whole.row_bytes % 128 == 0 && L.whole.row_bytes >= width * 4 &&
              L.whole.row_bytes < width * 4 + 128);
        CHECK(L.bytes % 16384 == 0 && L.bytes >= L.whole.row_bytes * 10);
    }
    CHECK(make(64, 10, 4, 257, 0) && L.whole.row_bytes == 257);
    CHECK(!make(64, 10, 4, 255, 0));
    CHECK(make(16384, 1, 2, 0, 0) && L.whole.row_bytes == 32768);
    CHECK(!make(16385, 1, 1, 0, 0) && !make(1, 16385, 1, 0, 0));
    CHECK(make(1, 1, 4, 32768, 0) && !make(1, 1, 4, 32769, 0));
    CHECK(!make(0, 1, 4, 0, 0) && !make(1, 0, 4, 0, 0));
    CHECK(make(64, 64, 4, 0, 16385) && L.bytes == 32768);
    CHECK(!make(64, 64, 4, 0, 16383) && !make(1, 1, 1, 0, UINT64_MAX));
    CHECK(make(1, 1, 0, 0, 0) && L.whole.element_bytes == 1);
}

static void planes(void)
{
    struct surface_request nv12 = {.whole = {.width = 1921, .height = 1081},
                                   .plane_count = 2,
                                   .planes = {{.width = 1921, .height = 1081, .element_bytes = 1},
                                              {.width = 961, .height = 541, .element_bytes = 2}}};
    CHECK(surface_layout_make(&nv12, &L));
    CHECK(L.planes[0].row_bytes == 2048 - 128 + 128 && L.planes[0].offset == 0);
    CHECK(L.planes[1].offset == 2048 * 1081 && L.planes[1].row_bytes == 1922 + 126);
    CHECK(L.whole.width == 1921 && L.whole.row_bytes == L.planes[0].row_bytes);
    nv12.offsets_given = true; // both at 0, as they were asked to
    CHECK(surface_layout_make(&nv12, &L) && L.planes[1].offset == 0);
    nv12.planes[1].offset = UINT64_MAX - 100;
    CHECK(!surface_layout_make(&nv12, &L));
    nv12.plane_count = 5;
    CHECK(!surface_layout_make(&nv12, &L));
    // Blocks of 4 by 4 pixels in 8 bytes.
    struct surface_request blocks = {
        .whole = {
            .width = 5, .height = 9, .element_width = 4, .element_height = 4, .element_bytes = 8}};
    CHECK(surface_layout_make(&blocks, &L) && L.whole.size == 128 * 3);
}

static uint64_t seed = 88172645463325252u;
static uint64_t next(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    return seed ^= seed << 17;
}

static uint64_t odd(void)
{
    static const uint64_t edges[] = {0,          1,
                                     4,          127,
                                     128,        129,
                                     16383,      16384,
                                     16385,      32768,
                                     32769,      UINT32_MAX,
                                     UINT64_MAX, INT64_MAX,
                                     1ull << 32, (1ull << 32) - 16384,
                                     256,        UINT64_MAX - 127};
    const uint64_t r = next();
    if (r % 4 == 0)
        return edges[(r >> 8) % (sizeof edges / sizeof edges[0])];
    return (r >> 8) % (r % 4 == 1 ? 40000 : 300);
}

static void plane_random(struct surface_plane *plane)
{
    plane->width = odd();
    plane->height = odd();
    plane->element_width = next() % 3 == 0 ? odd() : 0;
    plane->element_height = next() % 3 == 0 ? odd() : 0;
    plane->element_bytes = next() % 2 == 0 ? next() % 17 : 0;
    plane->row_bytes = next() % 3 == 0 ? odd() : 0;
    plane->offset = next() % 3 == 0 ? odd() : 0;
    plane->size = next() % 5 == 0 ? odd() : 0;
}

static bool kept(uint64_t asked, uint64_t got)
{
    return asked == 0 || asked == got;
}

// Checked with 128 bits, by the last byte of the last element.
static void inside(const struct surface_plane *asked, const struct surface_plane *got)
{
    CHECK(kept(asked->row_bytes, got->row_bytes) && kept(asked->size, got->size) &&
          kept(asked->element_bytes, got->element_bytes) &&
          kept(asked->element_width, got->element_width) &&
          kept(asked->element_height, got->element_height));
    const unsigned __int128 row = (got->height - 1) / got->element_height;
    const unsigned __int128 column = (got->width - 1) / got->element_width;
    CHECK((column + 1) * got->element_bytes <= got->row_bytes);
    CHECK((unsigned __int128)got->offset + row * got->row_bytes +
              (column + 1) * got->element_bytes <=
          L.bytes);
}

static void random_requests(void)
{
    unsigned long made = 0;
    for (int i = 0; i < 3000000; i++) {
        struct surface_request request = {.bytes = next() % 4 == 0 ? odd() : 0,
                                          .plane_count = (uint32_t)(next() % 6),
                                          .offsets_given = next() % 2 == 0};
        plane_random(&request.whole);
        for (uint32_t p = 0; p < SURFACE_PLANES_MAX; p++)
            plane_random(&request.planes[p]);
        memset(&L, 0xA5, sizeof L);
        const struct surface_layout before = L;
        if (!surface_layout_make(&request, &L)) {
            CHECK(memcmp(&before, &L, sizeof L) == 0);
            continue;
        }
        made++;
        CHECK(L.bytes >= request.bytes && L.bytes % SURFACE_PAGE == 0 &&
              L.bytes <= SURFACE_BYTES_MAX && L.plane_count == request.plane_count);
        CHECK(L.whole.width == request.whole.width && L.whole.height == request.whole.height);
        for (uint32_t p = 0; p < L.plane_count; p++) {
            inside(&request.planes[p], &L.planes[p]);
            if (request.offsets_given)
                CHECK(L.planes[p].offset == request.planes[p].offset);
            else if (p > 0)
                CHECK(L.planes[p].offset >= L.planes[p - 1].offset + L.planes[p - 1].size);
        }
        if (L.plane_count == 0)
            inside(&request.whole, &L.whole);
    }
    CHECK(made > 10000);
}

int main(void)
{
    as_measured();
    planes();
    random_requests();
    printf("iosurface_layout: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
