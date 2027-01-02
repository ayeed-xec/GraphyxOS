/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef SETTINGS_H
#define SETTINGS_H

#include <dnsinfo.h>

#include "mDNSEmbeddedAPI.h"

/*
 * Makes these the DNS settings, or none when they are NULL, and returns those that are no
 * longer in use, for the caller to free: the ones before, or the new ones themselves when
 * their generation says that nothing changed. When this returns the core uses them.
 */
dns_config_t *settings_take(mDNS *m, dns_config_t *config);
/* The settings in use, for the caller to free, once the core has ended. */
dns_config_t *settings_close(void);

#endif
