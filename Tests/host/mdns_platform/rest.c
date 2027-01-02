/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "rest.h"

#include "platform.h"
#include "uDNS.h"
#include "uds_daemon.h"

struct server rest_servers[4];
size_t rest_server_count;

mDNSBool mDNSPlatformSetDNSConfig(mDNSBool servers, mDNSBool search, domainname *name,
                                  DNameListElem **registration, DNameListElem **browsing,
                                  mDNSBool last)
{
    (void)search, (void)last;
    if (name != NULL)
        name->c[0] = 0;
    if (registration != NULL)
        *registration = NULL;
    if (browsing != NULL)
        *browsing = NULL;
    for (size_t i = 0; servers && i < rest_server_count; i++) {
        const struct server *one = &rest_servers[i];
        const domainname all = {.c = {0}};

        mDNS_AddDNSServer(&mDNSStorage, &all, interface_id(one->interface), 0, &one->address,
                          mDNSOpaque16fromIntVal(one->port), kScopeNone, 0, mDNSfalse, mDNSfalse,
                          mDNSfalse, mDNSfalse, 0, mDNStrue, mDNStrue, mDNSfalse);
    }
    return mDNStrue;
}

mStatus mDNSPlatformGetPrimaryInterface(mDNSAddr *v4, mDNSAddr *v6, mDNSAddr *router)
{
    *v4 = *v6 = *router = zeroAddr;
    return mStatus_UnsupportedErr;
}

void RecordUpdatedNiceLabel(mDNSs32 delay)
{
    (void)delay;
}

void FreeEtcHosts(mDNS *m, AuthRecord *record, mStatus result)
{
    (void)m, (void)record, (void)result;
}
