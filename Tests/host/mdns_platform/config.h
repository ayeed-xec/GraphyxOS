/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* DNS settings in configd's form, put together from short lists. */

#ifndef CONFIG_H
#define CONFIG_H

#include <dnsinfo.h>

enum { BOTH = DNS_RESOLVER_FLAGS_REQUEST_ALL_RECORDS };
enum { ANY_LIST, SCOPED_LIST, SERVICE_LIST };

/* One resolver; lists are words with a space between them. */
struct resolver {
    const char *domain, *servers, *search, *options;
    uint16_t port; /* in host order */
    uint32_t timeout, order, index, flags, service;
};

dns_config_t *config_new(uint64_t generation);
void config_add(dns_config_t *config, int list, struct resolver resolver);
void config_free(dns_config_t *config);

#endif
