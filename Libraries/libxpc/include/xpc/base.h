// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef __XPC_BASE_H__
#define __XPC_BASE_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

#ifdef __cplusplus
#define XPC_BEGIN_DECLS extern "C" {
#define XPC_END_DECLS }
#else
#define XPC_BEGIN_DECLS
#define XPC_END_DECLS
#endif

#define XPC_EXPORT __attribute__((visibility("default")))

XPC_BEGIN_DECLS

typedef void *xpc_object_t;
typedef void *xpc_connection_t;
typedef void *xpc_endpoint_t;

struct _xpc_type_s;
typedef const struct _xpc_type_s *xpc_type_t;

XPC_END_DECLS

#endif
