/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOSTS_H
#define HOSTS_H

#include <stdbool.h>
#include <stddef.h>

#include "mDNSEmbeddedAPI.h"

enum { HOSTS_SIZE = 16 << 20, HOSTS_LINE = 1024, HOSTS_NAMES = 65536 };

/*
 * Takes the names of the file, where one that is not there is empty, and follows its
 * changes; false when it cannot do that.
 */
bool hosts_open(mDNS *m, const char *path);
void hosts_close(mDNS *m);

/*
 * One name of a file in the form of hosts(5): the first name of a line with the address,
 * each further one as another name for the first.
 */
typedef void (*hosts_name)(void *context, const domainname *name, const mDNSAddr *address,
                           const domainname *same_as);
void hosts_parse(const char *text, size_t size, hosts_name each, void *context);

#endif
