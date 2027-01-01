/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Any descriptor a device can give, and then any reports: a size, the descriptor, and what is
   left as reports of the size that the descriptor promises, the last one cut short. */
#include "device.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2)
        return 0;

    const size_t descriptor = data[0] < size - 1 ? data[0] : size - 1;
    IOHIDEventQueue *const queue = new IOHIDEventQueue;
    IOHIDElementContainer *const device =
        open_device(std::vector<UInt8>(data + 1, data + 1 + descriptor), queue);

    if (device) {
        std::vector<UInt8> report(device->getMaxInputReportSize());
        AbsoluteTime time = 1;

        data += 1 + descriptor;
        size -= 1 + descriptor;
        /* One of the full size first: a report is longer than the input of a fuzzer can be. */
        for (size_t i = 0; size && i < report.size(); i++)
            report[i] = data[i % size];
        if (!report.empty())
            give_report(device, kIOHIDReportTypeInput, report.data(), report.size(), time++);
        while (size && !report.empty() && time < 20) {
            const size_t length = report.size() < size ? report.size() : size;

            give_report(device, (IOHIDReportType)(time % 3), data, length, time);
            time++;
            data += length;
            size -= length;
        }
        use_device(device);
        device->release();
    }
    queue->release();
    if (bytes_in_use != 0)
        abort();
    return 0;
}
