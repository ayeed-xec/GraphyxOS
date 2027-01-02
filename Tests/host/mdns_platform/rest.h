/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the core needs and the platform layer does not have yet: the DNS settings and
 * /etc/hosts. The servers are those of the test.
 */

#ifndef REST_H
#define REST_H

#include <stddef.h>
#include <stdint.h>

#include "mDNSEmbeddedAPI.h"

struct server {
    mDNSAddr address;
    uint16_t port;
    uint32_t interface; /* or 0 */
};

extern struct server rest_servers[4];
extern size_t rest_server_count;

#endif
