/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the programs of the launchd test image have in common. */

#ifndef LAUNCHD_GUEST_H
#define LAUNCHD_GUEST_H

#include <mach/mach.h>
#include <stddef.h>
#include <stdint.h>

/* Where the markers are, and nothing else that comes and goes. */
#define MARKER_DIR "/private/tmp"

/* A marker is the file done-<tag>: one job tells the others that it got there. */
void mark_done(const char *tag);
/* The same with a line of text in it, which a reader sees whole or not at all. */
void mark_done_with(const char *tag, const char *text);
int marker_exists(const char *tag);
/* The text of a marker; 0, or -1 when there is none. */
int marker_read(const char *tag, char *text, size_t size);

/* A reply port: xnu ends a process that sends launchd any other kind. */
mach_port_t make_reply_port(void);

/* How many port names a task has, and how much memory. 0, or -1. */
int task_usage(task_t task, unsigned *ports, uint64_t *bytes);

#endif
