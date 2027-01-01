/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The kernel's integer types that IOHIDDescriptorParser.h uses, for a host. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t UInt8;
typedef uint32_t UInt32;
typedef int32_t SInt32;
typedef uint64_t UInt64;
typedef unsigned char Boolean;
typedef uint64_t IOByteCount;
typedef int32_t OSStatus;
typedef uintptr_t vm_size_t;

#ifndef __unused
#define __unused __attribute__((unused))
#endif

/* The parser is built with calloc under this name, so that a test can fail it. */
void *parser_calloc(size_t count, size_t size);
