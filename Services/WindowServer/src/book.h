// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The memory of the order of windows (ADR-666): a file, mapped, so that the kernel has every store
// of a server that dies. What is in it is ws_book.h's.

#ifndef BOOK_H
#define BOOK_H

#include <stddef.h>

// The file's `size` bytes, as the last server left them; all zero when there was none, or one that
// not only we can have written. They stay mapped until this process ends. NULL when it cannot be.
void *book_map(const char *directory, size_t size);

#endif
