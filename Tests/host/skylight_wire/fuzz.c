/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fuzzer for the window server wire format. Any input is decoded; what decodes must
 * encode again to exactly the same bytes, and a failed decode must leave the output
 * untouched.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_wire.h"

static int exercise(const uint8_t *data, size_t size)
{
    struct ws_message out;
    struct ws_message snapshot;
    struct ws_message again;
    enum ws_status status;
    uint8_t *buf;
    size_t buf_size;
    size_t len;
    uint32_t count;
    size_t off;
    struct ws_op op;

    memset(&out, 0xA5, sizeof(out));
    memcpy(&snapshot, &out, sizeof(out));
    status = ws_wire_decode(data, size, &out);
    if (status != WS_OK) {
        if (memcmp(&out, &snapshot, sizeof(out)) != 0)
            return 1;
        return 0;
    }
    buf_size = size > 160 ? size : 160;
    buf = malloc(buf_size);
    if (buf == NULL)
        return 0;
    if (out.type == WS_MSG_COMMIT) {
        struct ws_commit_writer writer;

        ws_commit_begin(&writer, buf, buf_size, out.serial);
        count = 0;
        off = 0;
        while (ws_wire_next_op(&out, &off, &op)) {
            if (!ws_commit_add(&writer, &op)) {
                free(buf);
                return 1;
            }
            count++;
        }
        if (count != out.u.commit.count || off != out.u.commit.size) {
            free(buf);
            return 1;
        }
        len = ws_commit_end(&writer);
    }
    else {
        len = ws_wire_encode(&out, buf, buf_size);
    }
    if (len != size || memcmp(buf, data, size) != 0) {
        free(buf);
        return 1;
    }
    if (ws_wire_decode(buf, len, &again) != WS_OK || again.type != out.type ||
        again.serial != out.serial) {
        free(buf);
        return 1;
    }
    free(buf);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (exercise(data, size) != 0) {
        fprintf(stderr, "fuzz invariant failed at size %zu\n", size);
        abort();
    }
    return 0;
}

#ifdef SKYLIGHT_FUZZ_STANDALONE
static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 32);
}

static size_t gen_random(uint8_t *buf, size_t cap)
{
    size_t len = (size_t)(rng_next() % (uint32_t)(cap + 1));
    size_t i;

    for (i = 0; i < len; i++)
        buf[i] = (uint8_t)rng_next();
    return len;
}

static size_t gen_header(uint8_t *buf, size_t cap)
{
    static const uint16_t types[] = {
        WS_MSG_HELLO,          WS_MSG_CREATE_WINDOW, WS_MSG_RESTORE_WINDOW,
        WS_MSG_COMMIT,         WS_MSG_QUERY_WINDOW,  WS_MSG_LIST_WINDOWS,
        WS_MSG_LIST_DISPLAYS,  WS_MSG_ADD_SURFACE,   WS_MSG_REMOVE_SURFACE,
        WS_MSG_SET_KEY_WINDOW, WS_MSG_ACTIVATE,      WS_MSG_SET_CURSOR,
        WS_MSG_WELCOME,        WS_MSG_REPLY,         WS_MSG_WINDOW_INFO,
        WS_MSG_EVENT,          WS_MSG_VISIBILITY,    WS_MSG_SURFACE_RELEASED,
        WS_MSG_PRESENTED,      WS_MSG_DISPLAY_INFO,  WS_MSG_DISPLAYS_CHANGED,
        WS_MSG_WINDOW_CREATED};
    size_t len = 16u + (size_t)(rng_next() % (uint32_t)(cap - 15u));
    uint16_t type = types[rng_next() % (sizeof(types) / sizeof(types[0]))];
    size_t i;

    if ((rng_next() & 7u) == 0)
        type = (uint16_t)rng_next();
    for (i = 16; i < len; i++)
        buf[i] = (uint8_t)rng_next();
    buf[0] = 0x57;
    buf[1] = 0x53;
    buf[2] = 0x56;
    buf[3] = 0x31;
    buf[4] = (uint8_t)WS_WIRE_VERSION;
    buf[5] = 0;
    buf[6] = (uint8_t)(type & 0xFFu);
    buf[7] = (uint8_t)(type >> 8);
    buf[8] = (uint8_t)(len & 0xFFu);
    buf[9] = (uint8_t)((len >> 8) & 0xFFu);
    buf[10] = (uint8_t)((len >> 16) & 0xFFu);
    buf[11] = (uint8_t)((len >> 24) & 0xFFu);
    buf[12] = (uint8_t)rng_next();
    buf[13] = (uint8_t)rng_next();
    buf[14] = (uint8_t)rng_next();
    buf[15] = (uint8_t)rng_next();
    if (type == WS_MSG_COMMIT && len >= 20) {
        uint32_t count = rng_next() % 4u;

        buf[16] = (uint8_t)(count & 0xFFu);
        buf[17] = (uint8_t)(count >> 8);
        buf[18] = 0;
        buf[19] = 0;
    }
    return len;
}

static size_t gen_valid_commit(uint8_t *buf, size_t cap)
{
    struct ws_commit_writer writer;
    struct ws_op op;
    size_t nops = (size_t)(rng_next() % 8u);
    size_t i;

    ws_commit_begin(&writer, buf, cap, rng_next());
    for (i = 0; i < nops; i++) {
        uint32_t k = rng_next() % 7u;

        memset(&op, 0, sizeof(op));
        op.kind = (uint16_t)(k + 1);
        op.window = rng_next();
        if (op.kind == WS_OP_ORDER) {
            op.u.order.place = rng_next() % 3u;
            if (op.u.order.place == WS_PLACE_OUT)
                op.u.order.relative = 0;
            else
                op.u.order.relative = rng_next();
        }
        else if (op.kind == WS_OP_SET_ALPHA) {
            uint32_t bits = rng_next() & 0x7F7FFFFFu;

            memcpy(&op.u.alpha, &bits, sizeof(bits));
        }
        else if (op.kind == WS_OP_SET_SURFACE) {
            op.u.contents.surface = rng_next();
            op.u.contents.width = rng_next();
            op.u.contents.height = rng_next();
            op.u.contents.damage.x = (int32_t)rng_next();
            op.u.contents.damage.y = (int32_t)rng_next();
            op.u.contents.damage.width = (int32_t)rng_next();
            op.u.contents.damage.height = (int32_t)rng_next();
        }
        else if (op.kind == WS_OP_SET_BOUNDS) {
            op.u.bounds.x = (int32_t)rng_next();
            op.u.bounds.y = (int32_t)rng_next();
            op.u.bounds.width = (int32_t)rng_next();
            op.u.bounds.height = (int32_t)rng_next();
        }
        else if (op.kind == WS_OP_SET_LEVEL) {
            op.u.level = (int32_t)rng_next();
        }
        else if (op.kind == WS_OP_SET_FLAGS) {
            op.u.flags = rng_next();
        }
        if (!ws_commit_add(&writer, &op))
            return 0;
    }
    return ws_commit_end(&writer);
}

int main(void)
{
    static uint8_t buf[40980];
    unsigned long iterations = 0;
    clock_t start = clock();
    clock_t now;

    do {
        size_t len;
        unsigned mode = (unsigned)(rng_next() % 8u);

        if (mode < 3) {
            len = gen_random(buf, 200);
        }
        else if (mode < 6) {
            len = gen_header(buf, 200);
        }
        else if (mode == 6) {
            len = gen_valid_commit(buf, sizeof(buf));
        }
        else {
            len = gen_header(buf, 200);
            if (len > 0)
                buf[rng_next() % (uint32_t)len] ^= (uint8_t)(1u << (rng_next() % 8u));
        }
        if (LLVMFuzzerTestOneInput(buf, len) != 0)
            return 1;
        iterations++;
        now = clock();
    } while ((double)(now - start) / (double)CLOCKS_PER_SEC < 3.0);
    printf("fuzz: %lu inputs\n", iterations);
    return 0;
}
#endif
