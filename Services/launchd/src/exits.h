/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What launchd keeps about the last exits of a job, for `print` and `blame`. */

#ifndef LAUNCHD_EXITS_H
#define LAUNCHD_EXITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* Why the kernel says a process ended (<sys/reason.h>); space 0: it did not say. */
struct exit_reason {
    uint32_t space; /* OS_REASON_* */
    uint64_t code;
};

/* OS_REASON_JETSAM, and JETSAM_REASON_MEMORY_IDLE_EXIT of it: not busy, and memory was short. */
#define EXIT_SPACE_JETSAM 1u
#define EXIT_JETSAM_IDLE 9u

struct exit_record {
    pid_t pid;
    int status; /* exit status; -1 when it ended by a signal */
    int signal; /* 0 when it did not */
    struct exit_reason reason;
    uint64_t ran_ms;
    uint64_t at_ms;  /* uptime */
    bool by_launchd; /* launchd had asked it to end */
    bool timed_out;  /* and killed it after ExitTimeOut */
};

#define EXITS_KEPT 4u

struct exits {
    struct exit_record last[EXITS_KEPT]; /* a ring; the newest is at (count - 1) % EXITS_KEPT */
    uint64_t count;
};

void exits_add(struct exits *exits, const struct exit_record *record);
/* The one `back` before the newest, or NULL. */
const struct exit_record *exits_get(const struct exits *exits, size_t back);
/* "a signal which is typically associated with a crash", launchd.plist(5); pending-probe R103 */
bool exits_is_fault(int signal);
/* A signal that a fault raises, when launchd had not asked for the end. */
bool exits_is_crash(const struct exit_record *record);
/* "exited with status 3", "SIGSEGV", "SIGKILL: jetsam (3)": at most cap bytes, always ended. */
void exits_describe(const struct exit_record *record, char *text, size_t cap);

#endif /* LAUNCHD_EXITS_H */
