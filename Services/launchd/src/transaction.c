/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "launchd.h"

#include <signal.h>
#include <string.h>

void transaction_parse(struct log *log, const char *label, const struct plist *plist,
                       struct transaction_def *def)
{
    (void)log;
    (void)label;
    (void)plist;
    memset(def, 0, sizeof(*def));
}

uint32_t transaction_track_flags(const struct transaction_def *def)
{
    (void)def;
    return 0;
}

enum transaction_state transaction_state(struct runtime *rt, const struct service *svc)
{
    (void)rt;
    (void)svc;
    return TRANSACTION_UNTRACKED;
}

int transaction_end(struct runtime *rt, const struct service *svc)
{
    (void)rt;
    (void)svc;
    return 0;
}
