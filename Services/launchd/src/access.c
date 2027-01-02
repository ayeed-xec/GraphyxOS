/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The rights of the control protocol and the session types of jobs. Both are
 * tables: what they do not name is refused.
 */

#include "access.h"

#include <errno.h>
#include <string.h>

/* ---- rights ---- */

enum cell {
    NO, /* EPERM; 0, so that a row or an operation left out refuses */
    FULL,
    REDUCED,
    UNSUPPORTED,
};

enum caller {
    ROOT,
    OWNER,
    OTHER_IN_SYSTEM,
    OTHER, /* in the domain of another user or process */
    CALLER_COUNT,
};

enum row {
    ROW_MAKE_USER,
    ROW_CHANGE,
    ROW_DESCRIBE,
    ROW_READ_LIMIT,
    ROW_ROOT_ONLY,
    ROW_PID,
    ROW_COUNT,
};

/* "Who may do what" in Docs/spec/launchd.md; the two change together. */
/* clang-format off */
static const unsigned char rights[ROW_COUNT][CALLER_COUNT] = {
    /*                   root         owner        in system  elsewhere */
    [ROW_MAKE_USER]  = { FULL,        FULL,        NO,        NO },
    [ROW_CHANGE]     = { FULL,        FULL,        NO,        NO },
    [ROW_DESCRIBE]   = { FULL,        FULL,        REDUCED,   NO },
    [ROW_READ_LIMIT] = { FULL,        FULL,        FULL,      FULL },
    [ROW_ROOT_ONLY]  = { FULL,        NO,          NO,        NO },
    [ROW_PID]        = { UNSUPPORTED, NO,          NO,        NO },
};
/* clang-format on */

static const unsigned char row_of_operation[OP_COUNT] = {
    [OP_BOOTSTRAP] = ROW_CHANGE, [OP_BOOTOUT] = ROW_CHANGE,          [OP_ENABLE] = ROW_CHANGE,
    [OP_DISABLE] = ROW_CHANGE,   [OP_KICKSTART] = ROW_CHANGE,        [OP_KILL] = ROW_CHANGE,
    [OP_PRINT] = ROW_DESCRIBE,   [OP_PRINT_DISABLED] = ROW_DESCRIBE, [OP_BLAME] = ROW_DESCRIBE,
    [OP_LIST] = ROW_DESCRIBE,    [OP_SETENV] = ROW_CHANGE,           [OP_GETENV] = ROW_CHANGE,
    [OP_UNSETENV] = ROW_CHANGE,  [OP_LIMIT_GET] = ROW_READ_LIMIT,    [OP_LIMIT_SET] = ROW_ROOT_ONLY,
    [OP_SUBMIT] = ROW_CHANGE,    [OP_REMOVE] = ROW_CHANGE,           [OP_START] = ROW_CHANGE,
    [OP_STOP] = ROW_CHANGE,      [OP_REBOOT] = ROW_ROOT_ONLY,        [OP_WAIT_EXIT] = ROW_CHANGE,
};

/* system is there already, which only root is told. A look-up makes pid/<pid>. */
static const unsigned char row_of_making[] = {
    [DOMAIN_SYSTEM] = ROW_ROOT_ONLY,
    [DOMAIN_USER] = ROW_MAKE_USER,
    [DOMAIN_GUI] = ROW_ROOT_ONLY,
    [DOMAIN_PID] = ROW_PID,
};

static enum caller caller_of(const struct target *target, uid_t euid)
{
    if (euid == 0) {
        return ROOT;
    }
    if (target->kind == DOMAIN_SYSTEM) {
        return OTHER_IN_SYSTEM;
    }
    /* pid/<pid> does not say whose the process is, so there only root is known. */
    if (target->kind != DOMAIN_PID && target->uid == euid && euid != (uid_t)-1) {
        return OWNER;
    }
    return OTHER;
}

int access_check(enum operation op, enum subject subject, const struct target *target, uid_t euid,
                 enum access *access)
{
    unsigned row;

    if ((unsigned)op >= OP_COUNT || (unsigned)subject > SUBJECT_SERVICE || target == NULL ||
        (unsigned)target->kind > DOMAIN_PID) {
        return EPERM;
    }
    row = row_of_operation[op];
    if (op == OP_BOOTSTRAP && subject == SUBJECT_DOMAIN) {
        row = row_of_making[target->kind];
    }
    else if (target->kind == DOMAIN_PID && op != OP_PRINT) {
        row = ROW_PID;
    }
    switch (rights[row][caller_of(target, euid)]) {
    case FULL:
        *access = ACCESS_FULL;
        return 0;
    case REDUCED:
        *access = ACCESS_REDUCED;
        return 0;
    case UNSUPPORTED:
        return ENOTSUP;
    default:
        return EPERM;
    }
}

/* ---- session types ---- */

#define SESSION_KEY "LimitLoadToSessionType"
#define UNKNOWN_LOGGED_MAX 8u /* of one job, so that it cannot use up the log's burst */

static const struct {
    const char *name;
    unsigned type;
} session_types[] = {
    {"System", SESSION_SYSTEM},          {"Aqua", SESSION_AQUA},
    {"Background", SESSION_BACKGROUND},  {"LoginWindow", SESSION_LOGIN_WINDOW},
    {"StandardIO", SESSION_STANDARD_IO},
};

unsigned session_type_named(const char *name)
{
    for (size_t i = 0; i < sizeof(session_types) / sizeof(session_types[0]); i++) {
        if (strcmp(session_types[i].name, name) == 0) {
            return session_types[i].type;
        }
    }
    return 0;
}

unsigned session_type_of(enum domain_kind kind)
{
    switch (kind) {
    case DOMAIN_SYSTEM:
        return SESSION_SYSTEM;
    case DOMAIN_USER:
        return SESSION_BACKGROUND;
    case DOMAIN_GUI:
        return SESSION_AQUA;
    case DOMAIN_PID:
        break;
    }
    return 0;
}

const char *session_type_name(unsigned type)
{
    for (size_t i = 0; i < sizeof(session_types) / sizeof(session_types[0]); i++) {
        if (session_types[i].type == type) {
            return session_types[i].name;
        }
    }
    return "none";
}

/* The name comes from a user: no line break or escape of it reaches the console. */
static void log_unknown(struct log *log, const struct plist *string)
{
    char name[48];
    size_t length = 0;

    while (length < string->u.string.len && length < sizeof(name) - 1) {
        char c = string->u.string.bytes[length];

        name[length++] = c;
        if (c < ' ' || c > '~') {
            name[length - 1] = '?';
        }
    }
    name[length] = '\0';
    log_message(log, LOG_NOTE, SESSION_KEY ": unknown session type \"%s\"", name);
}

int session_types_from_plist(struct log *log, const struct plist *job, unsigned *types,
                             bool *present)
{
    const struct plist *value;
    const struct plist *const *items;
    size_t count = 1;
    size_t unknown = 0;
    unsigned found = 0;

    *types = 0;
    *present = false;
    if (job == NULL || job->type != PLIST_DICT) {
        return EINVAL;
    }
    value = plist_dict_get(job, SESSION_KEY);
    if (value == NULL) {
        return 0;
    }
    *present = true;
    items = &value;
    if (value->type == PLIST_ARRAY) {
        items = (const struct plist *const *)value->u.array.items;
        count = value->u.array.count;
    }
    for (size_t i = 0; i < count; i++) {
        if (items[i]->type != PLIST_STRING) {
            log_message(log, LOG_ERROR, SESSION_KEY " is not a string or an array of strings");
            return EINVAL;
        }
    }
    for (size_t i = 0; i < count; i++) {
        const char *name = items[i]->u.string.bytes;
        /* A binary property list can have a NUL inside a string. */
        unsigned type = strlen(name) == items[i]->u.string.len ? session_type_named(name) : 0;

        if (type == 0 && ++unknown <= UNKNOWN_LOGGED_MAX) {
            log_unknown(log, items[i]);
        }
        found |= type;
    }
    if (unknown > UNKNOWN_LOGGED_MAX) {
        log_message(log, LOG_NOTE, SESSION_KEY ": %zu more unknown session types",
                    unknown - UNKNOWN_LOGGED_MAX);
    }
    *types = found;
    return 0;
}

bool session_type_fits(enum domain_kind kind, unsigned types, bool present)
{
    if (kind == DOMAIN_SYSTEM) {
        return true;
    }
    return ((present ? types : (unsigned)SESSION_AQUA) & session_type_of(kind)) != 0;
}
