/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What <os/transaction_private.h> takes from libdispatch's header, for plain C. */

#ifndef OS_OBJECT_H
#define OS_OBJECT_H

#define OS_EXPORT extern __attribute__((visibility("default")))
#define OS_OBJECT_RETURNS_RETAINED
#define OS_OBJECT_DECL_CLASS(name) typedef struct name##_s *name##_t

void *os_retain(void *object);
void os_release(void *object);

#endif
