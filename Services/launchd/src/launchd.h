/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Data model shared by launchd's core files (Docs/spec/launchd.md,
 * "Architecture" and "Service state machine"). Nothing here names a real
 * service; the tables in domain.c and the plists on disk carry that.
 */

#ifndef LAUNCHD_H
#define LAUNCHD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define LD_LABEL_MAX 256
#define LD_MAX_ARGV 256
#define LD_MAX_ENV 256
#define LD_MAX_STRING 65536
#define LD_MAX_PLIST_BYTES (1024u * 1024u)
#define LD_MAX_PLIST_DEPTH 64
#define LD_MAX_PLIST_NODES 8192
#define LD_MAX_PLIST_COUNT 4096
#define LD_MAX_WRITE_BYTES (4u * 1024u * 1024u)
#define LD_MAX_PLIST_FILES 512
#define LD_DEFAULT_PATH "/usr/bin:/bin:/usr/sbin:/sbin"
#define LD_DEFAULT_THROTTLE_MS 10000u
#define LD_DEFAULT_EXIT_TIMEOUT_MS 20000u
#define LD_MAX_SECONDS (100ull * 365 * 24 * 60 * 60)

enum ld_log_level {
    LD_LOG_INFO,
    LD_LOG_NOTE,
    LD_LOG_ERROR,
};

enum ld_state {
    LD_STATE_LOADED,
    LD_STATE_WAITING,
    LD_STATE_SPAWNING,
    LD_STATE_RUNNING,
    LD_STATE_EXITING,
    LD_STATE_THROTTLED,
    LD_STATE_DISABLED,
    LD_STATE_REMOVED,
};

enum ld_event {
    LD_EV_LOAD,
    LD_EV_START,
    LD_EV_SPAWN_OK,
    LD_EV_SPAWN_FAIL,
    LD_EV_EXIT,
    LD_EV_STOP,
    LD_EV_SIGTERM_TIMEOUT,
    LD_EV_THROTTLE_EXPIRED,
    LD_EV_CHECK_IN,
    LD_EV_MESSAGE,
    LD_EV_SOCKET,
    LD_EV_TIMER,
    LD_EV_PATH,
    LD_EV_KEEPALIVE,
    LD_EV_ENABLE,
    LD_EV_DISABLE,
    LD_EV_REMOVE,
    LD_EV_SHUTDOWN,
    LD_EV_UNKNOWN,
    LD_EV_COUNT
};

enum ld_rlimit_key {
    LD_RLIMIT_CORE,
    LD_RLIMIT_CPU,
    LD_RLIMIT_DATA,
    LD_RLIMIT_FSIZE,
    LD_RLIMIT_MEMLOCK,
    LD_RLIMIT_NOFILE,
    LD_RLIMIT_NPROC,
    LD_RLIMIT_RSS,
    LD_RLIMIT_STACK,
    LD_RLIMIT_COUNT,
};

struct ld_limit {
    bool have_soft;
    int64_t soft;
    bool have_hard;
    int64_t hard;
};

enum ld_process_type {
    LD_PROC_STANDARD,
    LD_PROC_BACKGROUND,
    LD_PROC_ADAPTIVE,
    LD_PROC_INTERACTIVE,
};

/* Allocation hooks; every allocation of the core goes through these. */
struct ld_alloc {
    void *ctx;
    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t size);
    void (*free)(void *ctx, void *ptr);
};

/* ---- property lists (plist.c) ---- */

enum ld_plist_type {
    LD_PLIST_DICT,
    LD_PLIST_ARRAY,
    LD_PLIST_STRING,
    LD_PLIST_INTEGER,
    LD_PLIST_REAL,
    LD_PLIST_BOOL,
    LD_PLIST_DATA,
    LD_PLIST_DATE,
};

struct ld_plist {
    enum ld_plist_type type;
    union {
        struct {
            char **keys;
            struct ld_plist **values;
            size_t count;
        } dict;
        struct {
            struct ld_plist **items;
            size_t count;
        } array;
        struct {
            char *bytes;
            size_t len;
        } string;
        int64_t integer;
        double real;
        bool boolean;
        struct {
            unsigned char *bytes;
            size_t len;
        } data;
        double date; /* seconds since 2001-01-01T00:00:00Z */
    } u;
};

/*
 * Parses one XML or binary (bplist00) property list. Bounded by
 * LD_MAX_PLIST_BYTES, LD_MAX_PLIST_DEPTH, LD_MAX_PLIST_NODES,
 * LD_MAX_PLIST_COUNT and LD_MAX_STRING. Returns NULL on any failure, with
 * *why set to a static reason when why is not NULL.
 */
struct ld_plist *ld_plist_parse(const struct ld_alloc *mem,
    const unsigned char *bytes, size_t length, const char **why);
void ld_plist_free(const struct ld_alloc *mem, struct ld_plist *plist);
const struct ld_plist *ld_plist_dict_get(const struct ld_plist *dict,
    const char *key);
/* Serialises as an XML property list; *length set; NULL on OOM or too big. */
char *ld_plist_write_xml(const struct ld_alloc *mem, const struct ld_plist *plist,
    size_t *length);

/* ---- definitions and spawn requests ---- */

struct ld_definition {
    char label[LD_LABEL_MAX];
    char *program; /* absolute path of the executable */
    char **argv; /* argv[0..nargv-1], then NULL */
    size_t nargv;
    char **envp; /* "NAME=value", then NULL */
    size_t nenvp;
    char *working_directory;
    char *root_directory;
    bool umask_set;
    unsigned umask_value;
    bool user_set;
    uid_t uid;
    bool group_set;
    gid_t gid;
    bool init_groups;
    char *stdin_path;
    char *stdout_path;
    char *stderr_path;
    struct ld_limit limits[LD_RLIMIT_COUNT];
    bool nice_set;
    int nice_value;
    enum ld_process_type process_type;
    bool run_at_load;
    bool keep_alive;
    bool disabled;
    bool abandon_process_group;
    bool launch_only_once;
    uint64_t throttle_ms;
    uint64_t exit_timeout_ms; /* 0: no deadline */
};

struct ld_spawn_request {
    char **argv; /* borrowed from the definition */
    char **envp; /* owned by the request */
    const char *program;
    const char *working_directory;
    const char *root_directory;
    bool umask_set;
    unsigned umask_value;
    bool user_set;
    uid_t uid;
    bool group_set;
    gid_t gid;
    bool init_groups;
    const gid_t *groups;
    size_t ngroups;
    const char *stdin_path;
    const char *stdout_path;
    const char *stderr_path;
    struct ld_limit limits[LD_RLIMIT_COUNT];
    bool nice_set;
    int nice_value;
    enum ld_process_type process_type;
};

/* ---- services (service.c) ---- */

enum ld_action {
    LD_ACT_NONE = 0,
    LD_ACT_SPAWN = 1u << 0, /* spawn the job now */
    LD_ACT_SIGTERM = 1u << 1, /* SIGTERM to the job's group */
    LD_ACT_SIGKILL = 1u << 2, /* SIGKILL to the job and its group */
    LD_ACT_KILL_GROUP = 1u << 3, /* SIGKILL to (-pgid), job already gone */
    LD_ACT_ARM_THROTTLE = 1u << 4,
    LD_ACT_ARM_EXIT_TIMEOUT = 1u << 5,
    LD_ACT_CANCEL_TIMERS = 1u << 6,
    LD_ACT_FREE = 1u << 7, /* removed: the runtime frees the service */
};

struct ld_service {
    struct ld_service *next;
    struct ld_definition def;
    enum ld_state state;

    pid_t pid;
    pid_t pgid;
    pid_t dead_pgid; /* group to kill after the job exited (LD_ACT_KILL_GROUP) */
    uint64_t last_start_ms;
    uint64_t last_exit_ms;
    uint64_t run_started_ms;
    uint64_t exit_deadline_ms;
    uint64_t throttle_deadline_ms;
    int last_status;
    int last_signal;
    unsigned runs;
    unsigned crashes;

    bool pending_start; /* a start is wanted once the current run ends */
    bool stop_requested; /* exiting because of stop */
    bool remove_requested; /* exiting because of remove */
    bool disabled_by_override; /* L3; the flag exists from L1 */
    bool disabled_flag; /* Disabled set while running/spawning */
    bool killed_by_us; /* SIGKILL sent after ExitTimeOut */
    bool spent; /* LaunchOnlyOnce and it has run */
    bool keep_alive_demand; /* L4 dictionary conditions */

    enum ld_event ignore_event;
    enum ld_state ignore_state;
    bool ignore_logged;
};

struct ld_event_arg {
    uint64_t now_ms;
    pid_t pid;
    int status;
    int signal;
    int error;
    bool retry;
};

/* ---- logging (log.c) ---- */

#define LD_LOG_LINE_MAX 400
#define LD_LOG_BURST 100u /* lines per level per second */

struct ld_log {
    const struct ld_platform *platform;
    uint64_t window_ms[3];
    unsigned count[3];
    unsigned suppressed[3];
};

void ld_log_init(struct ld_log *log, const struct ld_platform *platform);
void ld_logf(struct ld_log *log, enum ld_log_level level, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

/* ---- services ---- */

const char *ld_state_name(enum ld_state state);
const char *ld_event_name(enum ld_event event);
void ld_definition_free(const struct ld_alloc *mem, struct ld_definition *def);

/*
 * Turns a parsed plist into a definition. Returns 0 and fills *def on success;
 * returns an errno value and leaves *def empty on failure. Unknown keys are
 * logged and ignored; a wrong-type or out-of-range value rejects that one key
 * with a log, except Label/Program/ProgramArguments which reject the job.
 */
int ld_definition_from_plist(const struct ld_platform *platform,
    struct ld_log *log, const struct ld_plist *plist, struct ld_definition *def);

void ld_service_init(struct ld_service *service, struct ld_definition *def);
uint32_t ld_service_event(struct ld_service *service, enum ld_event event,
    const struct ld_event_arg *arg, struct ld_log *log);
uint64_t ld_service_next_deadline(const struct ld_service *service);

/* ---- spawn requests (spawn.c) ---- */

int ld_spawn_request_build(const struct ld_platform *platform,
    const struct ld_definition *def, struct ld_spawn_request *req);
void ld_spawn_request_free(const struct ld_alloc *mem, struct ld_spawn_request *req);

/* ---- domains (domain.c) ---- */

enum ld_domain_kind {
    LD_DOMAIN_SYSTEM,
    LD_DOMAIN_USER,
    LD_DOMAIN_GUI,
    LD_DOMAIN_PID,
};

struct ld_domain {
    enum ld_domain_kind kind;
    union {
        uid_t uid;
        pid_t pid;
    } owner;
    struct ld_service *services;
    size_t count;
    unsigned generation;
};

struct ld_platform_ext;

void ld_domain_init_system(struct ld_domain *domain);
void ld_domain_free(const struct ld_alloc *mem, struct ld_domain *domain);
struct ld_service *ld_domain_find(struct ld_domain *domain, const char *label);
/* Unlinks service from its domain and frees it. */
void ld_domain_remove(struct ld_domain *domain, const struct ld_alloc *mem,
    struct ld_service *service);
/*
 * Loads every launchd property list in one directory into the domain. Calls
 * ld_service_event(service, LD_EV_LOAD, ...) for each one that parsed and
 * passed the owner/mode/type checks. Returns the number loaded.
 */
int ld_domain_load_dir(const struct ld_platform *platform, struct ld_log *log,
    struct ld_domain *domain, const char *path, uint64_t now_ms);

/* ---- runtime (runtime.c) ---- */

struct ld_timer {
    struct ld_timer *next;
    struct ld_service *service;
    uint64_t deadline_ms;
    enum ld_event event;
    bool armed;
};

struct ld_runtime {
    const struct ld_platform *platform;
    struct ld_alloc mem;
    struct ld_log log;
    struct ld_domain system;
    struct ld_timer *timers;
    bool shutting_down;
    unsigned loop_turns;

    /* Load directories, in the order they are read. Data, not code. */
    const char *const *load_paths;
    size_t nload_paths;
};

int ld_runtime_init(struct ld_runtime *rt, const struct ld_platform *platform,
    const char *const *load_paths, size_t nload_paths);
void ld_runtime_free(struct ld_runtime *rt);
/* Loads the configured directories; returns the number of jobs loaded. */
int ld_runtime_load(struct ld_runtime *rt);
/* Runs one turn of the loop; timeout_ms bounds the wait. */
void ld_runtime_turn(struct ld_runtime *rt, int timeout_ms);
/* Runs until shutting_down or turns reach max_turns (0: forever). */
void ld_runtime_run(struct ld_runtime *rt, unsigned long max_turns);
/* Injects an event into a service by label, for tests and the control link. */
uint32_t ld_runtime_event(struct ld_runtime *rt, struct ld_service *service,
    enum ld_event event, const struct ld_event_arg *arg);
/* Sets the timers the service's state asks for. */
void ld_runtime_sync_timers(struct ld_runtime *rt, struct ld_service *service);

#endif
