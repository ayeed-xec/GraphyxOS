/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_MACH_MESSAGE_H
#define MODEL_MACH_MESSAGE_H

typedef struct {
    unsigned int val[8];
} audit_token_t;

typedef unsigned int mach_port_name_t;
#define MACH_PORT_NULL 0u

#endif
