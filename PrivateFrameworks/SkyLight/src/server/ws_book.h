// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The order of the windows on screen, in memory that outlives the server: the next one has it from
// the moment the last one dies, wherever that was, and gives each window its place back (ADR-666).

#ifndef WS_BOOK_H
#define WS_BOOK_H

#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"
#include "ws_wire.h"

#define WS_BOOK_PLACES 16384u // no less than WS_SERVER_WINDOWS_MAX

struct ws_book {
    // The count of windows, twice, and in the lowest bit which of `places` has them. Other places
    // are written first and then this at once, so that there is no moment without an order.
    _Atomic uint64_t state;
    uint8_t round[WS_WIRE_TOKEN_SIZE];
    ws_window_id places[2][WS_BOOK_PLACES]; // front to back
};

// `memory` is sizeof(struct ws_book) bytes, aligned for it, with anything in them. `round` is of
// the servers whose windows are given back: what is from another one is forgotten.
struct ws_book *ws_book_open(void *memory, const uint8_t round[WS_WIRE_TOKEN_SIZE]);

// What was written last. Valid until the second ws_book_write after this.
size_t ws_book_read(const struct ws_book *book, const ws_window_id **places);

// Keeps the first WS_BOOK_PLACES of them. `places` is not the book's memory.
void ws_book_write(struct ws_book *book, const ws_window_id *places, size_t count);

#endif
