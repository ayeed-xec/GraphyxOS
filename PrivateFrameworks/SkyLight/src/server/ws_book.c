// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_book.h"

#include <stdatomic.h>
#include <string.h>

_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "the state is stored at once");

struct ws_book *ws_book_open(void *memory, const uint8_t round[WS_WIRE_TOKEN_SIZE])
{
    struct ws_book *book = memory;
    if (memcmp(book->round, round, sizeof book->round) != 0) {
        // Empty first: whoever finds only a part of `round` starts here again.
        atomic_store_explicit(&book->state, 0, memory_order_seq_cst);
        atomic_thread_fence(memory_order_seq_cst);
        memcpy(book->round, round, sizeof book->round);
        atomic_thread_fence(memory_order_seq_cst);
    }
    return book;
}

size_t ws_book_read(const struct ws_book *book, const ws_window_id **places)
{
    const uint64_t state = atomic_load_explicit(&book->state, memory_order_acquire);
    *places = book->places[state & 1];
    return state >> 1 <= WS_BOOK_PLACES ? (size_t)(state >> 1) : 0;
}

void ws_book_write(struct ws_book *book, const ws_window_id *places, size_t count)
{
    const uint64_t bank = ~atomic_load_explicit(&book->state, memory_order_relaxed) & 1;
    if (count > WS_BOOK_PLACES)
        count = WS_BOOK_PLACES;
    if (count > 0)
        memcpy(book->places[bank], places, count * sizeof *places);
    atomic_store_explicit(&book->state, (uint64_t)count << 1 | bank, memory_order_release);
}
