/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The control requests of launchctl (Docs/spec/launchd.md, "The control
 * protocol", ADR-412). Runs on the event loop and never waits: a request that
 * cannot be answered yet keeps its reply right in a waiter.
 */

#ifndef LAUNCHD_CONTROL_H
#define LAUNCHD_CONTROL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct runtime;

/* What the message's header has in msgh_id: that of libxpc's messages. */
#define CONTROL_MESSAGE_ID 0x58504331

/* A send-once right that the Mach layer holds for one request. */
typedef uint64_t control_reply_t;

struct control_request {
    const unsigned char *bytes; /* the payload with its wire header; borrowed */
    size_t length;
    uint32_t token[8]; /* the audit token */
    uid_t euid;        /* from it */
    pid_t pid;
    uint64_t scope;        /* of the domain whose bootstrap port it came on; 0: the system */
    control_reply_t reply; /* control.c sends exactly one reply with it, or drops it */
};

struct control;

struct control *control_create(struct runtime *rt);
/* Drops every reply that still waits. */
void control_destroy(struct control *control);
void control_handle(struct control *control, const struct control_request *request);

#endif
