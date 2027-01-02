/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the test driver and the program that calls it both know (Docs/spec/IOKit.md). */

#ifndef TEST_DEVICE_H
#define TEST_DEVICE_H

#include <stdint.h>

#define kTestDeviceClass "TestDevice"
#define kTestChildClass "TestChild"
#define kTestChildNumberKey "Number"  /* of a child, the number it was made with */
#define kTestWrittenKey "Written"     /* what setProperties() got last */
#define kTestClientsKey "Clients"     /* open connections */
#define kTestBigDataSize (200 * 1024) /* of the property "Big" */
#define kTestEntitlement "org.graphyx.iokit-test"

enum { /* connection types */
       kTestTypeOpen = 0,
       kTestTypeEntitled = 1, /* kTestEntitlement */
       kTestTypeRefused = 2,  /* an entitlement that no program has */
};

enum {                     /* selectors */
       kTestScalars,       /* any number in, 2 out: their sum, and how many */
       kTestReverse,       /* a structure in, one of the same size out, last byte first */
       kTestScalarsToData, /* 2 in: a size and a byte; a structure of that size out */
       kTestAsync,     /* async, 2 in: a result, and a count; then 0, 1, 2... come as arguments */
       kTestSharedSum, /* 1 out: the sum of the bytes in kTestMemoryShared */
       kTestQueueFill, /* 3 in: a first number, a count, a size; 1 out: how many there was room for
                        */
       kTestChildMake, /* 1 in: its number */
       kTestChildEnd,  /* 1 in: its number */
       kTestChildMessage,    /* 3 in: its number, a message type and its argument */
       kTestChildBusy,       /* 2 in: its number, and 1 or 0 for busy or not */
       kTestCircularEnqueue, /* a structure in, of at most kTestCircularEntry bytes */
       kTestSelectors
};

enum { /* memory types */
       kTestMemoryShared,
       kTestMemoryReadOnly, /* kTestReadOnlyByte in each byte */
       kTestMemoryQueue,
       kTestMemoryCircular,         /* read only */
       kTestMemoryCircularWritable, /* the same one */
};

enum {
    kTestSharedSize = 64 * 1024,
    kTestReadOnlyByte = 0x5a,
    kTestQueueEntries = 16, /* of kTestQueueEntrySize bytes */
    kTestQueueEntrySize = 64,
    kTestCircularEntries = 8,
    kTestCircularEntry = 40, /* not a multiple of 16 */
    kTestTrapArguments = 0,  /* the trap that gives the sum of its six arguments */
};

#endif
