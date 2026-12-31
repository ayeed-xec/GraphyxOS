/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchctl(1). A command checks its arguments, sends one request for each thing it
 * is to do (Docs/spec/launchd.md, "The control protocol") and prints the replies.
 * What needs the system is behind struct system, so the host suite runs every
 * command against a launchd of its own.
 */

#ifndef LAUNCHCTL_H
#define LAUNCHCTL_H

#include "output.h"
#include "target.h"
#include "value.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#define PLIST_FILE_MAX (1024u * 1024u)
#define PLIST_FILES_MAX 4096

/* launchd's own error numbers: MANAGE_* of Services/launchd/src/manage.h. */
#define LAUNCHD_NO_DOMAIN 112
#define LAUNCHD_NO_SERVICE 113
#define LAUNCHD_DISABLED 119
#define LAUNCHD_WRONG_SESSION 134

enum error_domain {
    ERROR_ANY,
    ERROR_POSIX,
    ERROR_MACH,
    ERROR_BOOTSTRAP,
};

struct system {
    void *ctx;
    /* Sends the request and waits: 0 with a reply for the caller to free, or an errno value. */
    int (*send)(void *ctx, const struct value *request, struct value **reply);
    /* The Label of a property list: 0, or EINVAL when it has none that fits. */
    int (*plist_label)(void *ctx, const void *bytes, size_t length, char label[LABEL_MAX]);
    int (*home_directory)(void *ctx, uid_t uid, char *path, size_t size);
    /* Root reads what belongs to a user with that user's rights; leave_user cannot fail. */
    int (*enter_user)(void *ctx, uid_t uid);
    void (*leave_user)(void *ctx);
    /* What Mach or the bootstrap server means by a code, or NULL. */
    const char *(*system_error)(void *ctx, enum error_domain domain, int32_t code);
};

struct context {
    const struct system *platform;
    uid_t euid;
    const char *root; /* before the paths of the standard directories; "" but in tests */
    const char *command;
    FILE *out;
    FILE *err;
};

/* Runs argv, the program's name included, and returns the exit status. */
int launchctl_run(struct context *c, int argc, char **argv);

/* ---- request.c ---- */

/* A request with its version and op; NULL is as good as one that failed. */
struct value *request_new(const char *op);
void request_target(struct value *request, const struct target *target);
/*
 * The domain that the older commands mean: system for root, else that of the bootstrap
 * port, which launchd takes when a request has no target.
 */
void request_own_domain(const struct context *c, struct value *request);
/*
 * Sends the request, which it frees, and tells the user of every error; subject is what
 * the command is about, or NULL. Returns the exit status, and a reply only with 0, which
 * the caller frees; error, unless NULL, is launchd's number.
 */
int request_send(struct context *c, struct value *request, const char *subject,
                 struct value **reply, int64_t *error);
/* The same, but one of launchd's numbers is expected and only returned. */
int request_send_but(struct context *c, struct value *request, const char *subject,
                     int64_t expected, struct value **reply, int64_t *error);
/* The same for a request whose reply says nothing more. */
int request_do(struct context *c, struct value *request, const char *subject);
/* Tells the user when the reply, or the dictionary in it, is cut short. Returns a status. */
int request_check_complete(struct context *c, const struct value *reply, const struct value *inner);
int bad_reply(struct context *c);

/* ---- errors.c ---- */

/* Never NULL; "unknown error" when *known is false. */
const char *error_text(struct context *c, enum error_domain domain, int64_t code, bool *known);
int command_error(struct context *c, int argc, char **argv);

/* ---- files.c ---- */

struct source {
    const char *path;
    bool optional;  /* not an error when it is not there */
    bool root_only; /* a directory of the system: its lists are root's */
    bool as_user;   /* read with the rights of user, by root */
    bool for_user;  /* read by the caller; the lists may be user's too */
    uid_t user;
};

struct job {
    const char *path;
    const unsigned char *bytes;
    size_t length;
    bool from_directory;
};

/* Returns an exit status. */
typedef int (*job_visitor)(struct context *c, const struct job *job, void *arg);

/* Why a file of this owner and mode is not loaded, or NULL; it may be root's or owner's. */
const char *file_refusal(const struct stat *st, uid_t owner);
/*
 * Visits the property list at the path, or those in the directory there, sorted by name.
 * Tells the user of each that cannot be read and goes on. Returns the first status that
 * is not 0, and adds the lists it found to *found.
 */
int files_visit(struct context *c, const struct source *source, job_visitor visit, void *arg,
                size_t *found);

/* ---- load.c: the commands that read property lists, and submit ---- */

int command_bootstrap(struct context *c, int argc, char **argv);
int command_bootout(struct context *c, int argc, char **argv);
int command_enable(struct context *c, int argc, char **argv);
int command_disable(struct context *c, int argc, char **argv);
int command_load(struct context *c, int argc, char **argv);
int command_unload(struct context *c, int argc, char **argv);
int command_submit(struct context *c, int argc, char **argv);

/* ---- print.c: replies as text ---- */

/* These return an exit status. */
int print_description(struct context *c, const char *title, const struct value *dictionary);
int print_disabled_services(struct context *c, const struct value *services);
/* Says why settings of the domain's file do not count, when the reply has a reason. */
void print_state_problem(struct context *c, const char *domain, const struct value *reply);
int print_service_list(struct context *c, const struct value *services);
int print_service_legacy(struct context *c, const struct value *service);
/* All limits, or the one with the name. */
int print_limits(struct context *c, const struct value *limits, const char *name);

/* ---- commands.c ---- */

int usage(struct context *c);
enum target_kind {
    TARGET_ANY,
    TARGET_DOMAIN,
    TARGET_SERVICE,
};
/* Returns 0, or a status after it has told the user. */
int parse_target(struct context *c, const char *text, enum target_kind kind, struct target *target);

#endif
