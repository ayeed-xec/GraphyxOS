// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * A kernel unit that uses the firehose buffer the way xnu's libkern/os/log.c
 * does: through the installed <os/firehose_buffer_private.h>, with the
 * kernel's own firehose headers.
 */

#include <firehose/tracepoint_private.h>
#include <os/firehose_buffer_private.h>

firehose_buffer_t consumer_buffer;

void consumer_start(void)
{
    consumer_buffer = __firehose_buffer_create(0);
}

int consumer_valid(unsigned long size)
{
    return __firehose_kernel_configuration_valid(64, size);
}
