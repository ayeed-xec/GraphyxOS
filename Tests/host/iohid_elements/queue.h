/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The queues that elements put their values in; these ones only remember them. */
#pragma once
#include "kernel.h"

#include "IOHIDLibUserClient.h"
#include <IOKit/hid/IOHIDKeys.h>

class IOHIDElementPrivate;

class IOHIDEventQueue : public OSObject {
  public:
    OSArray *elements = NULL; /* of the device, not retained */
    std::vector<IOHIDElementValue> values;
    IOHIDElementPrivate *leaves = NULL; /* the element whose queue goes while a value waits */

    bool enqueue(void *data, UInt32 size);
    IOHIDQueueOptionsType getOptions() const { return 0; }
};

class IOHIDReportElementQueue : public IOHIDEventQueue {
  public:
    bool enqueue(IOHIDElementValue *value)
    {
        return IOHIDEventQueue::enqueue(value, value->totalSize);
    }
};
