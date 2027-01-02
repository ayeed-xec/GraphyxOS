/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FAKE_PLATFORM_H
#define FAKE_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "endpoint.h"
#include "launchd.h"
#include "platform.h"

#define FAKE_MAX_FILES 512
#define FAKE_MAX_ENTRIES 560
#define FAKE_MAX_LOGS 1200
#define FAKE_MAX_KILLS 560
#define FAKE_MAX_CHILDREN 512
#define FAKE_MAX_COALITIONS 1024
#define FAKE_MAX_STRANGERS 64
#define FAKE_STATE_BYTES 4096
#define FAKE_MAX_SIGNALS 32
#define FAKE_MAX_ENV 16
#define FAKE_MAX_PORTS 2048
#define FAKE_MAX_EVENTS 256
#define FAKE_MAX_CLIENTS 4096 /* pids that are equal modulo this never run together */

enum fake_port_kind {
    FAKE_PORT_SERVICE,
    FAKE_PORT_SEND,
    FAKE_PORT_REGISTERED,
    FAKE_PORT_NOTIFY,
};

struct fake_port {
    bool used;
    enum fake_port_kind kind;
    char name[ENDPOINT_NAME_MAX];
    uint64_t guard;
    uint32_t root; /* SEND: slot index of its port object */
    uint32_t messages;
    uint32_t ext_sends;
    bool moved;
    pid_t holder_pid;
    bool destroyed;
    bool armed_destroyed;
    bool armed_no_senders;
    bool armed_dead_name;
    uint32_t notify; /* SERVICE/REGISTERED root -> NOTIFY slot index + 1 */
    uint32_t gen;
    uint32_t next_free; /* index + 1 */
};

struct fake_event {
    enum bootstrap_event_kind kind;
    bootstrap_port_t port;
    bool kernel;
};

struct fake_file {
    char path[256];
    unsigned char data[512];
    size_t size;
    int read_error;
    bool present;
};

struct fake_entry {
    char dir[128];
    char name[128];
    enum dir_entry_type type;
    uid_t uid;
    gid_t gid;
    uint32_t mode;
    uint64_t size;
};

struct fake_child {
    pid_t pid;
    int status;
    bool exited;
    bool reaped;
    bool terminated;        /* got SIGTERM */
    bool killed;            /* got SIGKILL */
    const char *setup_step; /* xpcproxy reported a failure with setup_error */
    int setup_error;
    bool set_up_due;    /* next_set_up has not given it yet */
    uint32_t dirty;     /* PROC_DIRTY_*, from track_flags of the request */
    uint64_t coalition; /* it is in this one until it is reaped */
    struct exit_reason reason;
};

/* A process that is a client, and launchd's watch on its pid. */
struct fake_client {
    pid_t pid; /* 0 when no such process runs */
    uint32_t version;
    gid_t groups[CLIENT_GROUPS_MAX];
    size_t ngroups;
    bool watched;
    uint32_t watched_version; /* the process the watch is on */
};

struct fake_kill {
    bool group;
    pid_t id;
    int sig;
};

struct fake_log {
    enum log_level level;
    char line[512];
};

struct fake_user {
    char name[64];
    uid_t uid;
    gid_t gid;
};

struct fake_group {
    char name[64];
    gid_t gid;
};

#define FAKE_MAX_HELPERS 64
#define FAKE_MAX_DESCRIPTORS 8192
#define FAKE_FIRST_DESCRIPTOR 100000 /* a real close of one is an error */

/* One run of a helper. Its channel is its index + 1. */
struct fake_helper {
    char name[32];
    uid_t uid;
    pid_t pid;
    bool open;           /* launchd's end */
    bool ended;          /* the other end is gone */
    unsigned char *sent; /* what launchd sent, all of it */
    size_t nsent;
    unsigned char *said; /* what launchd has still to receive */
    size_t nsaid;
    int descriptors[64]; /* that come with the next bytes */
    size_t ndescriptors;
    size_t takes; /* how many bytes it still takes; SIZE_MAX at first */
};

struct fake_platform {
    struct platform p;

    long alloc_calls;
    long fail_at;
    bool fail_sticky; /* every allocation from fail_at on fails */
    long live;
    long failed_allocs;
    unsigned long bad_releases;

    uint64_t now_ms;
    uint32_t wake_mask;
    uint64_t advance_on_wake_ms;

    int signals[FAKE_MAX_SIGNALS];
    size_t nsignals;
    size_t signal_pos;

    struct fake_child children[FAKE_MAX_CHILDREN];
    size_t nchildren;
    pid_t next_pid;
    pid_t last_pid;
    int spawn_error;
    /* Jobs that cannot be started now, by their second argument: EACCES, which is
     * no reason for launchd to keep others waiting behind them. */
    char spawn_refused[64][64];
    size_t nspawn_refused;
    int channel_limit;
    int channels_open;
    bool release_channels_on_wait;
    int ignored_signals[8];
    size_t nignored_signals;
    bool sigchld_ignored;
    int ignore_error_sig;
    int last_wait_ms;
    int spawn_calls;
    bool setup_fail_pending;
    int setup_error;
    const char *setup_step;
    char setup_reason[80]; /* goes with every failure */
    char last_program[256];
    int last_argc;
    char last_argv[4][256];
    int last_envc;
    char last_env[FAKE_MAX_ENV][256];
    bool last_umask_set;
    unsigned last_umask;
    bool last_nice_set;
    int last_nice;
    char last_workdir[256];
    char last_stdout[256];
    bool last_user_set;
    bool last_for_user;
    uint32_t last_bootstrap_port;
    struct limit last_limits[LIMIT_COUNT];
    bool hold_set_up; /* no job is set up until this is cleared */
    uid_t last_uid;
    bool last_client_changed_ids;
    bool client_changed_ids; /* what a client_watch finds */
    unsigned process_limit;  /* 0: the kernel does not say */
    gid_t last_gid;
    bool last_init_groups;
    bool last_new_session;
    bool last_new_pgroup;
    enum process_type last_proc_type;
    char last_bundle_path[BUNDLE_PATH_MAX];
    char last_service_name[LABEL_MAX];
    uint32_t last_client_token[8];
    bool last_groups_set;
    gid_t last_groups[CLIENT_GROUPS_MAX];
    size_t last_ngroups;
    bool last_low_priority_io;

    /* The end of processes and of the machine. */
    struct fake_coalition {
        uint64_t id; /* 0: free */
        bool closed;
        unsigned members; /* more than the children that are in it */
    } coalitions[FAKE_MAX_COALITIONS];
    uint64_t next_coalition;
    int coalition_error;
    pid_t strangers[FAKE_MAX_STRANGERS]; /* processes that are no child of launchd */
    size_t nstrangers;
    bool strangers_stay; /* no signal ends them */
    unsigned machine_ends;
    bool machine_halt;
    bool machine_quick;
    int machine_error;

    struct fake_kill kills[FAKE_MAX_KILLS];
    size_t nkills;
    /* Signals to the group of a child that was reaped: that number is nobody's any more. */
    size_t late_group_kills;
    pid_t found_ended; /* the child that ended() gave and reap gives next */

    struct fake_log logs[FAKE_MAX_LOGS];
    size_t nlogs;
    size_t dropped_logs;

    struct fake_file files[FAKE_MAX_FILES];
    size_t nfiles;
    struct fake_entry entries[FAKE_MAX_ENTRIES];
    size_t nentries;

    struct fake_user users[8];
    size_t nusers;
    struct fake_group groups[8];
    size_t ngroups;
    const char *env_base[FAKE_MAX_ENV + 1];

    /* The program for the state files; fake_state_end ends its run. */
    int state_error; /* the next start fails with it */
    int state_runs;
    bool state_running;
    bool state_ended;
    bool state_killed;
    bool state_write;
    bool state_aside;
    bool state_previous; /* the read is that of the previous copy */
    char state_name[64];
    char state_bytes[FAKE_STATE_BYTES]; /* of the write */
    struct state_result state_result;
    struct limit launchd_limit;

    struct fake_helper helpers[FAKE_MAX_HELPERS]; /* in the order of their starts */
    size_t nhelpers;
    size_t next_ready;
    int helper_error; /* the next start fails with it */
    bool descriptors[FAKE_MAX_DESCRIPTORS];
    size_t ndescriptors;                           /* open now */
    uint64_t socket_watches[FAKE_MAX_DESCRIPTORS]; /* the id, or 0 */
    bool socket_readable[FAKE_MAX_DESCRIPTORS];
    uint64_t asleep_ms;
    uint64_t realtime_ms; /* the wall clock is ahead by this */
    bool clock_was_set;
    bool mounts_watched;
    bool was_mounted;

    int initproc_spawned_calls;
    int exit_calls;
    int exit_status;

    struct fake_port few_ports[FAKE_MAX_PORTS];
    struct fake_port *ports; /* few_ports, or what fake_more_ports allocated */
    size_t ports_cap;
    size_t nports;       /* slots used at least once */
    uint32_t free_ports; /* index + 1 of the first unused slot below nports */
    long fail_port_at;   /* the port creation that fails, counted down */
    struct fake_event events[FAKE_MAX_EVENTS];
    size_t nevents;

    struct fake_client clients[FAKE_MAX_CLIENTS];
    pid_t client_ends[FAKE_MAX_CLIENTS]; /* a ring */
    size_t client_ends_head;
    size_t nclient_ends;
    size_t nwatches;
    int watch_error; /* the next watch fails with it */
};

void fake_platform_init(struct fake_platform *f);
void fake_platform_free(struct fake_platform *f);
void fake_add_file(struct fake_platform *f, const char *path, const char *text);
void fake_add_raw_file(struct fake_platform *f, const char *path, const unsigned char *data,
                       size_t size);
void fake_add_entry(struct fake_platform *f, const char *dir, const char *name,
                    enum dir_entry_type type, uid_t uid, gid_t gid, uint32_t mode, uint64_t size);
void fake_add_root_entry(struct fake_platform *f, const char *dir, const char *name,
                         enum dir_entry_type type, uint32_t mode, uint64_t size);
void fake_add_signal(struct fake_platform *f, int sig);
void fake_add_user(struct fake_platform *f, const char *name, uid_t uid, gid_t gid);
void fake_add_group(struct fake_platform *f, const char *name, gid_t gid);
void fake_exit_child(struct fake_platform *f, pid_t pid, int status);
/* The program for the state files ends; text is what a read gives. */
void fake_state_end(struct fake_platform *f, int error, const char *text);
/* The last helper with the name that was started, or NULL. */
struct fake_helper *fake_helper_of(struct fake_platform *f, const char *name);
/* The helper says something, with ndescriptors new descriptors of its own. */
void fake_helper_says(struct fake_platform *f, struct fake_helper *helper, const void *bytes,
                      size_t length, size_t ndescriptors);
/* It exits; its process is there to be reaped. */
void fake_helper_ends(struct fake_platform *f, struct fake_helper *helper, int status);
/* Something to read or accept on the descriptor, or nothing any more. */
void fake_socket_readable(struct fake_platform *f, int descriptor, bool readable);
/* The machine sleeps for that long, and wakes. */
void fake_sleep(struct fake_platform *f, uint64_t ms);
void fake_set_clock(struct fake_platform *f, uint64_t realtime_ms);
void fake_mount(struct fake_platform *f);
/* The child is xpcproxy, which reports that a step failed and exits. */
void fake_fail_child(struct fake_platform *f, pid_t pid, const char *step, int error);
/* What it has allocated, but for the one block that coalition.c keeps. */
long fake_live(const struct fake_platform *f, const struct runtime *rt);
/* Coalitions that launchd has not given back. */
size_t fake_coalition_count(const struct fake_platform *f);
struct fake_child *fake_child_of(struct fake_platform *f, pid_t pid);
pid_t fake_last_child(struct fake_platform *f);
size_t fake_log_count_with(const struct fake_platform *f, const char *needle);
size_t fake_kill_count(const struct fake_platform *f, int sig, bool group);

/* Mach port model. A token is a slot index + 1; 0 is never a valid token. */
bootstrap_port_t fake_port_find(const struct fake_platform *f, const char *name);
bootstrap_port_t fake_send_message(struct fake_platform *f, bootstrap_port_t port);
void fake_kill_process(struct fake_platform *f, pid_t pid);
bootstrap_port_t fake_hold_send(struct fake_platform *f, bootstrap_port_t port);
void fake_release_send(struct fake_platform *f, bootstrap_port_t send);
bootstrap_port_t fake_new_registered(struct fake_platform *f, const char *name);
int fake_deliver_reply(struct fake_platform *f, struct endpoint_domain *d,
                       const struct endpoint_reply *rep, pid_t pid, bool ok);
void fake_forge_notification(struct fake_platform *f, bootstrap_port_t notify,
                             enum bootstrap_event_kind kind);
void fake_push_event(struct fake_platform *f, enum bootstrap_event_kind kind, bootstrap_port_t port,
                     bool kernel);
size_t fake_live_ports(const struct fake_platform *f);
unsigned long fake_bad_releases(const struct fake_platform *f);
uint32_t fake_port_messages(const struct fake_platform *f, bootstrap_port_t port);
size_t fake_event_count(const struct fake_platform *f);
uint32_t fake_port_ext_sends(const struct fake_platform *f, bootstrap_port_t port);
bool fake_port_is_moved(const struct fake_platform *f, bootstrap_port_t port);
/* Room for count ports instead of FAKE_MAX_PORTS; before the first one is made. */
void fake_more_ports(struct fake_platform *f, size_t count);

/* A process starts, or the one with the pid calls exec, with this version. */
void fake_client_start(struct fake_platform *f, pid_t pid, uint32_t version);
void fake_client_exec(struct fake_platform *f, pid_t pid, uint32_t version);
void fake_client_exit(struct fake_platform *f, pid_t pid);

void fake_clear_events(struct fake_platform *f);
void fake_take_messages(struct fake_platform *f, bootstrap_port_t port, uint32_t count);

#endif
