/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * From configd's form of the DNS settings (dnsinfo.h) to the servers and search domains of
 * the core, by the table in Docs/spec/name-lookup.md (ADR-1182, ADR-1183).
 */

#include "settings.h"

#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "uDNS.h"
#include "uds_daemon.h" /* mDNSStorage */

static dns_config_t *current;
static bool has_new; /* settings that the core did not take yet */

/* ---- one resolver ---- */

static bool domain_of(const dns_resolver_t *resolver, domainname *domain)
{
    domain->c[0] = 0;
    return resolver->domain == NULL || resolver->domain[0] == 0 ||
           MakeDomainNameFromDNSNameString(domain, resolver->domain) != NULL;
}

static bool address_of(const struct sockaddr *from, mDNSAddr *address)
{
    if (from != NULL && from->sa_family == AF_INET) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)(const void *)from;

        address->type = mDNSAddrType_IPv4;
        memcpy(&address->ip.v4, &v4->sin_addr, sizeof(address->ip.v4));
        return true;
    }
    if (from != NULL && from->sa_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)(const void *)from;

        address->type = mDNSAddrType_IPv6;
        memcpy(&address->ip.v6, &v6->sin6_addr, sizeof(address->ip.v6));
        return true;
    }
    return false;
}

static void add_servers(mDNS *m, const dns_resolver_t *resolver, const domainname *domain,
                        ScopeType scope)
{
    const mDNSBool a = (resolver->flags & DNS_RESOLVER_FLAGS_REQUEST_A_RECORDS) != 0;
    const mDNSBool aaaa = (resolver->flags & DNS_RESOLVER_FLAGS_REQUEST_AAAA_RECORDS) != 0;
    const mDNSs32 service = scope == kScopeServiceID ? (mDNSs32)resolver->service_identifier : 0;
    const mDNSIPPort port =
        resolver->port != 0 ? mDNSOpaque16fromIntVal(resolver->port) : UnicastDNSPort;
    const mDNSu32 group = mDNS_GetNextResolverGroupID();
    mDNSu32 timeout = resolver->timeout != 0 ? resolver->timeout : DEFAULT_UDNS_TIMEOUT;

    for (int32_t i = 0; i < resolver->n_nameserver; i++) {
        mDNSAddr address;

        if (!address_of(resolver->nameserver[i], &address))
            continue;
        mDNS_AddDNSServer(m, domain, interface_id(resolver->if_index), service, &address, port,
                          scope, timeout, mDNSfalse, mDNSfalse, mDNSfalse, mDNSfalse, group, a,
                          aaaa, mDNSfalse);
        timeout = 0; /* the core adds up those of all servers for a question */
    }
}

/* A domain that is asked by multicast, such as local. */
static bool is_multicast(const dns_resolver_t *resolver)
{
    return resolver->options != NULL && strcmp(resolver->options, "mdns") == 0 &&
           (resolver->port == 5353 || resolver->n_nameserver == 0);
}

static void take_servers(mDNS *m, const dns_resolver_t *resolver, ScopeType scope)
{
    domainname domain;

    if (!domain_of(resolver, &domain))
        return;
    if (is_multicast(resolver))
        mDNS_AddMcastResolver(m, &domain, mDNSInterface_Any, resolver->timeout);
    else if (resolver->port != 5353)
        add_servers(m, resolver, &domain, scope);
}

/* Those of a service are for nobody, as no name is completed for its questions. */
static void take_search(const dns_resolver_t *resolver, ScopeType scope)
{
    const mDNSInterfaceID interface =
        scope == kScopeNone ? mDNSInterface_Any : interface_id(resolver->if_index);

    for (int32_t i = 0; scope != kScopeServiceID && i < resolver->n_search; i++) {
        domainname domain;

        if (resolver->search[i] != NULL && resolver->search[i][0] != 0 &&
            MakeDomainNameFromDNSNameString(&domain, resolver->search[i]) != NULL)
            mDNS_AddSearchDomain(&domain, interface);
    }
}

/* ---- the three lists ---- */

/* By search_order, and the order of the list where that is the same. */
static void sort(dns_resolver_t **resolvers, int32_t count)
{
    for (int32_t i = 1; i < count; i++) {
        dns_resolver_t *one = resolvers[i];
        int32_t place = i;

        for (; place > 0 && resolvers[place - 1]->search_order > one->search_order; place--)
            resolvers[place] = resolvers[place - 1];
        resolvers[place] = one;
    }
}

static void take_list(mDNS *m, dns_resolver_t **resolvers, int32_t count, ScopeType scope,
                      bool servers, bool search)
{
    for (int32_t i = 0; i < count; i++) {
        if (servers)
            take_servers(m, resolvers[i], scope);
        if (search)
            take_search(resolvers[i], scope);
    }
}

mDNSBool mDNSPlatformSetDNSConfig(mDNSBool servers, mDNSBool search, domainname *name,
                                  DNameListElem **registration, DNameListElem **browsing,
                                  mDNSBool last)
{
    (void)last;
    /* A name and domains of this machine in wide-area Bonjour have no settings here. */
    if (name != NULL)
        name->c[0] = 0;
    if (registration != NULL)
        *registration = NULL;
    if (browsing != NULL)
        *browsing = NULL;
    /* The core asks at other times too, and then keeps what it has. */
    if (!has_new)
        return mDNSfalse;
    if (current == NULL)
        return mDNStrue;
    take_list(&mDNSStorage, current->resolver, current->n_resolver, kScopeNone, servers, search);
    take_list(&mDNSStorage, current->scoped_resolver, current->n_scoped_resolver, kScopeInterfaceID,
              servers, search);
    take_list(&mDNSStorage, current->service_specific_resolver,
              current->n_service_specific_resolver, kScopeServiceID, servers, search);
    return mDNStrue;
}

dns_config_t *settings_take(mDNS *m, dns_config_t *config)
{
    dns_config_t *old = current;

    if (config == NULL ? old == NULL : old != NULL && config->generation == old->generation)
        return config;
    if (config != NULL) {
        sort(config->resolver, config->n_resolver);
        sort(config->scoped_resolver, config->n_scoped_resolver);
        sort(config->service_specific_resolver, config->n_service_specific_resolver);
    }
    current = config;
    has_new = true;
    uDNS_SetupDNSConfig(m);
    has_new = false;
    mDNS_ConfigChanged(m);
    return old;
}

/* The router and the address that faces it come with the connection to configd. */
mStatus mDNSPlatformGetPrimaryInterface(mDNSAddr *v4, mDNSAddr *v6, mDNSAddr *router)
{
    *v4 = *v6 = *router = zeroAddr;
    return mStatus_UnsupportedErr;
}

dns_config_t *settings_close(void)
{
    dns_config_t *last = current;

    current = NULL;
    return last;
}
