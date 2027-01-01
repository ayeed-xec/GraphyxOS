// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the stand-in offers beyond Core Foundation: counts of live objects, for leak tests.
#ifndef CF_STANDIN_H
#define CF_STANDIN_H

#include <CoreFoundation/CFBase.h>
#include <stdio.h>

// Objects of one type, or of all types, that were created and not yet freed. Constant strings,
// kCFNull, the booleans, the allocators and static instances are never counted.
long cf_live_objects(CFTypeID type);
long cf_live_objects_total(void);

// Writes one line, "<class name> <count>", for each type with live objects.
void cf_print_live_objects(FILE *out);

#endif
