/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every call of the platform layer whose form differs between kernels. system_darwin.c is
 * the one of the product; the host tests bring their own. What is here converts and decides
 * nothing. Addresses are in network byte order, interfaces are their index.
 */

#ifndef SYSTEM_H
#define SYSTEM_H

#include <dnsinfo.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/types.h>

/* ---- time, in milliseconds ---- */

int64_t system_running(void); /* since the start of the machine, without its sleep */
int64_t system_elapsed(void); /* the same with its sleep */

/* ---- events ---- */

enum { SYSTEM_READ = 1, SYSTEM_WRITE = 2 };

struct system_event {
    void *object; /* as given to system_watch(), or NULL for a signal */
    int signal;
};

int system_events(void); /* a new queue, or -1 */
/* Changes what the queue looks for at <fd> from <before> to <after>, both 0 or more of the two. */
bool system_watch(int queue, int fd, unsigned before, unsigned after, void *object);
/* The signal comes as an event, and does nothing else any more. */
bool system_watch_signal(int queue, int signal);
/* Waits at most <ms>, or without an end when it is negative. An interruption is no event. */
size_t system_wait(int queue, struct system_event *events, size_t room, int64_t ms);

/* ---- interfaces ---- */

enum {
    SYSTEM_UP = 1, /* and running */
    SYSTEM_MULTICAST = 2,
    SYSTEM_LOOPBACK = 4,
    SYSTEM_POINT_TO_POINT = 8,
    SYSTEM_TENTATIVE = 16, /* the kernel still checks the address */
    SYSTEM_UNUSABLE = 32   /* another machine has it, or its network is gone */
};

/* One address of an interface. */
struct system_address {
    uint32_t index;
    unsigned flags;
    int family;
    uint8_t address[16], mask[16];
    uint8_t hardware[6];
    char name[16];
};

/* All of them, in the order of the kernel; the caller frees. */
bool system_addresses(struct system_address **list, size_t *count);
/* A descriptor that never waits and brings the messages of route(4), or -1. */
int system_routes(void);

/* ---- a file ---- */

/* A descriptor that has something to read when the file changes, goes or comes, or -1. */
int system_file(const char *path);
/* Takes that, and looks at the file that now has this name. */
void system_file_again(int fd, const char *path);

/* ---- packets ---- */

/* Room for what goes with one packet, aligned for a struct cmsghdr. */
enum { SYSTEM_CONTROL = 128 };

/* With each packet comes where it was sent to and on which interface. */
bool system_want_destination(int fd, int family);
bool system_destination(const struct msghdr *message, uint8_t address[16], uint32_t *index);
/* Sends this packet on an interface; <control> is zeros. */
void system_send_on(struct msghdr *message, void *control, int family, uint32_t index);
/* All that the socket sends goes out on one interface. */
bool system_bind_interface(int fd, int family, uint32_t index);

bool system_join(int fd, int family, const uint8_t group[16], uint32_t index);
bool system_leave(int fd, int family, const uint8_t group[16], uint32_t index);
bool system_multicast_on(int fd, int family, uint32_t index);

/* ---- what surrounds the program ---- */

/* The sockets that programs connect to, as launchd made them; the caller frees the list. */
bool system_listeners(int **sockets, size_t *count);

/* The file with names of this machine, and the signal that asks for the state. */
const char *system_hosts(void);
extern const int system_state_signal;

/*
 * The DNS settings of the machine: a descriptor that has something to read when they change,
 * or -1 when nobody publishes any; the settings of now, or NULL; and their end, after
 * system_settings_used() has told configd that the core took them.
 */
int system_settings(void);
dns_config_t *system_settings_read(int fd);
void system_settings_used(dns_config_t *config);
void system_settings_free(dns_config_t *config);

/* ---- the rest ---- */

/* The name that somebody gave to this machine, and what kind of machine it is. */
bool system_name(char *name, size_t room);
bool system_model(char *model, size_t room);

/* Who is at the other end of a UNIX socket, as the kernel has it. */
bool system_peer(int fd, uid_t *user);

enum system_level { SYSTEM_ERROR, SYSTEM_DEFAULT, SYSTEM_INFO, SYSTEM_DEBUG };
/* The text may hold names that people looked up, and is kept private. */
void system_log(enum system_level level, const char *text);

#endif
