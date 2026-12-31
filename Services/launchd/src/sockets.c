/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "sockets.h"

#include <errno.h>

int sockets_parse(const struct alloc *mem, struct log *log, const char *label, bool root,
                  const struct plist *value, struct socket_def **defs, size_t *count)
{
    (void)mem;
    (void)log;
    (void)label;
    (void)root;
    (void)value;
    (void)defs;
    (void)count;
    return ENOTSUP;
}

void sockets_defs_free(const struct alloc *mem, struct socket_def *defs, size_t count)
{
    (void)mem;
    (void)defs;
    (void)count;
}

int sockets_open(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
    return ENOTSUP;
}

bool sockets_ready(const struct service *svc)
{
    (void)svc;
    return true;
}

void sockets_close(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

void sockets_service_changed(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

int sockets_activate(struct runtime *rt, pid_t pid, const char *name, uint32_t *ports,
                     size_t *count)
{
    (void)rt;
    (void)pid;
    (void)name;
    (void)ports;
    (void)count;
    return ENOTSUP;
}

bool sockets_describe(const struct service *svc, size_t index, const char **name,
                      size_t *descriptors, int *error)
{
    (void)svc;
    (void)index;
    (void)name;
    (void)descriptors;
    (void)error;
    return false;
}

bool sockets_helper_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    (void)rt;
    (void)channel;
    (void)now_ms;
    return false;
}

void sockets_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

bool sockets_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms)
{
    (void)rt;
    (void)pid;
    (void)now_ms;
    return false;
}

void sockets_mounted(struct runtime *rt)
{
    (void)rt;
}

void sockets_stop(struct runtime *rt)
{
    (void)rt;
}

void sockets_free(struct runtime *rt)
{
    (void)rt;
}
