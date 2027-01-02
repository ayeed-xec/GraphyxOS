/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* launchd: its real sources on the fake platform of Tests/host/launchd, in this process. */

#ifndef SIDE_H
#define SIDE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct side_activity {
    int state; /* or minus an errno value */
    uint64_t delay_ms;
    uint64_t grace_ms;
    uint64_t interval_ms;
    bool repeating;
};

void side_begin(void);
/* The number of failed checks: memory, watches or replies that are left. */
int side_end(void);
/* Who asks from now on: a job of launchd, or a process that is none. */
void side_be_job(void);
void side_be_process(int pid);
/* In a child of fork(): the parent's threads do not wait here. */
void side_forked(int pid);
/* The job's process ends, and launchd starts it again when it has a reason. */
void side_job_ends(void);
int side_job_runs(void);
void side_register(const char *name, uint64_t delay_s, uint64_t interval_s);
struct side_activity side_look(const char *name);
/* Requests for the next activity that wait. */
int side_waiting(void);
bool side_logged(const char *text);
void side_pass(uint64_t seconds);
void side_shut_down(void);
/* Sends the bytes and waits for the answer, which is for free(). False for a dropped one. */
bool side_exchange(const unsigned char *bytes, size_t length, unsigned char **reply,
                   size_t *reply_length);

#endif
