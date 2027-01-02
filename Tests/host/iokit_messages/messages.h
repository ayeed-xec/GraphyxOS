// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the functions cut out of IOKitLib.c need around them.
#pragma once

#include <mach/mach.h>
#include <string.h>

#include <IOKit/OSMessageNotification.h>

#define __unused __attribute__((unused))

typedef mach_port_t io_service_t;
typedef mach_port_t io_iterator_t;
typedef struct __CFMachPort *CFMachPortRef;
typedef long CFIndex;
typedef struct OSNotificationHeader64 NotificationHeader;
typedef void (*IOServiceMatchingCallback)(void *refcon, io_iterator_t iterator);
typedef void (*IOServiceInterestCallback)(void *refcon, io_service_t service, uint32_t type,
                                          void *argument);
typedef void (*IOAsyncCallback0)(void *refcon, IOReturn result);
typedef void (*IOAsyncCallback1)(void *refcon, IOReturn result, void *a);
typedef void (*IOAsyncCallback2)(void *refcon, IOReturn result, void *a, void *b);
typedef void (*IOAsyncCallback)(void *refcon, IOReturn result, void **args, uint32_t count);

kern_return_t OSGetNotificationFromMessage(mach_msg_header_t *msg, uint32_t index, uint32_t *type,
                                           uintptr_t *reference, void **content, vm_size_t *size);
void IODispatchCalloutFromMessage(void *port, mach_msg_header_t *msg, void *info);
void IODispatchCalloutFromCFMessage(CFMachPortRef port, void *msg, CFIndex size, void *info);
