/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the core asks for and the program around it brings. */

#include "mDNSEmbeddedAPI.h"
#include "uds_daemon.h"

void RecordUpdatedNiceLabel(mDNSs32 delay)
{
    (void)delay;
}

void FreeEtcHosts(mDNS *m, AuthRecord *record, mStatus result)
{
    (void)m, (void)record, (void)result;
}
