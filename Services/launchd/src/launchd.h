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

#include "alloc.h"
#include "coalition.h"
#include "environment.h"
#include "exits.h"
#include "map.h"
#include "shutdown.h"
#include "target.h"
#include "timer.h"
#include "transaction.h"

#define MAX_ARGV 256
#define MAX_ENV 256
#define MAX_STRING 65536
#define MAX_PLIST_BYTES (1024u * 1024u)
#define MAX_PLIST_DEPTH 64
#define MAX_PLIST_NODES 8192
#define MAX_PLIST_COUNT 4096
#define MAX_WRITE_BYTES (4u * 1024u * 1024u)
#define MAX_PLIST_FILES 512
#define DEFAULT_PATH "/usr/bin:/bin:/usr/sbin:/sbin"
#define DEFAULT_THROTTLE_MS 10000u
#define MIN_THROTTLE_MS 1000u /* what ThrottleInterval 0 gets */
#define XPC_SERVICE_START_BURST 5u
#define BUNDLE_PATH_MAX 1024
#define CLIENT_GROUPS_MAX 16
#define CLIENT_SERVICES_MAX 64u
#define USER_PRIVATE_SERVICES_MAX 1024u
#define ROOT_PRIVATE_SERVICES_MAX 8192u
#define DEFAULT_EXIT_TIMEOUT_MS 20000u
#define DOMAINS_MAX 256u /* user and gui */
#define SYSTEM_SERVICES_MAX 4096u
#define DOMAIN_SERVICES_MAX 1024u
#define MAX_SECONDS (100ull * 365 * 24 * 60 * 60)

enum log_level {
    LOG_INFO,
    LOG_NOTE,
    LOG_ERROR,
};

enum state {
    STATE_LOADED,
    STATE_WAITING,
    STATE_SPAWNING,
    STATE_RUNNING,
    STATE_EXITING,
    STATE_THROTTLED,
    STATE_DISABLED,
    STATE_REMOVED,
};

enum event {
    EV_LOAD,
    EV_START,
    EV_SPAWN_OK,
    EV_SPAWN_FAIL,
    EV_EXIT,
    EV_STOP,
    EV_SIGTERM_TIMEOUT,
    EV_THROTTLE_EXPIRED,
    EV_CHECK_IN,
    EV_MESSAGE,
    EV_SOCKET,
    EV_TIMER,
    EV_PATH,
    EV_STREAM, /* an event of a stream waits for the job */
    EV_KEEPALIVE,
    EV_JOB_ENABLE,
    EV_JOB_DISABLE,
    EV_REMOVE,
    EV_SHUTDOWN,
    EV_UNKNOWN,
    EV_COUNT
};

/* What a timer that belongs to no service has instead of an enum event. */
enum timer_event {
    TIMER_WAITER = EV_COUNT + 1, /* a service_waiter (manage.h) */
    TIMER_STORE,                 /* the program that reads or writes a file (store.h) */
    TIMER_DEMAND,                /* these four are of the files with the same names */
    TIMER_WATCH,
    TIMER_SOCKETS,
    TIMER_ACTIVITY,
    TIMER_EVENTS,
    TIMER_SHUTDOWN,
    TIMER_COALITION,
};

/* Why a job was started. */
enum start_reason {
    REASON_NONE,
    REASON_LOAD,    /* RunAtLoad */
    REASON_REQUEST, /* somebody asked for it */
    REASON_MESSAGE, /* one waits on a port of the job */
    REASON_EVENT,   /* a socket, a path or a timer */
    REASON_KEEP_ALIVE,
};

enum rlimit_key {
    LIMIT_CORE,
    LIMIT_CPU,
    LIMIT_DATA,
    LIMIT_FSIZE,
    LIMIT_MEMLOCK,
    LIMIT_NOFILE,
    LIMIT_NPROC,
    LIMIT_RSS,
    LIMIT_STACK,
    LIMIT_COUNT,
};

struct limit {
    bool have_soft;
    int64_t soft;
    bool have_hard;
    int64_t hard;
    bool
        hard_lowers; /* the user's own number: it lowers what the job would have, never raises it */
};

enum process_type {
    PROC_STANDARD,
    PROC_BACKGROUND,
    PROC_ADAPTIVE,
    PROC_INTERACTIVE,
};

/* ---- property lists (plist.c) ---- */

enum plist_type {
    PLIST_DICT,
    PLIST_ARRAY,
    PLIST_STRING,
    PLIST_INTEGER,
    PLIST_REAL,
    PLIST_BOOL,
    PLIST_DATA,
    PLIST_DATE,
};

struct plist {
    enum plist_type type;
    union {
        struct {
            char **keys;
            struct plist **values;
            size_t count;
        } dict;
        struct {
            struct plist **items;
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
 * MAX_PLIST_BYTES, MAX_PLIST_DEPTH, MAX_PLIST_NODES,
 * MAX_PLIST_COUNT and MAX_STRING. Returns NULL on any failure, with
 * *why set to a static reason when why is not NULL.
 */
struct plist *plist_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                          const char **why);
/* What *why is when it was not the property list that was bad. */
extern const char plist_no_memory[];
void plist_free(const struct alloc *mem, struct plist *plist);
const struct plist *plist_dict_get(const struct plist *dict, const char *key);
/* Serialises as an XML property list; *length set; NULL on OOM or too big. */
char *plist_write_xml(const struct alloc *mem, const struct plist *plist, size_t *length);

/* ---- definitions and spawn requests ---- */

struct mach_service_def {
    char name[128];
    bool hide_until_check_in;
    bool reset_at_close;
};

struct definition {
    char label[LABEL_MAX];
    char *program; /* absolute path of the executable */
    char **argv;   /* argv[0..nargv-1], then NULL */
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
    char *user_name; /* UserName from the plist, or NULL */
    char *stdin_path;
    char *stdout_path;
    char *stderr_path;
    struct limit limits[LIMIT_COUNT];
    bool nice_set;
    int nice_value;
    enum process_type process_type;
    bool run_at_load;
    bool keep_alive;
    bool keep_alive_after_exit;    /* KeepAlive has SuccessfulExit, */
    bool keep_alive_after_success; /* and this is its value */
    bool disabled;
    bool abandon_process_group;
    bool launch_only_once;
    bool remove_after_exit; /* ours: gone when its process has ended */
    uint64_t throttle_ms;
    uint64_t exit_timeout_ms; /* 0: no deadline */
    struct mach_service_def *mach_services;
    size_t nmach_services;
    bool keep_alive_crash_set; /* KeepAlive has Crashed, */
    bool keep_alive_crash;     /* and this is its value */
    struct demand_def *demand; /* what else starts it (demand.h), or NULL */
    struct events_def *events; /* its streams and subscriptions (events.h), or NULL */
    struct transaction_def transactions;
    bool low_priority_io;
    bool low_priority_background_io;
    unsigned start_burst; /* starts in one ThrottleInterval; 0 is 1 */
    char *bundle_path;    /* an XPC service: its bundle, and no program or argv */
};

/* The process a private domain belongs to, as the kernel described it. */
struct client {
    uint32_t token[8]; /* the audit token */
    pid_t pid;
    uint32_t pid_version;
    uid_t uid; /* effective */
    gid_t gid;
    gid_t groups[CLIENT_GROUPS_MAX];
    size_t ngroups;
    bool changed_ids; /* its ids are not those it was executed with */
};

struct spawn_request {
    char **argv; /* borrowed from the definition */
    char **envp; /* owned by the request */
    const char *program;
    bool for_user;           /* a job of a user's domain: xpcproxy finds the account of uid */
    uint64_t bootstrap_port; /* a bootstrap_port_t: of the job's domain; 0 is the system's */
    const char *working_directory;
    const char *root_directory;
    bool umask_set;
    unsigned umask_value;
    bool user_set;
    uid_t uid;
    bool group_set;
    gid_t gid;
    bool init_groups;
    const char *user_name;
    const gid_t *groups; /* with groups_set: exactly these */
    size_t ngroups;
    bool groups_set;
    const char *bundle_path; /* an XPC service, with the next two */
    const char *service_name;
    const uint32_t *client_token;
    bool client_changed_ids;
    const char *stdin_path;
    const char *stdout_path;
    const char *stderr_path;
    struct limit limits[LIMIT_COUNT];
    bool nice_set;
    int nice_value;
    enum process_type process_type;
    uint32_t track_flags; /* PROC_DIRTY_*; 0: not tracked */
    uint32_t idle_s;      /* with track_flags: TimeOut, or 0 */
    bool low_priority_io;
    bool low_priority_background_io;
    uint64_t coalition; /* 0: the one that jobs share */
    bool new_session;   /* POSIX_SPAWN_SETSID: own session and process group */
    bool new_pgroup;    /* POSIX_SPAWN_SETPGROUP: never together with new_session */
};

/* ---- services (service.c) ---- */

enum action {
    ACT_NONE = 0,
    ACT_SPAWN = 1u << 0,      /* spawn the job now */
    ACT_SIGTERM = 1u << 1,    /* SIGTERM to the job's group */
    ACT_SIGKILL = 1u << 2,    /* SIGKILL to the job and its group */
    ACT_KILL_GROUP = 1u << 3, /* SIGKILL to (-pgid), job already gone */
    ACT_ARM_THROTTLE = 1u << 4,
    ACT_ARM_EXIT_TIMEOUT = 1u << 5,
    ACT_CANCEL_TIMERS = 1u << 6,
    ACT_FREE = 1u << 7, /* removed: the runtime frees the service */
};

struct service_waiter;
struct usage;
struct service;

/* Services in the order in which they came. */
struct start_queue {
    struct service *first;
    struct service *last;
};

struct service {
    struct service *next; /* its domain's list, in load order */
    struct service *previous;
    struct map_node by_label;  /* in its domain */
    struct map_node by_id;     /* in the runtime */
    struct map_node by_pid;    /* in the runtime while a process runs */
    pid_t indexed_pid;         /* the pid by_pid is entered under, or 0 */
    struct timer timer;        /* the deadline of the current state */
    struct start_queue *queue; /* it waits here for its start, or NULL */
    struct service *queue_next;
    struct service *queue_previous;
    struct usage *usage; /* of the user it counts for (usage.h), or NULL */
    size_t usage_bytes;  /* this and the next three: what is counted there */
    size_t usage_names;
    bool counted_process;
    bool counted_set_up;
    struct definition def;
    enum state state;
    struct domain *domain;
    bool refused; /* an XPC service whose bundle xpcproxy turned down */
    uint64_t id;  /* runtime owner id of its bootstrap endpoints; 0 when not loaded */

    pid_t pid;
    pid_t pgid;
    pid_t dead_pgid; /* group to kill after the job exited (ACT_KILL_GROUP) */
    uint64_t last_start_ms;
    uint64_t burst_start_ms; /* the first of burst_starts, with def.start_burst over 1 */
    unsigned burst_starts;
    uint64_t last_exit_ms;
    uint64_t run_started_ms;
    uint64_t exit_deadline_ms;
    uint64_t throttle_deadline_ms;
    uint64_t pause_until_ms; /* after a failed start: no start before it but by hand */
    int last_status;
    int last_signal;
    unsigned runs;
    uint64_t starts; /* processes made for it, counting those that never ran the program */
    /*
     * Event streams: the run (starts) whose process has asked for them, 0 for none, and the
     * pid version it asked with first. A request from the same pid with another version is
     * a program that the process executed later, and is refused. It is with the service and
     * not with what events.c keeps, which goes when the job has nothing in any stream.
     */
    uint64_t events_run;
    uint32_t events_version;
    bool set_up; /* the program of the present process runs */
    enum start_reason wanted_by;
    enum start_reason because; /* of the last start */
    struct service_waiter *waiters;
    unsigned crashes;
    uint64_t coalition; /* of the present run; 0: none */
    struct exits exits;

    bool started;                /* last_start_ms holds the time of a start */
    bool pending_start;          /* a start is wanted once the current run ends */
    bool start_now;              /* a start by hand waits for the process to end */
    bool halted;                 /* launchd is shutting down: never again */
    bool demand;                 /* a message, socket or path waits for a started job */
    enum start_reason demand_by; /* which of them */
    bool demand_at_spawn;        /* what demand was before the process that is being set up */
    bool set_up_failed;          /* its last process ended before the program ran */
    bool spawn_deferred;         /* waiting for a spawn channel to become free */
    bool user_deferred;          /* and that is for its user's processes, not the system's */
    bool stop_requested;         /* exiting because of stop */
    bool remove_requested;       /* exiting because of remove */
    bool disabled_by_override;   /* L3; the flag exists from L1 */
    bool disabled_flag;          /* Disabled set while running/spawning */
    bool killed_by_us;           /* SIGKILL sent after ExitTimeOut */
    bool spent;                  /* LaunchOnlyOnce and it has run */
    bool keep_alive_demand;      /* its last exit was one that KeepAlive names */
    bool condition_holds;        /* a path, a queue or a job that keeps it alive (demand.h) */
    bool condition_asked;        /* it has paths, which are looked at anew after each exit */
    bool sockets_deferred;       /* its start waits for its sockets */
    struct demand *conditions;   /* these three belong to the files with their names */
    struct service_sockets *sockets;
    struct service_activities *activities;
    struct service_events *events; /* events.c */

    enum event ignore_event;
    enum state ignore_state;
    bool ignore_logged;
    bool group_ended; /* its group got SIGKILL before its process was reaped */
};

struct event_arg {
    uint64_t now_ms;
    pid_t pid;
    int status;
    int signal;
    int error;
    enum start_reason reason; /* of EV_START; none is a request */
    const char *spawn_step;
    const char *spawn_reason; /* NULL or empty: none */
    bool holds;               /* of EV_KEEPALIVE */
    struct exit_reason exit;  /* of EV_EXIT */
};

/* ---- logging (log.c) ---- */

#define LOG_LINE_MAX 400
/* The owner of what cannot be told any more: a process that is gone, a message cut short. */
#define LOG_NOBODY ((uid_t) - 2)
/* In one second: */
#define LOG_BURST 100u       /* lines of the system, for each level */
#define LOG_USER_LINES 5u    /* that nobody can take from a user */
#define LOG_SHARED_LINES 60u /* more for all users, first come first served */
#define LOG_USERS 8          /* with a place of their own, less one that all others share */

struct log_user {
    uid_t uid;
    unsigned count; /* of LOG_USER_LINES */
    unsigned lost;
};

struct log {
    const struct platform *platform;
    uid_t subject;      /* whose lines those of log_message are */
    uint64_t window_ms; /* the start of this second; the rest is about it */
    unsigned count[3];  /* the system's, by level */
    unsigned lost[3];
    struct log_user users[LOG_USERS];
    size_t nusers;
    unsigned shared; /* of LOG_SHARED_LINES */
};

void log_init(struct log *log, const struct platform *platform);
/*
 * From now on lines are about a job or a request of the user, 0 for the system. Returns
 * whom they were about, for the caller to put back.
 */
uid_t log_about(struct log *log, uid_t uid);
void log_message(struct log *log, enum log_level level, const char *format, ...)
    __attribute__((format(printf, 3, 4)));
/* One line about somebody else. */
void log_message_for(struct log *log, uid_t uid, enum log_level level, const char *format, ...)
    __attribute__((format(printf, 4, 5)));

/* ---- services ---- */

const char *state_name(enum state state);
const char *event_name(enum event event);
void definition_free(const struct alloc *mem, struct definition *def);

/*
 * Turns a parsed plist into a definition. Returns 0 and fills *def on success;
 * returns an errno value and leaves *def empty on failure. Unknown keys are
 * logged and ignored; a wrong-type or out-of-range value rejects that one key
 * with a log, except Label/Program/ProgramArguments which reject the job. In a
 * domain other than the system's, keys that need root are ignored with a log.
 */
int definition_from_plist(const struct platform *platform, struct log *log, enum domain_kind kind,
                          const struct plist *plist, struct definition *def);

void service_init(struct service *service, struct definition *def);
uint32_t service_event(struct service *service, enum event event, const struct event_arg *arg,
                       struct log *log);
uint64_t service_next_deadline(const struct service *service);
/* Nothing starts it until it is enabled. */
bool service_disabled(const struct service *service);

/* ---- spawn requests (spawn.c) ---- */

int spawn_request_build(const struct platform *platform, const struct service *service,
                        struct spawn_request *req);
void spawn_request_free(const struct alloc *mem, struct spawn_request *req);

/* ---- domains (domain.c) ---- */

struct saved_set;
struct demand;
struct demand_engine;
struct service_sockets;
struct service_activities;
struct watchers;
struct socket_engine;
struct activity_engine;
struct service_events;
struct events_engine;

struct domain {
    enum domain_kind kind;
    union {
        uid_t uid;
        pid_t pid;
    } owner;
    struct service *services;
    struct service *last;
    struct map labels;
    size_t count;
    unsigned generation;
    uint64_t scope;                 /* the scope of its names (endpoint.h); 0 for the system */
    struct environment environment; /* launchctl setenv */
    bool ended;                     /* the last service that is reaped frees it */

    /* DOMAIN_USER and DOMAIN_GUI only. */
    uint64_t port; /* a bootstrap_port_t */
    struct saved_set *saved;
    struct map_node by_uid; /* these two until it is freed */
    struct map_node by_scope;
    struct service_waiter *waiters;

    /* DOMAIN_PID only. */
    struct client client;
    uint64_t client_scope;     /* the domain whose bootstrap port the client had */
    struct map_node by_client; /* by pid, until the client has ended */
};

struct platform_ext;

void domain_init_system(struct domain *domain);
void domain_free(const struct alloc *mem, struct domain *domain);
struct service *domain_find(struct domain *domain, const char *label);
/* Appends a service whose label the domain does not have yet. Cannot fail. */
void domain_add(struct domain *domain, const struct alloc *mem, struct service *service);
/* Unlinks service from its domain and frees it. */
void domain_remove(struct domain *domain, const struct alloc *mem, struct service *service);
/*
 * Adds the job of a property list. Returns 0 and the service, or an errno value,
 * EALREADY when the label is there, and *why, a static text.
 */
int domain_load_plist(const struct platform *platform, struct log *log, struct domain *domain,
                      const struct plist *plist, struct service **service, const char **why);
/*
 * Loads every launchd property list in one directory into the domain. Each
 * plist that parsed and passed the owner/mode/type checks becomes a service
 * in the loaded state. Returns the number loaded.
 */
int domain_load_dir(const struct platform *platform, struct log *log, struct domain *domain,
                    const char *path);

/* ---- runtime (runtime.c) ---- */

/* The files with what is enabled and disabled, and who reads and writes them (store.c). */
struct store {
    struct saved_set *system;
    struct map users; /* struct saved_set, by uid */
    struct saved_set *queue;
    struct saved_set **queue_end;
    struct saved_set *running; /* the program works on its file */
    struct timer timer;
    bool stuck; /* a program was killed and is not reaped yet: nothing else may run */
};

struct runtime {
    const struct platform *platform;
    struct alloc mem;
    struct log log;
    struct domain system;
    struct control *control;
    struct endpoint_domain *endpoints;
    uint64_t next_service_id;
    struct map services_by_id;
    struct map services_by_pid;
    size_t system_processes; /* of them, those of the system's domain */
    struct map clients;      /* private domains whose client runs, by its pid */
    struct map usages;       /* struct usage, by uid */
    uint64_t next_scope;
    struct map domains_by_uid; /* user and gui */
    struct map domains_by_scope;
    struct store store;
    struct limit job_limits[LIMIT_COUNT]; /* launchctl limit; for jobs, never for launchd */
    struct timer_heap timers;
    struct start_queue deferred;       /* starts that wait for a free descriptor or process */
    struct start_queue deferred_users; /* the same of ordinary users; the system's go first */
    struct start_queue for_sockets;    /* starts that wait for the sockets of their job */
    unsigned mount_watchers;
    struct demand_engine *demand; /* each of these four is NULL until it is needed */
    struct watchers *watchers;
    struct socket_engine *sockets;
    struct activity_engine *activities;
    struct events_engine *events;
    uint64_t asleep_ms; /* how long the machine has slept since its start */
    bool shutting_down;
    struct shutdown shutdown;
    struct coalitions coalitions;
    unsigned loop_turns;

    /* Load directories, in the order they are read. Data, not code. */
    const char *const *load_paths;
    size_t nload_paths;
};

int runtime_init(struct runtime *rt, const struct platform *platform, const char *const *load_paths,
                 size_t nload_paths);
void runtime_free(struct runtime *rt);
/* Loads the configured directories; returns the number of jobs loaded. */
int runtime_load(struct runtime *rt);
/* Runs one turn of the loop; timeout_ms bounds the wait. */
void runtime_turn(struct runtime *rt, int timeout_ms);
/* Runs until shutting_down or turns reach max_turns (0: forever). */
void runtime_run(struct runtime *rt, unsigned long max_turns);
/* Injects an event into a service by label, for tests and the control link. */
uint32_t runtime_event(struct runtime *rt, struct service *service, enum event event,
                       const struct event_arg *arg);
/*
 * Gives a service that was just added to its domain an id, registers its names and starts to
 * look at what it waits for. Fails, with *why, when that needs more than there is.
 */
int runtime_register(struct runtime *rt, struct service *service, const char **why);
/* The first attempt to make the sockets of the service is over: it may start. */
void runtime_sockets_ready(struct runtime *rt, struct service *service);
/* One more or one less wants to hear of mounts. */
void runtime_watch_mounts(struct runtime *rt, bool on);
struct service *runtime_service_of_pid(struct runtime *rt, pid_t pid);
/* Starts it when RunAtLoad or KeepAlive says so. */
void runtime_start_loaded(struct runtime *rt, struct service *service);

#endif
