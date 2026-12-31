/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_surface.c: the WS-21 surface registry — use counts,
 * limits, death — against the contract in ws_surface.h.
 */

#include "ws_surface.h"

#include <stdio.h>
#include <string.h>

static int checks;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static void test_create_map_release(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    CHECK(ws_surface_create(t, 32, 32, 128, &n) == WS_OK && n != 0);
    CHECK(ws_surface_count(t) == 1);
    CHECK(ws_surface_bytes(t) == (size_t)32 * 128);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, n, &pix, &bytes) == WS_OK);
    CHECK(pix != NULL && bytes == (size_t)32 * 128);
    ws_surface_use_release(t, n);
    ws_surface_unmap(t, n);
    CHECK(ws_surface_count(t) == 0 && ws_surface_bytes(t) == 0);
    ws_surface_table_destroy(t);
}

static void test_reader_keeps_view_past_unmap(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    CHECK(ws_surface_create(t, 16, 16, 64, &n) == WS_OK);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, n, &pix, &bytes) == WS_OK);
    ws_surface_unmap(t, n); /* the creator unmaps under the reader */
    CHECK(ws_surface_count(t) == 0);
    CHECK(pix != NULL && bytes == 16 * 64); /* the view still answers */
    ws_surface_use_release(t, n);           /* the reader is done: the memory frees */
    ws_surface_table_destroy(t);
}

static void test_death_with_reader(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    CHECK(ws_surface_create(t, 16, 16, 64, &n) == WS_OK);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, n, &pix, &bytes) == WS_OK);
    ws_surface_client_dead(t); /* the program dies with the window on screen */
    CHECK(ws_surface_count(t) == 0);
    CHECK(pix != NULL && bytes == 16 * 64); /* the compositor still reads */
    ws_surface_use_release(t, n);
    ws_surface_table_destroy(t);
}

static void test_death_without_reader_frees(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t a = 0, b = 0;
    CHECK(ws_surface_create(t, 16, 16, 64, &a) == WS_OK);
    CHECK(ws_surface_create(t, 32, 8, 128, &b) == WS_OK);
    ws_surface_client_dead(t);
    CHECK(ws_surface_count(t) == 0);
    CHECK(ws_surface_bytes(t) == 0);
    ws_surface_table_destroy(t);
}

static void test_limits(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    /* The count limit: 24 created, the 25th refused. */
    for (int i = 0; i < WS_SURFACE_PER_CLIENT; i++)
        CHECK(ws_surface_create(t, 8, 8, 32, &n) == WS_OK);
    CHECK(ws_surface_count(t) == WS_SURFACE_PER_CLIENT);
    uint32_t extra = 0;
    CHECK(ws_surface_create(t, 8, 8, 32, &extra) == WS_ERR_LIMIT && extra == 0);
    CHECK(ws_surface_count(t) == WS_SURFACE_PER_CLIENT); /* nothing taken */
    ws_surface_client_dead(t);
    ws_surface_table_destroy(t);
}

static void test_byte_limit(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    /* A 96 MiB surface fits exactly (16384 * 384 * 256 KiB rows); one more
     * byte does not. */
    CHECK(ws_surface_create(t, 16384, 384, 262144, &n) == WS_OK);
    CHECK(ws_surface_bytes(t) == WS_SURFACE_BYTES_PER_CLIENT);
    uint32_t other = 0;
    CHECK(ws_surface_create(t, 1, 1, 64, &other) == WS_ERR_LIMIT && other == 0);
    ws_surface_client_dead(t);
    CHECK(ws_surface_create(t, 1, 1, 64, &n) == WS_OK); /* room again */
    ws_surface_table_destroy(t);
}

static void test_invalid_inputs(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 99;
    CHECK(ws_surface_create(NULL, 8, 8, 32, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 0, 8, 32, &n) == WS_ERR_INVALID);
    CHECK(ws_surface_create(t, 8, 0, 32, &n) == WS_ERR_INVALID);
    CHECK(ws_surface_create(t, 8, 8, 31, &n) == WS_ERR_INVALID); /* row < width*4 */
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, 0, &pix, &bytes) == WS_ERR_INVALID);
    CHECK(ws_surface_map(t, 999, &pix, &bytes) == WS_ERR_INVALID);
    CHECK(ws_surface_map(t, 5, &pix, &bytes) == WS_ERR_INVALID); /* never created */
    ws_surface_use_release(t, 5); /* release of a dead number: nothing happens */
    ws_surface_unmap(t, 5);
    ws_surface_unmap(NULL, 1);
    CHECK(ws_surface_count(NULL) == 0 && ws_surface_bytes(NULL) == 0);
    ws_surface_client_dead(NULL);
    ws_surface_table_destroy(NULL);
    ws_surface_table_destroy(t);
}

static void test_double_unmap_and_reuse(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    CHECK(ws_surface_create(t, 8, 8, 32, &n) == WS_OK);
    ws_surface_unmap(t, n);
    ws_surface_unmap(t, n); /* the second unmap changes nothing */
    CHECK(ws_surface_count(t) == 0);
    CHECK(ws_surface_create(t, 8, 8, 32, &n) == WS_OK); /* the slot comes back */
    CHECK(ws_surface_count(t) == 1);
    ws_surface_table_destroy(t);
}

/* A reader still holding the view keeps the bytes charged, per program and
 * in the table's total, until the last use is released. */
static void test_reader_keeps_bytes_charged(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    uint32_t n = 0;
    const size_t one = WS_SURFACE_BYTES_PER_CLIENT; /* 96 MiB: the whole program limit */
    CHECK(ws_surface_create(t, 16384, 384, 262144, &n) == WS_OK);
    CHECK(ws_surface_bytes(t) == one);
    CHECK(ws_surface_bytes_total(t) == one);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, n, &pix, &bytes) == WS_OK && bytes == one);
    ws_surface_unmap(t, n); /* the creator unmaps under the reader */
    CHECK(ws_surface_count(t) == 0);
    CHECK(ws_surface_bytes(t) == one);       /* the reader still holds it */
    CHECK(ws_surface_bytes_total(t) == one); /* and the table total counts it */
    uint32_t blocked = 99;
    CHECK(ws_surface_create(t, 1, 1, 64, &blocked) == WS_ERR_LIMIT && blocked == 0);
    CHECK(ws_surface_count(t) == 0);
    ws_surface_use_release(t, n); /* the reader is done: the bytes are freed */
    CHECK(ws_surface_bytes(t) == 0);
    CHECK(ws_surface_bytes_total(t) == 0);
    uint32_t again = 0;
    CHECK(ws_surface_create(t, 1, 1, 64, &again) == WS_OK);
    ws_surface_table_destroy(t);
}

/* Four 96 MiB surfaces held only by readers cannot add up past the program's
 * 96 MiB limit (the old code let 384 MiB stand). */
static void test_four_held_surfaces_hit_limit(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    int created = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t n = 0;
        enum ws_status st = ws_surface_create(t, 16384, 384, 262144, &n);
        if (st != WS_OK) {
            CHECK(st == WS_ERR_LIMIT);
            CHECK(n == 0);
            break;
        }
        created++;
        const void *pix = NULL;
        size_t bytes = 0;
        CHECK(ws_surface_map(t, n, &pix, &bytes) == WS_OK);
        ws_surface_unmap(t, n); /* reader still holds the view */
    }
    CHECK(created == 1);
    CHECK(ws_surface_bytes(t) == WS_SURFACE_BYTES_PER_CLIENT);
    CHECK(ws_surface_bytes_total(t) == WS_SURFACE_BYTES_PER_CLIENT);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(t, 1, &pix, &bytes) == WS_ERR_INVALID); /* unmapped surface */
    ws_surface_use_release(t, 1);
    CHECK(ws_surface_bytes(t) == 0 && ws_surface_bytes_total(t) == 0);
    ws_surface_table_destroy(t);
}

/* The table is the whole state: a second table starts at zero bytes and its
 * total does not see the first table's surfaces. */
static void test_no_global_state(void)
{
    struct ws_surface_table *a = NULL, *b = NULL;
    CHECK(ws_surface_table_create(&a) == WS_OK);
    CHECK(ws_surface_table_create(&b) == WS_OK);
    uint32_t na = 0, nb = 0;
    CHECK(ws_surface_create(a, 16, 16, 64, &na) == WS_OK);
    CHECK(ws_surface_bytes(a) == 16 * 64);
    CHECK(ws_surface_bytes_total(a) == 16 * 64);
    CHECK(ws_surface_bytes_total(b) == 0);
    CHECK(ws_surface_create(b, 8, 8, 32, &nb) == WS_OK);
    CHECK(ws_surface_bytes_total(b) == 8 * 32);
    CHECK(ws_surface_bytes_total(a) == 16 * 64);
    ws_surface_table_destroy(a);
    CHECK(ws_surface_bytes_total(b) == 8 * 32);
    ws_surface_table_destroy(b);
}

/* *number is written only after the arguments are checked, and every size
 * rule is checked before any memory is allocated. */
static void test_argument_and_size_validation(void)
{
    struct ws_surface_table *t = NULL;
    CHECK(ws_surface_table_create(&t) == WS_OK);
    CHECK(ws_surface_create(t, 8, 8, 32, NULL) == WS_ERR_INVALID); /* no deref */
    uint32_t n = 77;
    CHECK(ws_surface_create(t, 8, 8, 32, &n) == WS_OK && n != 0);
    ws_surface_unmap(t, n);
    /* Row rules: at least width*4 and a multiple of 4. */
    CHECK(ws_surface_create(t, 8, 8, 31, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 8, 8, 33, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 8, 8, 34, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 8, 8, 32, &n) == WS_OK);
    ws_surface_unmap(t, n);
    /* Zero and beyond-limit dimensions. */
    CHECK(ws_surface_create(t, 0, 8, 32, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 8, 0, 32, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 16385, 1, 65540, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 1, 16385, 4, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 1, 1, 262148, &n) == WS_ERR_INVALID && n == 0);
    /* Multiplication overflow must be refused, never wrap to a small size. */
    CHECK(ws_surface_create(t, 0x40000001u, 1, 4, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 0xFFFFFFFFu, 0xFFFFFFFFu, 4, &n) == WS_ERR_INVALID && n == 0);
    CHECK(ws_surface_create(t, 16384, 16384, 65536, &n) == WS_ERR_INVALID ||
          n == 0); /* 1 GiB: past limits or refused, never taken */
    CHECK(ws_surface_count(t) == 0);
    CHECK(ws_surface_bytes(t) == 0);
    ws_surface_table_destroy(t);
}

/* One hostile program churning sizes and readers must not disturb another
 * program's table or make it run out of memory. */
static void test_hostile_program_isolation(void)
{
    struct ws_surface_table *good = NULL, *hostile = NULL;
    CHECK(ws_surface_table_create(&good) == WS_OK);
    CHECK(ws_surface_table_create(&hostile) == WS_OK);
    uint32_t g = 0;
    CHECK(ws_surface_create(good, 16, 16, 64, &g) == WS_OK);

    uint32_t seed = 0xC0FFEEu;
    for (int round = 0; round < 200; round++) {
        seed = seed * 1664525u + 1013904223u;
        uint32_t w = (seed >> 8) % 0x40000010u;
        uint32_t h = ((seed >> 16) % 0x20000u) + 1u;
        uint32_t row = (seed & 1u) ? (w > 40000u ? 262148u : w * 4u) : (w * 4u + 3u);
        uint32_t n = 0;
        if (ws_surface_create(hostile, w, h, row, &n) == WS_OK) {
            const void *pix = NULL;
            size_t bytes = 0;
            CHECK(ws_surface_map(hostile, n, &pix, &bytes) == WS_OK);
            ws_surface_unmap(hostile, n);
            ws_surface_use_release(hostile, n);
        }
        /* The surviving program's table still works and is its own. */
        const void *pix = NULL;
        size_t bytes = 0;
        CHECK(ws_surface_map(good, g, &pix, &bytes) == WS_OK && bytes == 16 * 64);
        ws_surface_use_release(good, g);
        CHECK(ws_surface_count(good) == 1);
        CHECK(ws_surface_bytes(good) == 16 * 64);
        CHECK(ws_surface_bytes_total(good) == 16 * 64);
    }
    ws_surface_table_destroy(hostile);
    const void *pix = NULL;
    size_t bytes = 0;
    CHECK(ws_surface_map(good, g, &pix, &bytes) == WS_OK && bytes == 16 * 64);
    ws_surface_use_release(good, g);
    ws_surface_table_destroy(good);
}

int main(void)
{
    test_create_map_release();
    test_reader_keeps_view_past_unmap();
    test_death_with_reader();
    test_death_without_reader_frees();
    test_limits();
    test_byte_limit();
    test_invalid_inputs();
    test_double_unmap_and_reuse();
    test_reader_keeps_bytes_charged();
    test_four_held_surfaces_hit_limit();
    test_no_global_state();
    test_argument_and_size_validation();
    test_hostile_program_isolation();
    printf("skylight_surface: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
