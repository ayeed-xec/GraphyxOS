/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Sockets key (Docs/spec/launchd.md, "Sockets"). A program makes them, launchd keeps
 * them as long as the job is loaded, and the job asks for them by name.
 */

#ifndef LAUNCHD_SOCKETS_H
#define LAUNCHD_SOCKETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "launchd.h"

#define SOCKET_NAME_MAX 128u /* with its NUL; the name is an argument of a MIG routine */
#define JOB_SOCKETS_MAX 64u
#define USER_SOCKETS_MAX 256u
#define SOCKETS_MAX 4096u

enum socket_family {
    SOCKET_ANY, /* one for each family that the machine has */
    SOCKET_IPV4,
    SOCKET_IPV6,
    SOCKET_IPV4V6,
    SOCKET_UNIX,
};

enum socket_type {
    SOCKET_STREAM = 1,
    SOCKET_DATAGRAM = 2,
    SOCKET_SEQPACKET = 3,
};

/* One dictionary of the key; a name with an array has several in a row. */
struct socket_def {
    char *name;
    enum socket_type type;
    enum socket_family family;
    int protocol;  /* 0, IPPROTO_TCP or IPPROTO_UDP */
    bool connects; /* SockPassive is false */
    char *node;    /* NULL: every address */
    char *service; /* a number or a name; NULL: a port that the kernel picks */
    char *path;    /* SOCKET_UNIX */
    bool mode_set;
    uint32_t mode;
    bool owner_set;
    uid_t owner;
    bool group_set;
    gid_t group;
};

/*
 * The value of the key. A dictionary that is wrong is logged and left out. root: the owner and
 * the group may be set. 0, or ENOMEM; *defs is for sockets_defs_free.
 */
int sockets_parse(const struct alloc *mem, struct log *log, const char *label, bool root,
                  const struct plist *value, struct socket_def **defs, size_t *count);
void sockets_defs_free(const struct alloc *mem, struct socket_def *defs, size_t count);

/* The sockets of one loaded service. */
struct service_sockets;

/*
 * Asks for the sockets of a service that was just loaded; svc->sockets is set. 0, or
 * ENOMEM. Until sockets_ready its first start waits. The runtime is told with
 * runtime_sockets_ready, never within the call.
 */
int sockets_open(struct runtime *rt, struct service *svc);
/* Whether the first attempt is over. True for a service without sockets. */
bool sockets_ready(const struct service *svc);
/* Closes them and removes their paths; the service goes. Allowed without any. */
void sockets_close(struct runtime *rt, struct service *svc);
/*
 * The service has a process now, or has none any more: without one its sockets are
 * watched with its id, and the runtime makes EV_SOCKET of what is ready. A new process may ask for
 * each name again.
 */
void sockets_service_changed(struct runtime *rt, struct service *svc);
/*
 * launch_activate_socket of the process: 0 and up to JOB_SOCKETS_MAX ports, which are the
 * caller's to give away, or ESRCH, ENOENT, EALREADY, ENOMEM.
 */
int sockets_activate(struct runtime *rt, pid_t pid, const char *name, uint64_t *ports,
                     size_t *count);
/* For print: the names and how many descriptors each has. False at the end. */
bool sockets_describe(const struct service *svc, size_t index, const char **name,
                      size_t *descriptors, int *error);

/* ---- for runtime.c ---- */

/* The channel is ready; false when it is not one of launchd_sockets. */
bool sockets_helper_ready(struct runtime *rt, int channel, uint64_t now_ms);
/* TIMER_SOCKETS: the program took too long, or it is time to try what failed again. */
void sockets_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
bool sockets_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms);
/* A file system was mounted: what failed is tried again. */
void sockets_mounted(struct runtime *rt);
void sockets_stop(struct runtime *rt);
void sockets_free(struct runtime *rt);

#endif
