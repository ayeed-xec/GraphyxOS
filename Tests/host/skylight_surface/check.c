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
    printf("skylight_surface: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
