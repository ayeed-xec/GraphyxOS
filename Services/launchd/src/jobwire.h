/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The job request wire between launchd and /usr/libexec/xpcproxy, and the
 * failure record xpcproxy writes back on the same descriptor. The descriptor
 * is inherited at a fixed number (JOBWIRE_FD), is close-on-exec, and is the
 * only thing carrying the job definition: launchd never sets uid, gid,
 * groups, root or working directory through posix_spawn attributes.
 */

#ifndef JOBWIRE_H
#define JOBWIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define JOBWIRE_FD 3
/* Also what xnu takes for the arguments and variables of a program (NCARGS). */
#define JOBWIRE_MAX_BYTES (1024u * 1024u)
/*
 * How a request is divided, so that a job that was loaded can start whatever variables its
 * domain has or gets: those, launchd's own with all that goes around the strings, and the
 * definition, which gets the rest. launchd refuses more when it takes the job or the variable.
 */
#define JOBWIRE_VARIABLES_BYTES (256u * 1024u)
#define JOBWIRE_FRAME_BYTES (64u * 1024u)
#define JOBWIRE_DEFINITION_BYTES (JOBWIRE_MAX_BYTES - JOBWIRE_VARIABLES_BYTES - JOBWIRE_FRAME_BYTES)
/* For each string beside its text: a tag and a length here, a NUL and a pointer in xnu. */
#define JOBWIRE_STRING_BYTES 16u
#define JOBWIRE_MAX_STRING 65536u
#define JOBWIRE_MAX_ARGS 256u
#define JOBWIRE_MAX_ENV 1024u /* a domain's variables, the job's and launchd's */
#define JOBWIRE_MAX_GROUPS 16u
#define JOBWIRE_FAIL_PREFIX "JOBFAIL "

struct jobwire_alloc {
    void *ctx;
    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t size);
    void (*free)(void *ctx, void *ptr);
};

/* The order matches the resource-limit key order of the plist parser. */
enum jobwire_limit_key {
    JOBWIRE_LIMIT_CORE = 0,
    JOBWIRE_LIMIT_CPU,
    JOBWIRE_LIMIT_DATA,
    JOBWIRE_LIMIT_FSIZE,
    JOBWIRE_LIMIT_MEMLOCK,
    JOBWIRE_LIMIT_NOFILE,
    JOBWIRE_LIMIT_NPROC,
    JOBWIRE_LIMIT_RSS,
    JOBWIRE_LIMIT_STACK,
    JOBWIRE_LIMIT_COUNT,
};

struct jobwire_limit {
    bool have_soft;
    int64_t soft;
    bool have_hard;
    int64_t hard;
    bool hard_lowers; /* only with have_hard: never above the hard limit the job starts with */
};

struct jobwire_spec {
    const char *program;
    const char *const *argv;
    const char *const *envp;
    const char *root_directory;
    const char *working_directory;
    bool umask_set;
    uint32_t umask_value;
    bool user_set;
    uint32_t uid;
    bool group_set;
    uint32_t gid;
    bool init_groups;
    const char *user_name;
    /* The exact supplementary groups; with groups_set, init_groups is not used. */
    bool groups_set;
    /*
     * A job of a user's domain, whose property list the user wrote: only uid is
     * given, and xpcproxy takes on that account before it touches anything else
     * that the request names.
     */
    bool for_user;
    const uint32_t *groups;
    size_t ngroups;
    /*
     * An XPC service (Docs/spec/launchd.md, "Checks of xpcproxy"): the bundle
     * and the service's name instead of program and argv, the audit token of
     * the client it runs for, and whether that client changed its ids.
     */
    const char *bundle_path;
    const char *service_name;
    uint32_t client_token[8];
    bool client_changed_ids;
    const char *stdin_path;
    const char *stdout_path;
    const char *stderr_path;
    struct jobwire_limit limits[JOBWIRE_LIMIT_COUNT];
    bool nice_set;
    int32_t nice_value;
    bool low_priority_io;
    bool low_priority_background_io;
    uint32_t track_flags; /* PROC_DIRTY_*; 0: not tracked, and idle_s means nothing */
    uint32_t idle_s;      /* 0: it does not end for being idle */
};

/* The step reported in a failure record, in setup order. */
enum jobwire_step {
    JOBWIRE_STEP_REQUEST = 1,
    JOBWIRE_STEP_ROOT,
    JOBWIRE_STEP_WORKING,
    JOBWIRE_STEP_LIMITS,
    JOBWIRE_STEP_NICE,
    JOBWIRE_STEP_UMASK,
    JOBWIRE_STEP_STDIN,
    JOBWIRE_STEP_STDOUT,
    JOBWIRE_STEP_STDERR,
    JOBWIRE_STEP_GROUPS,
    JOBWIRE_STEP_USER,
    JOBWIRE_STEP_BUNDLE,  /* the bundle was refused */
    JOBWIRE_STEP_SESSION, /* the audit session */
    JOBWIRE_STEP_IO,      /* the priority of its reads and writes */
    JOBWIRE_STEP_EXEC,
};

const char *jobwire_step_name(enum jobwire_step step);

/*
 * Encode spec into a newly allocated buffer (mem->free frees it), or decode
 * one. Both return 0 on success and an errno value on failure; decode leaves
 * *spec zeroed on failure. jobwire_spec_free releases everything decode owns.
 */
int jobwire_encode(const struct jobwire_alloc *mem, const struct jobwire_spec *spec,
                   unsigned char **bytes, size_t *length);
int jobwire_decode(const struct jobwire_alloc *mem, const unsigned char *bytes, size_t length,
                   struct jobwire_spec *spec);
void jobwire_spec_free(const struct jobwire_alloc *mem, struct jobwire_spec *spec);

/* Read the whole request from fd until EOF, capped at JOBWIRE_MAX_BYTES. */
int jobwire_read_fd(int fd, const struct jobwire_alloc *mem, unsigned char **bytes, size_t *length);
int jobwire_write_all(int fd, const unsigned char *bytes, size_t length);

/*
 * Write every byte, giving up with ETIMEDOUT after timeout_ms (negative means
 * no deadline). The descriptor is made non-blocking for the duration and its
 * flags are restored before returning. Returns 0 or an errno value.
 */
int jobwire_write_deadline(int fd, const unsigned char *bytes, size_t length, int timeout_ms);

#define JOBWIRE_REASON_MAX 80   /* with the NUL; a longer reason is cut */
#define JOBWIRE_FAILURE_MAX 128 /* the longest record, with a NUL */

/*
 * The failure record is one line, "JOBFAIL <step> <errno>[ <reason>]\n", the
 * reason in printable ASCII. reason may be NULL. Returns the length or -1.
 */
int jobwire_format_failure(enum jobwire_step step, int error, const char *reason, char *buffer,
                           size_t capacity);
/* Returns 0 or -1; reason is empty when the record has none. */
int jobwire_parse_failure(const unsigned char *bytes, size_t length, enum jobwire_step *step,
                          int *error, char reason[JOBWIRE_REASON_MAX]);

#endif
