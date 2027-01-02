/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The only interface between launchd's core and the system beneath it. The
 * core never calls a system call, library routine or Mach trap directly; the
 * real implementation is posix.c (and mach.c from L2), and the host suite
 * substitutes its own fake platform. See Docs/spec/launchd.md, "Platform
 * interface".
 */

#ifndef LAUNCHD_PLATFORM_H
#define LAUNCHD_PLATFORM_H

#include "launchd.h"

enum wake {
    WAKE_SIGNAL = 1u << 0,
    WAKE_CHILD = 1u << 1,
    WAKE_TIMER = 1u << 2,
    WAKE_SOCKET = 1u << 3,
    WAKE_MESSAGE = 1u << 4,
    WAKE_CLIENT = 1u << 5, /* a watched client ended */
    WAKE_HELPER = 1u << 6, /* next_helper_ready has something */
    WAKE_DEMAND = 1u << 7, /* next_socket_ready, clock_changed or mounted has */
};

/* A bootstrap port handle. 0 is none. The backend owns the real right. */
typedef uint64_t bootstrap_port_t;

enum bootstrap_event_kind {
    BOOTSTRAP_EVENT_MESSAGE = 1, /* a message is queued on a service port */
    BOOTSTRAP_EVENT_DESTROYED,   /* port-destroyed: receive right returned */
    BOOTSTRAP_EVENT_NO_SENDERS,  /* the last external send right closed */
    BOOTSTRAP_EVENT_DEAD_NAME,   /* a registered send right became dead */
};

struct bootstrap_event {
    enum bootstrap_event_kind kind;
    bootstrap_port_t port; /* service port token */
    bool kernel;           /* sender is the kernel (all-zero audit token) */
};

enum dir_entry_type {
    ENTRY_FILE,
    ENTRY_LINK,
    ENTRY_DIR,
    ENTRY_OTHER,
};

struct dir_entry {
    const char *name;
    enum dir_entry_type type;
    uid_t uid;
    gid_t gid;
    uint32_t mode;
    uint64_t size;
};

struct endpoint_domain;
struct control_request;
struct exit_reason;

/* One run of the program that reads or writes a file with enabled and disabled labels. */
struct state_request {
    const char *name;
    bool write;
    bool set_aside;             /* keep the old file under another name */
    bool previous;              /* of a read: the copy before the last write, not the file */
    const unsigned char *bytes; /* of a write; borrowed */
    size_t length;
};

struct state_result {
    int error;            /* 0, or an errno value */
    unsigned char *bytes; /* of a read; allocated with alloc, for the caller to free */
    size_t length;
};

/* Why xpcproxy could not start a job. */
struct spawn_failure {
    const char *step; /* a static name */
    int error;
    char reason[80]; /* empty when there is none */
};

struct platform {
    void *ctx;

    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t size);
    void (*free)(void *ctx, void *ptr);

    /* Stands still while the machine sleeps: for every deadline. */
    uint64_t (*clock_monotonic_ms)(void *ctx);
    /* Goes on in sleep. NULL: the machine never sleeps. */
    uint64_t (*clock_continuous_ms)(void *ctx);
    uint64_t (*clock_realtime_ms)(void *ctx);

    /* Writes one already-formed line (no trailing newline). */
    void (*console_write)(void *ctx, const char *line, size_t length);
    void (*log_write)(void *ctx, enum log_level level, const char *line, size_t length);

    /*
     * Reads a regular file into *bytes (allocated with alloc, freed by the
     * caller). Fails with EFBIG when size > cap, ELOOP when the path is a
     * symbolic link that leaves the directory the caller opened, EPERM when
     * the file fails the owner/mode check the caller asked for.
     */
    int (*plist_read)(void *ctx, const char *path, size_t cap, unsigned char **bytes,
                      size_t *length);

    /*
     * Calls callback for every entry in path. The callback returns 0 to keep
     * going, or non-zero to stop; that value is returned. The entry is only
     * valid during the callback.
     */
    int (*jobs_read_dir)(void *ctx, int (*callback)(void *cb_ctx, const struct dir_entry *entry),
                         void *cb_ctx, const char *path);

    int (*user_lookup)(void *ctx, const char *name, uid_t *uid, gid_t *gid);
    int (*group_lookup)(void *ctx, const char *name, gid_t *gid);

    /*
     * Non-blocking: returns when at least one event is ready or timeout_ms
     * elapsed; sets *events to the WAKE_* bits (may be 0 on timeout).
     */
    void (*wait_events)(void *ctx, uint32_t events, int timeout_ms, uint32_t *woken);
    /* Returns the next pending signal number, or 0 when none is pending. */
    int (*next_signal)(void *ctx);
    /*
     * Ignores sig so the process survives it; returns 0 or an errno value.
     * SIGCHLD is never passed: it stays SIG_DFL so xnu does not set
     * P_NOCLDWAIT and waitpid keeps reporting child exits.
     */
    int (*ignore_signal)(void *ctx, int sig);

    /* Returns 0 on success and sets *pid; otherwise an errno value. */
    int (*spawn_job)(void *ctx, const struct spawn_request *req, pid_t *pid);

    /*
     * Called for every reaped pid before the exit is delivered. Returns 1
     * and fills in *failure when xpcproxy reported a setup failure before exec;
     * 0 when the job itself ran (or the pid is unknown). Closes the job's setup
     * channel either way.
     */
    int (*spawn_failure)(void *ctx, pid_t pid, struct spawn_failure *failure);
    /*
     * Gives a job whose program runs now (1), once for each start, or none (0). A
     * job that ends first may never come. NULL: a job counts as set up at once.
     */
    int (*next_set_up)(void *ctx, pid_t *pid);
    int (*kill_pid)(void *ctx, pid_t pid, int signal);
    int (*kill_group)(void *ctx, pid_t pgid, int signal);
    /*
     * A child that has ended and is not reaped (1, its pid set), or none (0). Until reap, which
     * gives this child next, the pid and the group of that number are still its own, so this
     * is when what is left of its group is ended. NULL: nothing is known before reap.
     */
    int (*ended)(void *ctx, pid_t *pid);
    /* WNOHANG: 1 when a child was reaped (its pid and wait status set), 0 none, -1 error. */
    int (*reap)(void *ctx, pid_t *pid, int *status);
    int (*set_pgid)(void *ctx, pid_t pid, pid_t pgid);

    int (*sysctl_initproc_spawned)(void *ctx);

    /*
     * Reads one file of launchd_state in launchd itself, which may block: for the start
     * alone. EPERM and EFBIG: it is not one to believe (state_file.h). *bytes is from
     * alloc.
     */
    int (*state_read)(void *ctx, const char *name, size_t cap, unsigned char **bytes,
                      size_t *length);
    /*
     * Starts the program for one file; one at a time. next_state_result gives its
     * result (1) when it has been reaped, or none (0). state_cancel kills it: a
     * result still comes, once the kernel lets the process go. reap does not report it.
     */
    int (*state_start)(void *ctx, const struct state_request *request);
    int (*next_state_result)(void *ctx, struct state_result *result);
    void (*state_cancel)(void *ctx);

    /*
     * Helpers: programs of launchd that do for it what can wait for a disk or a network.
     * helper_start runs one of /usr/libexec as root, with the uid as its argument, which
     * it takes on itself, and a socket as its descriptor 3; launchd's end is the channel.
     * reap reports its end like that of every child. Nothing here waits.
     */
    int (*helper_start)(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid);
    /*
     * 0 and how many bytes were taken, which may be none: then next_helper_ready gives
     * the channel when it takes more. EPIPE when the helper is gone.
     */
    int (*helper_send)(void *ctx, int channel, const void *bytes, size_t length, size_t *sent);
    /*
     * 0 with the bytes that are there and the descriptors that came with them, up to *count
     * of them, which are the caller's to close; EAGAIN when there is nothing, EPIPE
     * at the end. EPROTO when more descriptors came than *count, which were closed; the ones
     * in the list are still the caller's.
     */
    int (*helper_receive)(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                          int *descriptors, size_t *count);
    void (*helper_close)(void *ctx, int channel);
    /* A channel that has something to read, its end included, or takes bytes again (1), or
     * none (0). The same one comes again as long as that is so. */
    int (*next_helper_ready)(void *ctx, int *channel);

    /*
     * Sockets. socket_watch asks for one report by next_socket_ready, with the id, as soon as
     * there is something to read or accept; socket_unwatch takes that back. socket_port
     * makes a send right that stands for the descriptor, for bootstrap_port_release_send.
     */
    int (*socket_watch)(void *ctx, int descriptor, uint64_t id);
    void (*socket_unwatch)(void *ctx, int descriptor);
    int (*next_socket_ready)(void *ctx, uint64_t *id);
    int (*socket_port)(void *ctx, int descriptor, bootstrap_port_t *port);
    void (*descriptor_close)(void *ctx, int descriptor);

    /* True once after the wall clock was set or the machine woke up. */
    bool (*clock_changed)(void *ctx);
    /* Whether anybody wants to know of mounts; and true once after there were some. */
    void (*mounts_watch)(void *ctx, bool on);
    bool (*mounted)(void *ctx);

    /*
     * One of launchd's resource limits as they were at its start, which its jobs inherit; -1 is
     * no limit.
     * 0 or an errno value.
     */
    int (*limit_get)(void *ctx, enum rlimit_key key, struct limit *limit);
    void (*exit)(void *ctx, int status);

    /*
     * Default environment entries ("NAME=value") the jobs inherit. The first
     * entry with a name is the base; a job's EnvironmentVariables replaces an
     * entry of the same name.
     */
    const char *const *(*environ)(void *ctx);

    /*
     * L2a bootstrap service ports. mach.c implements these on Mach;
     * fake_platform.c models rights, messages and notifications for the host
     * suite. A service port keeps launchd's send right and has one dedicated
     * notification port created with it.
     */
    int (*bootstrap_port_create)(void *ctx, const char *name, uint64_t guard,
                                 bootstrap_port_t *service_port, bootstrap_port_t *notify_port);
    /*
     * The bootstrap port of another domain than the system's; its scope comes back
     * with every request on it. bootstrap_port_release ends it.
     */
    int (*domain_port_create)(void *ctx, const char *name, uint64_t scope, bootstrap_port_t *port);
    /* A notification-only port for a registered name's dead-name request. */
    int (*bootstrap_port_notify_create)(void *ctx, uint64_t guard, bootstrap_port_t *notify_port);
    /*
     * Arms MACH_NOTIFY_PORT_DESTROYED and, when no_senders is set,
     * MACH_NOTIFY_NO_SENDERS on the receive right before it moves. On error
     * nothing is left armed.
     */
    int (*bootstrap_port_arm_check_in)(void *ctx, bootstrap_port_t port, bool no_senders);
    /* Arms MACH_NOTIFY_DEAD_NAME on a send right, delivered to notify_port. */
    int (*bootstrap_port_arm_dead_name)(void *ctx, bootstrap_port_t send,
                                        bootstrap_port_t notify_port);
    /* Copies a send right for a look-up reply; release_send drops one. */
    int (*bootstrap_port_copy_send)(void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send);
    void (*bootstrap_port_release_send)(void *ctx, bootstrap_port_t send);
    /*
     * Releases the endpoint's port: for a service port its receive right,
     * inserted send right and notification port; for a registered name its
     * send right.
     */
    void (*bootstrap_port_release)(void *ctx, bootstrap_port_t port);
    void (*bootstrap_port_notify_release)(void *ctx, bootstrap_port_t notify_port);
    int (*bootstrap_port_has_messages)(void *ctx, bootstrap_port_t port);
    /* External send rights held by clients (not launchd's own). */
    uint32_t (*bootstrap_port_send_count)(void *ctx, bootstrap_port_t port);
    /* Reads the service name a notification port/right carries. */
    int (*bootstrap_port_service_name)(void *ctx, bootstrap_port_t port, char *name, size_t cap);
    /* Pops at most one drained Mach event; 1 for an event, 0 when none. */
    int (*next_bootstrap_event)(void *ctx, struct bootstrap_event *event);
    /* Binds the domain that owns the service ports; NULL on shutdown. */
    void (*bootstrap_attach)(void *ctx, struct endpoint_domain *domain);
    /*
     * Watches a client that is no child of launchd until it exits or calls
     * exec, and fills in groups, ngroups and changed_ids. Returns ESRCH, and watches
     * nothing, unless the process with client->pid has client->pid_version
     * after the watch was set. next_client_end gives the pid of one watched
     * client that ended (1), or none (0); its watch is gone with it.
     */
    int (*client_watch)(void *ctx, struct client *client);
    void (*client_unwatch)(void *ctx, pid_t pid);
    int (*next_client_end)(void *ctx, pid_t *pid);
    /* How many processes the kernel lets one user have; 0 when it does not say. */
    unsigned (*user_process_limit)(void *ctx);
    /*
     * Answers a control request, once, without waiting; the reply right is gone after
     * it, whatever comes back. NULL bytes: there is no answer. The bytes are copied. 0, or
     * an error when the answer is not on its way: no memory, or the send failed.
     */
    int (*control_reply)(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length);
    /* Who gets the control requests from now on; NULL: nobody, they are dropped. */
    void (*control_attach)(void *ctx,
                           void (*handle)(void *handler, const struct control_request *request),
                           void *handler);
    /*
     * L5. Any of these may be NULL: the machine does not have it.
     *
     * proc_terminate(3): SIGKILL for a process that is tracked and clean, else SIGTERM. The
     * kernel looks and sends in one step, so a job that becomes busy in between is not killed.
     */
    int (*process_end)(void *ctx, pid_t pid, int *sig);
    /* PROC_DIRTY_* of a process that is not reaped yet. */
    int (*process_dirty)(void *ctx, pid_t pid, uint32_t *flags);
    /* What the kernel knew of the end of the child that reap gave last. */
    int (*exit_reason)(void *ctx, pid_t pid, struct exit_reason *reason);
    /*
     * Every process but the kernel's, launchd itself and those that have ended and wait for
     * their parent, up to cap; *count can be more than that. ENOTSUP when the kernel does not say.
     */
    int (*process_list)(void *ctx, pid_t *pids, size_t cap, size_t *count);
    /* For the log; always ended with NUL when it is 0. */
    int (*process_name)(void *ctx, pid_t pid, char *name, size_t size);
    int (*coalition_create)(void *ctx, uint64_t *id);
    /* No process can be started in it any more. EALREADY when that was so. */
    int (*coalition_close)(void *ctx, uint64_t id);
    /* EBUSY while a process is in it. */
    int (*coalition_reap)(void *ctx, uint64_t id);
    /*
     * reboot(2). Does not return when it works. With `quick` the kernel does not write or
     * unmount: only for disks that hang.
     */
    int (*machine_end)(void *ctx, bool halt, bool quick);
    /* Gives the Mach layer launchd's rate-limited log; may be NULL. */
    void (*bootstrap_set_log)(void *ctx, struct log *log);
};

static inline struct alloc platform_alloc(const struct platform *p)
{
    struct alloc mem = {p->ctx, p->alloc, p->realloc, p->free};

    return mem;
}

#endif
