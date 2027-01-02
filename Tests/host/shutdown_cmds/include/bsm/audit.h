/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The part of xnu's <bsm/audit.h> that shutdown uses. */

#ifndef MODEL_BSM_AUDIT_H
#define MODEL_BSM_AUDIT_H

#define AUC_AUDITING 1
#define AUC_NOAUDIT 2
#define A_GETCOND 37

int auditon(int command, void *data, int length);

#endif
