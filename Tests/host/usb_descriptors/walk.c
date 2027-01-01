/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "walk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "USBDescriptorCheck.h"

enum {
    kInterface = 4,
    kEndpoint = 5,
    kAssociation = 11,
    kHID = 0x21,
    kOfClass = 0x24,
    kCompanion = 48
};

/* The bytes are read through this, for the sanitizer and so that no read is left out. */
static volatile uint8_t last;

static void read_all(const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++)
        last = bytes[i];
}

static uint8_t *copy(const uint8_t *bytes, size_t size)
{
    uint8_t *own = malloc(size ? size : 1);

    if (own == NULL)
        abort();
    if (size > 0)
        memcpy(own, bytes, size);
    return own;
}

static void must(int holds, const char *what)
{
    if (!holds) {
        fprintf(stderr, "usb_descriptors: %s\n", what);
        abort();
    }
}

struct found walk_configuration(const uint8_t *bytes, size_t size)
{
    struct found found = {0};
    uint8_t *own = copy(bytes, size), *exact;
    unsigned int at = 0;

    found.length = USBConfigurationDescriptorCheck(own, (unsigned int)size);
    must(found.length <= size, "more came out than went in");
    exact = copy(own, found.length);
    free(own);
    if (found.length > 0)
        must((exact[2] | exact[3] << 8) == (int)found.length, "the total length is another one");
    /* IOUSBDevice::FindNextDescriptor, and what its callers read of what they find. */
    while (at < found.length) {
        const uint8_t *here = exact + at;

        must(here[0] >= 2, "a step of less than a header");
        must(here[0] <= found.length - at, "a step over the end");
        switch (here[1]) {
        case kInterface:
            read_all(here, 9);
            found.interfaces++;
            break;
        case kEndpoint:
            read_all(here, 7);
            found.endpoints++;
            break;
        case kAssociation:
            read_all(here, 8);
            break;
        case kCompanion:
            read_all(here, 6);
            break;
        case kOfClass:
            read_all(here, 3); /* IOUSBInterface::GetEndpointPropertiesV3: the use of a UAS pipe */
            break;
        case kHID:
            read_all(here, 6); /* IOUSBHIDDriver::newCountryCodeNumber */
            /* IOUSBHIDDriver::GetHIDDescriptor */
            for (unsigned int i = 0; i < USBHIDDescriptorsOwned(here); i++, found.owned++)
                read_all(here + 6 + 3 * (size_t)i, 3);
            break;
        default:
            break;
        }
        at += here[0];
    }
    must(at == found.length, "the last descriptor is not whole");
    /* A second look finds nothing more to cut. */
    must(found.length == 0 || USBConfigurationDescriptorCheck(exact, found.length) == found.length,
         "a second check cuts more");
    free(exact);
    return found;
}

size_t walk_string(const uint8_t *bytes, size_t got)
{
    uint8_t *own = copy(bytes, got);
    const unsigned int length = USBStringDescriptorLength(own, (unsigned int)got);

    must(length % 2 == 0 && length <= got && length != 2, "a length that no text has");
    read_all(own, length);
    free(own);
    return length == 0 ? 0 : (length - 2) / 2;
}
