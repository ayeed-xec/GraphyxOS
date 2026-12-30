/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef _bootstrap_protocol_server_
#define _bootstrap_protocol_server_

#include <mach/mach.h>

#define MIG_BAD_ID (-303)
#define MIG_BAD_ARGUMENTS (-304)
#define MIG_NO_REPLY (-305)

boolean_t bootstrap_protocol_server(mach_msg_header_t *InHeadP, mach_msg_header_t *OutHeadP);

#endif
