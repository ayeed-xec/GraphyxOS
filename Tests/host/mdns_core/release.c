/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "release.h"

#include "uDNS.h"
#include "uds_daemon.h"

static void release_names(DNameListElem **list)
{
    while (*list != NULL) {
        DNameListElem *one = *list;
        *list = one->next;
        mDNSPlatformMemFree(one);
    }
}

/* What the core keeps until its process ends, so that all that is left is a leak. */
void release_core(mDNS *m)
{
    AuthHash *hash = &m->rrauth;

    for (DNSServer *server = m->DNSServers, *next; server != NULL; server = next) {
        next = server->next;
        mDNSPlatformMemFree(server);
    }
    for (DomainEnumerationOp *one = m->domainsToDoEnumeration, *next; one != NULL; one = next) {
        next = one->next;
        for (size_t type = 0; type < mDNS_DomainTypeMaxCount; type++)
            if (one->enumerations[type] != NULL && one->enumerations[type]->domainList == NULL &&
                one->enumerations[type]->activeClientCount == 0)
                mDNSPlatformMemFree(one->enumerations[type]);
        mDNSPlatformMemFree(one);
    }
    release_names(&AutoBrowseDomains);
    release_names(&AutoRegistrationDomains);
    while (SearchList != NULL) {
        SearchListElem *one = SearchList;
        SearchList = one->next;
        if (one->AuthRecs == NULL)
            mDNSPlatformMemFree(one);
    }
    for (size_t slot = 0; slot < AUTH_HASH_SLOTS; slot++)
        for (AuthGroup *group = hash->rrauth_hash[slot], *next; group != NULL; group = next) {
            next = group->next;
            if (group->members != NULL)
                continue;
            if (group->name != (domainname *)group->namestorage)
                mDNSPlatformMemFree(group->name);
            mDNSPlatformMemFree(group);
        }
    for (AuthEntity *entity = hash->rrauth_free, *next; entity != NULL; entity = next) {
        next = entity->next;
        mDNSPlatformMemFree(entity);
    }
}
