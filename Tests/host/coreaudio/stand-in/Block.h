// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Blocks as the compiler makes them (clang's "Block Implementation Specification"), for tests on
// Linux, which has no library for them.

#ifndef STAND_IN_BLOCK_H
#define STAND_IN_BLOCK_H

void *_Block_copy(const void *block);
void _Block_release(const void *block);
#define Block_copy(...) ((__typeof__(__VA_ARGS__))_Block_copy((const void *)(__VA_ARGS__)))
#define Block_release(...) _Block_release((const void *)(__VA_ARGS__))

#endif
