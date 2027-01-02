/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What control requests do to domains and services. control.c checks rights and
 * reads and writes messages; this changes the state. Errors are errno values or
 * one of the numbers below, which launchctl(1) explains with "launchctl error".
 */

#ifndef LAUNCHD_MANAGE_H
#define LAUNCHD_MANAGE_H

#include "endpoint.h"
#include "launchd.h"
#include "overrides.h"
#include "target.h"

/* pending-probe R95 */
#define MANAGE_NO_DOMAIN 112
#define MANAGE_NO_SERVICE 113
#define MANAGE_DISABLED 119
#define MANAGE_WRONG_SESSION 134

/*
 * Someone who waits for a service or a domain. done is called once, with the pid of
 * the program that runs, and may free it; EINPROGRESS says that it took too long.
 */
struct service_waiter {
    struct service_waiter *next;
    struct service_waiter **link;
    struct timer timer;
    enum service_condition {
        SERVICE_RUNS,  /* its program runs, or could not be started; a domain takes services */
        SERVICE_GONE,  /* removed and reaped */
        SERVICE_READY, /* what starts it is looked at, and its sockets are there or failed */
        SERVICE_ENDS,  /* a process that ran its program ended */
    } condition;
    uint64_t after; /* set by manage.c; SERVICE_RUNS: a process later than this many */
    const struct exit_record *exit; /* SERVICE_ENDS without an error: valid within done */
    void (*done)(struct service_waiter *waiter, int error, pid_t pid);
};

/* A domain that is ending is not found. */
struct domain *manage_find_domain(struct runtime *rt, const struct target *target);
struct service *manage_find_service(struct runtime *rt, const struct target *target);
/*
 * The same, and in a domain that is ending too. Its jobs may still run, one without
 * ExitTimeOut for as long as it likes, so print and kill have to reach them.
 */
struct service *manage_find_leaving(struct runtime *rt, const struct target *target);
/* The domain whose bootstrap port has the scope, one that is ending too. */
struct domain *manage_domain_of_scope(struct runtime *rt, uint64_t scope);
void manage_target_of(const struct domain *domain, struct target *target);
struct domain *manage_parent(struct runtime *rt, const struct domain *domain);
struct overrides *manage_overrides(struct runtime *rt, const struct domain *domain);
/* NULL: that of a process has none of its own. */
struct environment *manage_environment(struct domain *domain);

/*
 * EALREADY when it is there. Makes user/<uid> for gui/<uid>. Takes the waiter when
 * it returns 0, and calls it when the domain takes services: the saved state of its
 * user is read first. Until then manage_load returns EAGAIN.
 */
int manage_create_domain(struct runtime *rt, const struct target *target,
                         struct service_waiter *waiter);
/*
 * Loads a job from the bytes of its property list; *why is a static text. force: it
 * may start although it is disabled, until it is loaded again.
 */
int manage_load(struct runtime *rt, struct domain *domain, const unsigned char *plist,
                size_t length, bool force, struct service **out, const char **why);
/*
 * A loaded job is ready when no change of its paths can be missed any more and its sockets
 * can be connected to. manage_wait_ready is for one that is not: it takes the waiter, and calls
 * it with 0, or with EINPROGRESS after a while.
 */
bool manage_ready(const struct service *svc);
void manage_wait_ready(struct runtime *rt, struct service *svc, struct service_waiter *waiter);
/*
 * Takes the waiter until the next process of the service ends, for as long as that takes:
 * the one that runs, or else one that is still to come.
 */
void manage_wait_exit(struct runtime *rt, struct service *svc, struct service_waiter *waiter);
/* Another part of it is. */
void manage_service_ready(struct runtime *rt, struct service *svc);
/* These take the waiter when they return 0, and then call it even within the call. */
int manage_end_domain(struct runtime *rt, struct domain *domain, struct service_waiter *waiter);
int manage_remove(struct runtime *rt, struct service *service, struct service_waiter *waiter);
int manage_start(struct runtime *rt, struct service *service, bool kill_first,
                 struct service_waiter *waiter);
int manage_stop(struct runtime *rt, struct service *service);
int manage_signal(struct runtime *rt, struct service *service, int signal);
int manage_set_enabled(struct runtime *rt, struct domain *domain, const char *label, bool enabled,
                       struct override_waiter *waiter);
/*
 * The resource limits that a job gets when its property list says nothing; -1 is no
 * limit. launchd keeps its own: one that is too low would stop process 1.
 */
int manage_limit_get(struct runtime *rt, enum rlimit_key key, struct limit *limit);
/* Both values. EINVAL when soft is above hard. */
int manage_limit_set(struct runtime *rt, enum rlimit_key key, const struct limit *limit);
/* The event that made the service start last, in words; "(not started)". */
const char *manage_because(const struct service *service);

/* ---- for runtime.c, process.c and store.c ---- */

/* The domain whose bootstrap port the request came on, when the caller may use it. */
struct domain *manage_domain_of_request(struct runtime *rt, const struct endpoint_request *req);
/* The callbacks of endpoint.h that are about user and gui domains. */
void manage_set_callbacks(struct endpoint_clients *clients);
/* Fills in what is not set. */
void manage_job_limits(const struct runtime *rt, struct limit limits[LIMIT_COUNT], bool for_user);
void manage_apply_override(struct runtime *rt, struct service *service);
void manage_saved_set_loaded(struct runtime *rt, struct saved_set *set);
/* After each event of a service: with its error, and pid and starts from before it. */
void manage_service_changed(struct runtime *rt, struct service *service, enum event event,
                            int error, pid_t pid, uint64_t starts);
/* Its process ended and the record of that is kept: before the service can be freed. */
void manage_service_ended(struct runtime *rt, struct service *service);
/* launchd's own end: who waits for the service hears ECANCELED. */
void manage_cancel_waiters(struct runtime *rt, struct service *service);
/* The service is about to be freed. */
void manage_service_gone(struct runtime *rt, struct service *service);
/* The last service of a domain that ends is gone: frees the domain. */
void manage_domain_empty(struct runtime *rt, struct domain *domain);
void manage_waiter_timeout(struct runtime *rt, struct timer *timer);
/* Frees all user and gui domains; who waits hears ECANCELED. */
void manage_free(struct runtime *rt);

#endif
