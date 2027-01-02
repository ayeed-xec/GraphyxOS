/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the parts of the input test share: our devices, and calls to the kernel's. */
#pragma once

#include <IOKit/IODataQueueShared.h>
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <mach/mach.h>
#include <stdint.h>

#include "device.h"

#define VENDOR 0x1209 /* pid.codes, the vendor number for open source devices */

/* IOHIDResourceUserClient.h, IOHIDLibUserClient.h, IOHIDPrivateKeys.h */
enum { kCreateDevice = 0, kTerminateDevice = 1, kHandleReport = 2, kReportResult = 3 };
enum { kDeviceConnect = 0x00484944, kOpenDevice = 1, kCloseDevice = 2, kCreateQueue = 3 };
enum { kDisposeQueue = 4, kAddElement = 5, kStartQueue = 8, kUpdateValues = 10 };
enum { kResumeReports = 18, kNoDroppedReports = 0x10000 };
enum { kPostValues = 11, kGetReport = 12, kMaxQueues = 256 };
/* The keyboards of the program that opens each as early as it can. */
enum { kEarlyProduct = 400, kEarlyRounds = 32 };

/* IOHIDEventServiceUserClient.h */
enum { kOpenEvents = 0, kCloseEvents = 1 };
/* What stands at which byte of an event in the queue (Docs/spec/iohid.md, S5). */
enum { kPrefix = 28, kEventType = kPrefix + 4 };
enum { kKeyboardPage = 44, kKeyboardUsage = 46, kKeyboardDown = 48 };
enum { kPointerX = 44, kPointerY = 48, kPointerButtons = 56 };
enum { kTypeVendor = 1, kTypeKeyboard = 3, kTypeScroll = 6, kTypePointer = 17 };

struct device {
    mach_port_t maker;
    mach_port_t service;
    mach_port_t events;
    mach_port_t port;
    IODataQueueMemory *queue;
};

extern mach_port_t io_main;

uint32_t u32(const uint8_t *event, uint32_t at);
uint16_t u16(const uint8_t *event, uint32_t at);
kern_return_t call(mach_port_t connection, uint32_t selector, uint64_t scalar, uint32_t scalars,
                   const void *in, uint32_t in_size);
kern_return_t open_connection(mach_port_t service, uint32_t type, mach_port_t *connection);
mach_port_t find(const char *matching, int tries);
mach_port_t find_class(const char *name);
mach_port_t find_part(const char *class_name, uint32_t product, int tries);
mach_port_t find_events(uint32_t product, int tries);
kern_return_t create(struct device *device, uint32_t product, const uint8_t *descriptor,
                     uint32_t size);
void map_queue(struct device *device, uint32_t type);
uint32_t next(struct device *device, uint8_t *event, uint32_t room, uint32_t wait);
/* Set the properties of a registry entry, or of a connection, and say what came of it. */
kern_return_t set(mach_port_t entry, int is_connection, const char *properties);
kern_return_t report(struct device *device, const uint8_t *bytes, uint32_t size);

/* clients.c: programs that use a device in ways no honest one does; 0 when all is well. */
int hostile_clients(mach_port_t resource);
/* The parts of it that the user at the console runs without entitlements, beside the test. Each
   reads a byte from `go` when it may go on and writes one to `ready` when it has come so far. */
int refused_listener(int go, int ready);
int early_opener(int go, int ready);

/* usb.c: the keyboard and the mouse of Tests/boot/smoke-usb.sh. */
void usb(uint32_t events, uint32_t plugs);
