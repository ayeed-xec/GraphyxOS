/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What control.c calls, small enough to check by reading: manage.c, access.c,
 * target.c, overrides.c, environment.c and activity.c as their headers and the tables of
 * Docs/spec/launchd.md have them. One world exists at a time.
 */

#ifndef FAKES_H
#define FAKES_H

#include "activity.h"
#include "control.h"
#include "events.h"
#include "fake_platform.h"
#include "manage.h"

#define WORLD_REPLIES 32768
#define WORLD_WAITERS 512
#define WORLD_NEXTS 8192

enum when {
    WAIT_NOW,   /* done is called within the call that takes the waiter */
    WAIT_LATER, /* by world_answer */
};

struct world {
    struct fake_platform f;
    struct runtime rt;
    struct control *control;

    struct domain system;
    struct domain user;   /* user/501, scope 1 */
    struct domain gui;    /* gui/501, scope 2 */
    struct domain other;  /* user/502, scope 3 */
    struct domain client; /* pid/77, scope 4 */
    struct environment environments[4];
    struct overrides *sets[3]; /* system, 501, 502 */
    uint64_t next_id;

    /* What the calls of manage.h do. */
    int error;       /* if not 0, they refuse with it */
    const char *why; /* of manage_load */
    enum when when;
    int wait_error;
    bool unready; /* what is loaded has to wait for its paths and sockets */
    pid_t wait_pid;
    char call[600]; /* the last change asked for */
    unsigned changes;
    unsigned lookups;

    struct service_waiter *services[WORLD_WAITERS];
    size_t nservices;
    struct override_waiter *overrides[WORLD_WAITERS];
    size_t noverrides;

    /* Who asks, and activity.c: it knows one activity, "due". */
    pid_t pid;
    uint32_t pid_version;
    struct activity_criteria criteria;
    enum activity_state activity;
    struct activity_waiter *nexts[WORLD_NEXTS];
    size_t nnexts;

    /* events.c: what the last request gave it, and who waits. */
    uint64_t event_token;
    uint64_t event_limit;
    uint64_t event_seen; /* `after` or `handled` of the last request, 0 for none */
    bool no_session;     /* the subscription that is told has no audit session */
    unsigned char plain[4200];
    size_t plain_length; /* 0: none came */
    bool events_wait;    /* the next events-next or events-take is not answered at once */
    bool events_unsent;  /* what done() said of the last answer */
    struct events_publisher_waiter *publisher;
    struct events_subscriber_waiter *subscriber;

    struct limit limits[LIMIT_COUNT];
    int limit_error;
    int shutdown_error;
    unsigned shutdowns;
    enum shutdown_mode shutdown_mode;

    /* Replies, by their right. Every right is used once. */
    control_reply_t next_right;
    unsigned char answered[WORLD_REPLIES];
    size_t nanswered;
    size_t ndropped;      /* those without bytes */
    int reply_error;      /* the next answer with bytes does not arrive, and this is why */
    size_t nlost;         /* those that did not */
    unsigned char *bytes; /* the last one's, or NULL */
    size_t length;
};

void world_begin(struct world *w);
/* Also checks that nothing is left and that every right was used once. */
void world_end(struct world *w);
struct service *world_service(struct world *w, struct domain *domain, const char *label);
void world_name(struct world *w, struct service *service, const char *name);
/* Sends the bytes; returns the reply right. */
control_reply_t world_send(struct world *w, const unsigned char *bytes, size_t length, uid_t euid,
                           uint64_t scope);
/* Calls every waiter there is. */
void world_answer(struct world *w, int error, pid_t pid);
void overrides_fill(struct overrides *set, const char *label, bool enabled);
/* What overrides_problem says from now on. */
void overrides_break(struct overrides *set, const char *problem, int error);

/* Answers the events-next or the events-take that waits; events_unsent says how it went. */
void world_tell(struct world *w, int error);
void world_hand(struct world *w, int error);

#endif
