// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "service.h"

// The service is not there yet (phase 4), and programs are told so.

bool service_ask(const void *question, size_t size, void *answer, size_t *answer_size)
{
    (void)question;
    (void)size;
    (void)answer;
    *answer_size = 0;
    return false;
}

bool service_map(AudioObjectID device, size_t ring_size, void **ring,
                 const struct audio_clock_page **page)
{
    (void)device;
    (void)ring_size;
    *ring = NULL;
    *page = NULL;
    return false;
}

void service_unmap(AudioObjectID device, size_t ring_size, void *ring,
                   const struct audio_clock_page *page)
{
    (void)device;
    (void)ring_size;
    (void)ring;
    (void)page;
}
