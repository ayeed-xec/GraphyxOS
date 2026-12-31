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
#define FAKE_MAX_SIGNALS 32
#define FAKE_MAX_ENV 16
#define FAKE_MAX_PORTS 2048
#define FAKE_MAX_EVENTS 256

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
    int spawn_error;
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
    uid_t last_uid;
    gid_t last_gid;
    bool last_init_groups;
    bool last_new_session;
    bool last_new_pgroup;
    enum process_type last_proc_type;

    struct fake_kill kills[FAKE_MAX_KILLS];
    size_t nkills;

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

    int initproc_spawned_calls;
    int exit_calls;
    int exit_status;

    struct fake_port ports[FAKE_MAX_PORTS];
    struct fake_event events[FAKE_MAX_EVENTS];
    size_t nevents;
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
void fake_clear_events(struct fake_platform *f);
void fake_take_messages(struct fake_platform *f, bootstrap_port_t port, uint32_t count);

#endif
