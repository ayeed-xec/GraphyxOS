/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What launchd and configd are to mDNSResponder, from the test: MDNS_LISTENER is the number
 * of the socket for programs, MDNS_HOSTS the file with names, and MDNS_SETTINGS a file with
 * the DNS settings. Its first line is a number that changes with each change, and each
 * further one is a resolver: domain, servers, port, timeout and search domains, where "-"
 * is none and a comma stands between several.
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "machine.h"

const int system_state_signal = SIGHUP;

bool system_listeners(int **sockets, size_t *count)
{
    const char *number = getenv("MDNS_LISTENER");

    machine_loopback();
    *sockets = malloc(sizeof(**sockets));
    if (number == NULL || *sockets == NULL)
        return false;
    (*sockets)[0] = atoi(number);
    *count = 1;
    return true;
}

const char *system_hosts(void)
{
    return getenv("MDNS_HOSTS");
}

int system_settings(void)
{
    return system_file(getenv("MDNS_SETTINGS"));
}

static const char *words(char *list)
{
    if (strcmp(list, "-") == 0)
        return NULL;
    for (char *c = list; *c != 0; c++)
        if (*c == ',')
            *c = ' ';
    return list;
}

dns_config_t *system_settings_read(int fd)
{
    FILE *file = fopen(getenv("MDNS_SETTINGS"), "r");
    char domain[256], servers[256], search[256];
    unsigned long long generation;
    unsigned port, timeout;
    dns_config_t *config;

    system_file_again(fd, NULL);
    if (file == NULL)
        return NULL;
    if (fscanf(file, "%llu", &generation) != 1) {
        fclose(file);
        return NULL;
    }
    config = config_new(generation);
    while (fscanf(file, "%255s %255s %u %u %255s", domain, servers, &port, &timeout, search) == 5)
        config_add(config, ANY_LIST,
                   (struct resolver){.domain = words(domain),
                                     .servers = words(servers),
                                     .port = (uint16_t)port,
                                     .timeout = timeout,
                                     .search = words(search),
                                     .flags = BOTH});
    fclose(file);
    return config;
}

void system_settings_used(dns_config_t *config)
{
    (void)config;
    system_log(SYSTEM_DEFAULT, "the settings are in use");
}

void system_settings_free(dns_config_t *config)
{
    config_free(config);
}
