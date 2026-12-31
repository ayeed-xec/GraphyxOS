/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_LIBPROC_H
#define MODEL_LIBPROC_H

#include <mach/message.h>
#include <stdint.h>

#define PROC_PIDPATHINFO_MAXSIZE 4096

int proc_pidpath_audittoken(audit_token_t *token, void *buffer, uint32_t size);

#endif
