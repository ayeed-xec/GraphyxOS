/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host-test stand-in for <mach/message.h>: only audit_token_t is needed. */

#ifndef _HOST_MACH_MESSAGE_H_
#define _HOST_MACH_MESSAGE_H_

#include <stdint.h>

typedef struct {
    unsigned int val[8];
} audit_token_t;

#endif
