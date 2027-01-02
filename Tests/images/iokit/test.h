// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Process 1 of Tests/boot/smoke-iokit.sh: IOKit.framework against the registry of the machine
// (registry.c) and a driver with known answers (Tests/kexts/iokit): calls.c, queues.c, notify.c.
// Then the command-line tools, CoreFoundation's bridge to XPC, and power.

#ifndef TEST_H
#define TEST_H

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdbool.h>
#include <stdint.h>

#include "check.h"
#include "test_device.h"

io_service_t device(void);              // the test driver, one reference for all
io_connect_t connect_to(uint32_t type); // IO_OBJECT_NULL if that fails
int64_t number_of(io_registry_entry_t entry, CFStringRef key);

void registry(void);
void calls(void);
void queues(void);
void notifications(void);
void descriptor(void);
void tools(void);
void bridge(void);
void power(void);
void sleep_notice(void);
int other(void); // the second process

#endif
