/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "config.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

static void *need(void *block)
{
    if (block == NULL)
        abort();
    return block;
}

static char *copy(const char *text)
{
    return text != NULL ? need(strdup(text)) : NULL;
}

/* Calls <each> with every word, and returns how many there were. */
static int32_t words(const char *text, void (*each)(const char *, int32_t, void *), void *context)
{
    char *all = copy(text != NULL ? text : ""), *place = NULL;
    int32_t count = 0;

    for (char *word = strtok_r(all, " ", &place); word != NULL; word = strtok_r(NULL, " ", &place))
        each(word, count++, context);
    free(all);
    return count;
}

static void add_server(const char *word, int32_t which, void *context)
{
    dns_resolver_t *resolver = context;
    struct sockaddr_storage *address = need(calloc(1, sizeof(*address)));

    /* "-" is an address of a family that no name server here has. */
    address->ss_family = AF_UNIX;
    if (inet_pton(AF_INET, word, &((struct sockaddr_in *)address)->sin_addr) == 1)
        address->ss_family = AF_INET;
    else if (inet_pton(AF_INET6, word, &((struct sockaddr_in6 *)address)->sin6_addr) == 1)
        address->ss_family = AF_INET6;
    resolver->nameserver =
        need(realloc(resolver->nameserver, (size_t)(which + 1) * sizeof(*resolver->nameserver)));
    resolver->nameserver[which] = (struct sockaddr *)address;
}

static void add_search(const char *word, int32_t which, void *context)
{
    dns_resolver_t *resolver = context;

    resolver->search =
        need(realloc(resolver->search, (size_t)(which + 1) * sizeof(*resolver->search)));
    resolver->search[which] = copy(word);
}

dns_config_t *config_new(uint64_t generation)
{
    dns_config_t *config = need(calloc(1, sizeof(*config)));

    config->generation = generation;
    config->version = DNSINFO_VERSION;
    return config;
}

static dns_resolver_t **grow(dns_resolver_t **list, int32_t count)
{
    return need(realloc(list, (size_t)(count + 1) * sizeof(*list)));
}

void config_add(dns_config_t *config, int list, struct resolver from)
{
    dns_resolver_t *to = need(calloc(1, sizeof(*to)));

    to->domain = copy(from.domain);
    to->options = copy(from.options);
    to->port = from.port;
    to->timeout = from.timeout;
    to->search_order = from.order;
    to->if_index = from.index;
    to->flags = from.flags;
    to->service_identifier = from.service;
    to->n_nameserver = words(from.servers, add_server, to);
    to->n_search = words(from.search, add_search, to);
    switch (list) {
    case ANY_LIST:
        config->resolver = grow(config->resolver, config->n_resolver);
        config->resolver[config->n_resolver++] = to;
        break;
    case SCOPED_LIST:
        config->scoped_resolver = grow(config->scoped_resolver, config->n_scoped_resolver);
        config->scoped_resolver[config->n_scoped_resolver++] = to;
        break;
    default:
        config->service_specific_resolver =
            grow(config->service_specific_resolver, config->n_service_specific_resolver);
        config->service_specific_resolver[config->n_service_specific_resolver++] = to;
    }
}

static void free_list(dns_resolver_t **list, int32_t count)
{
    for (int32_t i = 0; i < count; i++) {
        for (int32_t k = 0; k < list[i]->n_nameserver; k++)
            free(list[i]->nameserver[k]);
        for (int32_t k = 0; k < list[i]->n_search; k++)
            free(list[i]->search[k]);
        free(list[i]->nameserver);
        free(list[i]->search);
        free(list[i]->domain);
        free(list[i]->options);
        free(list[i]);
    }
    free(list);
}

void config_free(dns_config_t *config)
{
    if (config == NULL)
        return;
    free_list(config->resolver, config->n_resolver);
    free_list(config->scoped_resolver, config->n_scoped_resolver);
    free_list(config->service_specific_resolver, config->n_service_specific_resolver);
    free(config);
}
