// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "cards.h"

// There is no driver yet (phase 6), so there is no card, and programs find no device.

void cards_begin(struct control *control, mach_port_t set)
{
    (void)control;
    (void)set;
}

void cards_message(mach_msg_header_t *message)
{
    (void)message;
}

bool cards_start(void *context, uint32_t card)
{
    (void)context;
    (void)card;
    return false;
}

void cards_stop(void *context, uint32_t card)
{
    (void)context;
    (void)card;
}

bool cards_set(void *context, uint32_t card, double rate, uint32_t format,
               struct engine_card *changed)
{
    (void)context;
    (void)card;
    (void)rate;
    (void)format;
    (void)changed;
    return false;
}

void cards_lost(void *context, uint32_t card)
{
    (void)context;
    (void)card;
}
