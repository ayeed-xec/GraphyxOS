/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* launchd as launchctl reaches it: an XPC pipe to the bootstrap port (ADR-412). */

#ifndef LAUNCHCTL_TRANSPORT_H
#define LAUNCHCTL_TRANSPORT_H

#include "value.h"

/* The send of struct system; ctx is not used. */
int transport_send(void *ctx, const struct value *request, struct value **reply);

#endif
