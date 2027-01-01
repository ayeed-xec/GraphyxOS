/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Between struct value and the objects of libxpc. */

#ifndef LAUNCHCTL_XPC_VALUES_H
#define LAUNCHCTL_XPC_VALUES_H

#include "target.h"
#include "value.h"

#include <xpc/xpc.h>

/* A new object, or NULL when there is no memory or a value of VALUE_OTHER. */
xpc_object_t xpc_from_value(const struct value *value);
/* Values below VALUE_DEPTH_MAX become VALUE_OTHER. NULL when there is no memory. */
struct value *value_from_xpc(xpc_object_t object);
int xpc_plist_label(const void *bytes, size_t length, char label[LABEL_MAX]);

#endif
