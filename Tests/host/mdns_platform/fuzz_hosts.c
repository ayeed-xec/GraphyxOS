/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Any bytes as the text of /etc/hosts. */

#include <stdlib.h>
#include <string.h>

#include "DNSCommon.h"
#include "hosts.h"

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

/* A name that comes out is one that the core can take. */
static void tell(void *context, const domainname *name, const mDNSAddr *address,
                 const domainname *same_as)
{
    (void)context;
    if (DomainNameLength(name) > MAX_DOMAIN_NAME || (address == NULL) == (same_as == NULL) ||
        (same_as != NULL && DomainNameLength(same_as) > MAX_DOMAIN_NAME) ||
        (address != NULL && address->type != mDNSAddrType_IPv4 &&
         address->type != mDNSAddrType_IPv6))
        abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    char *copy = malloc(size > 0 ? size : 1); /* of just its size */

    if (copy == NULL)
        abort();
    if (size > 0)
        memcpy(copy, bytes, size);
    hosts_parse(copy, size, tell, NULL);
    free(copy);
    return 0;
}
