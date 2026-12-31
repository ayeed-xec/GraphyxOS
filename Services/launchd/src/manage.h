/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What control requests do to domains and services. control.c checks rights and
 * reads and writes messages; this changes the state. Errors are errno values or
 * one of the numbers below, which launchctl(1) explains with "launchctl error".
 */

#ifndef LAUNCHD_MANAGE_H
#define LAUNCHD_MANAGE_H

#include "environment.h"
#include "overrides.h"
#include "target.h"
#include "timer.h"

struct runtime;

/* pending-probe R95 */
#define MANAGE_NO_DOMAIN 112
#define MANAGE_NO_SERVICE 113
#define MANAGE_DISABLED 119
#define MANAGE_WRONG_SESSION 134

/* Someone who waits for a service. done is called once, with a snapshot of the pid. */
struct service_waiter {
    struct service_waiter *next;
    struct service_waiter **link;
    struct timer timer;
    enum service_condition {
        SERVICE_RUNS, /* its program runs, or could not be started */
        SERVICE_GONE, /* removed and reaped */
    } condition;
    void (*done)(struct service_waiter *waiter, int error, pid_t pid);
};

/* A domain that is ending is not found. */
struct domain *manage_find_domain(struct runtime *rt, const struct target *target);
struct service *manage_find_service(struct runtime *rt, const struct target *target);
/* The domain whose bootstrap port has the scope: what a short target means. */
struct domain *manage_domain_of_scope(struct runtime *rt, uint64_t scope);
void manage_target_of(const struct domain *domain, struct target *target);
struct domain *manage_parent(struct runtime *rt, const struct domain *domain);
struct overrides *manage_overrides(struct runtime *rt, const struct domain *domain);
struct environment *manage_environment(struct domain *domain);

/*
 * EALREADY when it is there. Makes user/<uid> for gui/<uid>. Takes the waiter when
 * it returns 0, and calls it when the domain takes services: the saved state of its
 * user is read first. Until then manage_load returns EAGAIN.
 */
int manage_create_domain(struct runtime *rt, const struct target *target,
                         struct service_waiter *waiter);
/* Loads a job from the bytes of its property list; *why is a static text. */
int manage_load(struct runtime *rt, struct domain *domain, const unsigned char *plist,
                size_t length, struct service **out, const char **why);
/* These take the waiter when they return 0, and then call it even within the call. */
int manage_end_domain(struct runtime *rt, struct domain *domain, struct service_waiter *waiter);
int manage_remove(struct runtime *rt, struct service *service, struct service_waiter *waiter);
int manage_start(struct runtime *rt, struct service *service, bool kill_first,
                 struct service_waiter *waiter);
int manage_stop(struct runtime *rt, struct service *service);
int manage_signal(struct runtime *rt, struct service *service, int signal);
int manage_set_enabled(struct runtime *rt, struct domain *domain, const char *label, bool enabled,
                       struct override_waiter *waiter);
/* The event that made the service start last, in words; "(not started)". */
const char *manage_because(const struct service *service);

#endif
