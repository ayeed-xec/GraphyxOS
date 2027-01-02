// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Queues whose blocks run when the test says so. See CFBase.h.

#ifndef STAND_IN_DISPATCH_H
#define STAND_IN_DISPATCH_H

typedef struct dispatch_queue_s *dispatch_queue_t;

#ifdef __BLOCKS__
typedef void (^dispatch_block_t)(void);
void dispatch_async(dispatch_queue_t queue, dispatch_block_t block);
void dispatch_sync(dispatch_queue_t queue, dispatch_block_t block);
void dispatch_retain(dispatch_queue_t queue);
void dispatch_release(dispatch_queue_t queue);

dispatch_queue_t stand_in_queue(void); // has to be released
unsigned stand_in_queue_run(dispatch_queue_t queue);
#endif

#endif
