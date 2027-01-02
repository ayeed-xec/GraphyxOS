/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_MACH_H
#define LAUNCHD_MACH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/event.h>

#include "platform.h"

struct endpoint_domain;

/* Binds the Mach port layer to the kqueue event loop and the endpoint domain. */
int mach_init(int kq);
void mach_shutdown(void);
void mach_set_domain(void *ctx, struct endpoint_domain *domain);
void mach_set_log(void *ctx, struct log *log);
/*
 * True once after the wall clock was set or the machine woke. The first call asks the kernel to
 * say so, and is true as well: what the clock did before is not known.
 */
bool mach_clock_changed(void *ctx);
/* A send right that stands for the descriptor, to be given back by mach_port_release_send. */
int mach_descriptor_port(void *ctx, int descriptor, bootstrap_port_t *port);
/* Handles an EVFILT_MACHPORT event; returns true when it consumed the event. */
bool mach_kqueue_event(const struct kevent *ev, uint32_t *woken);

/* The platform hooks backed by Mach ports. */
int mach_port_create(void *ctx, const char *name, uint64_t guard, bootstrap_port_t *service_port,
                     bootstrap_port_t *notify_port);
int mach_domain_port_create(void *ctx, const char *name, uint64_t scope, bootstrap_port_t *port);
/* The name of launchd's send right for a domain's port, or MACH_PORT_NULL. */
uint32_t mach_domain_port_name(bootstrap_port_t port);
void mach_control_attach(void *ctx,
                         void (*handle)(void *handler, const struct control_request *request),
                         void *handler);
void mach_control_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length);
int mach_port_notify_create(void *ctx, uint64_t guard, bootstrap_port_t *notify_port);
int mach_port_arm_check_in(void *ctx, bootstrap_port_t port, bool no_senders);
int mach_port_arm_dead_name(void *ctx, bootstrap_port_t send, bootstrap_port_t notify_port);
int mach_port_copy_send(void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send);
void mach_port_release_send(void *ctx, bootstrap_port_t send);
void mach_port_release(void *ctx, bootstrap_port_t port);
void mach_port_notify_release(void *ctx, bootstrap_port_t notify_port);
int mach_port_has_messages(void *ctx, bootstrap_port_t port);
uint32_t mach_port_send_count(void *ctx, bootstrap_port_t port);
int mach_port_service_name(void *ctx, bootstrap_port_t port, char *name, size_t cap);
int mach_next_bootstrap_event(void *ctx, struct bootstrap_event *event);

#endif
