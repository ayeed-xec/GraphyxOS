/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A device as the driver sees it: a descriptor, then reports. */
#pragma once
#include "kernel.h"

#include "IOHIDElementContainer.h"
#include "IOHIDElementPrivate.h"
#include "IOHIDEventQueue.h"
#include "IOHIDUsagePairSet.h"

/* The elements of a descriptor, each of which puts its values in `queue`; NULL if refused. */
IOHIDElementContainer *open_device(const std::vector<UInt8> &descriptor, IOHIDEventQueue *queue);

/* Give a report, in memory of exactly its size. */
void give_report(IOHIDElementContainer *device, IOHIDReportType type, const UInt8 *bytes,
                 size_t size, AbsoluteTime time);

/* Read every element in every way a client can, and write every report. */
void use_device(IOHIDElementContainer *device);
