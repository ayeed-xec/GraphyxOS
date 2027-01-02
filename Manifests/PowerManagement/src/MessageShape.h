/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A property list in a message to powerd comes from any program. These say
 * whether the values that powerd knows by name have the types it takes them
 * for. Other keys may hold anything: powerd passes them on and never reads
 * them.
 */

#ifndef MESSAGE_SHAPE_H
#define MESSAGE_SHAPE_H

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <stdint.h>

bool is_assertion(CFTypeRef properties);
bool is_list_of_assertions(CFTypeRef list);
bool is_power_source(CFTypeRef details);
/* Of a power source: a device beside the machine, and nothing that powers it. */
bool is_accessory(CFDictionaryRef details);
bool is_power_event(CFTypeRef event);

/* A time of a message as a whole number: 0 for less and for no number, and at
 * most INT32_MAX. */
uint64_t whole_seconds(CFTimeInterval seconds);

#endif
