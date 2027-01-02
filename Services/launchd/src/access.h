/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Who may do what (Docs/spec/launchd.md, "Who may do what", ADR-413), and which
 * session types a domain takes (ADR-411). Kernel-free, no state.
 */

#ifndef LAUNCHD_ACCESS_H
#define LAUNCHD_ACCESS_H

#include "launchd.h"
#include "target.h"

enum operation {
    OP_BOOTSTRAP, /* a service when the request has a property list, else a domain */
    OP_BOOTOUT,
    OP_ENABLE,
    OP_DISABLE,
    OP_KICKSTART,
    OP_KILL,
    OP_PRINT,
    OP_PRINT_DISABLED,
    OP_BLAME,
    OP_LIST,
    OP_SETENV,
    OP_GETENV,
    OP_UNSETENV,
    OP_LIMIT_GET,
    OP_LIMIT_SET,
    OP_SUBMIT,
    OP_REMOVE,
    OP_START,
    OP_STOP,
    OP_REBOOT,
    OP_WAIT_EXIT,
    OP_COUNT,
};

enum access {
    ACCESS_FULL,
    ACCESS_REDUCED, /* a description without environment and arguments */
};

/* What bootstrap makes: the domain of the target, or a service in it. */
enum subject {
    SUBJECT_DOMAIN,
    SUBJECT_SERVICE,
};

/* Returns 0 and sets *access, or EPERM or ENOTSUP. A value it does not know is EPERM. */
int access_check(enum operation op, enum subject subject, const struct target *target, uid_t euid,
                 enum access *access);

/* Bits of a LimitLoadToSessionType. */
enum session_type {
    SESSION_SYSTEM = 1u << 0,
    SESSION_AQUA = 1u << 1,
    SESSION_BACKGROUND = 1u << 2,
    SESSION_LOGIN_WINDOW = 1u << 3,
    SESSION_STANDARD_IO = 1u << 4,
};

/* The bit of a name, or 0. */
unsigned session_type_named(const char *name);
/* The type of a domain and its name; 0 and "none" for DOMAIN_PID. */
unsigned session_type_of(enum domain_kind kind);
const char *session_type_name(unsigned type);
/*
 * Reads the key, which counts in every domain but system. Returns 0 with *types (0: the key is not
 * there), or EINVAL when it is no string or array of strings. Unknown names are logged and add no
 * bit; *present says that there was a key.
 */
int session_types_from_plist(struct log *log, const struct plist *job, unsigned *types,
                             bool *present);
/* Whether a job with these types belongs in the domain. */
bool session_type_fits(enum domain_kind kind, unsigned types, bool present);

#endif
