/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#include "walk.h"

#include <IOHIDDescriptorParserPrivate.h>
#include <stdlib.h>
#include <string.h>

static void *buffer(size_t count, size_t size)
{
    void *const memory = calloc(count ? count : 1, size);
    if (!memory)
        abort();
    return memory;
}

static void read_capabilities(HIDPreparsedDataRef data, const HIDCapabilities *caps)
{
    const struct {
        HIDReportType type;
        UInt32 buttons;
        UInt32 values;
    } reports[] = {
        {kHIDInputReport, (UInt32)caps->numberInputButtonCaps, (UInt32)caps->numberInputValueCaps},
        {kHIDOutputReport, (UInt32)caps->numberOutputButtonCaps,
         (UInt32)caps->numberOutputValueCaps},
        {kHIDFeatureReport, (UInt32)caps->numberFeatureButtonCaps,
         (UInt32)caps->numberFeatureValueCaps},
    };
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); i++) {
        UInt32 count = reports[i].buttons;
        HIDButtonCapabilities *const buttons = buffer(count, sizeof(*buttons));
        (void)HIDGetButtonCapabilities(reports[i].type, buttons, &count, data);
        free(buttons);
        count = reports[i].values;
        HIDValueCapabilities *const values = buffer(count, sizeof(*values));
        (void)HIDGetValueCapabilities(reports[i].type, values, &count, data);
        free(values);
    }
}

struct walk walk_descriptor(const void *descriptor, size_t length)
{
    struct walk walk;
    memset(&walk, 0, sizeof(walk));
    void *const copy = malloc(length ? length : 1);
    if (!copy)
        abort();
    if (length)
        memcpy(copy, descriptor, length);

    HIDPreparsedDataRef data = NULL;
    walk.status = HIDOpenReportDescriptor(copy, length, &data, 0);
    if (walk.status == kHIDSuccess)
        walk.status = HIDGetCapabilities(data, &walk.caps);
    if (walk.status == kHIDSuccess) {
        UInt32 count = (UInt32)walk.caps.numberCollectionNodes;
        HIDCollectionExtendedNode *const nodes = buffer(count, sizeof(*nodes));
        walk.status = HIDGetCollectionExtendedNodes(nodes, &count, data);
        if (walk.status == kHIDSuccess && count > 1)
            walk.first_usage = (UInt32)nodes[1].collectionUsage;
        free(nodes);
        read_capabilities(data, &walk.caps);
    }
    if (data)
        (void)HIDCloseReportDescriptor(data);
    free(copy);
    return walk;
}
