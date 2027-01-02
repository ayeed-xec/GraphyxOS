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

bool is_assertion(CFTypeRef properties);
bool is_list_of_assertions(CFTypeRef list);
bool is_power_source(CFTypeRef details);
bool is_power_event(CFTypeRef event);

#endif
