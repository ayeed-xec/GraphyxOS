/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_H
#define MODEL_H

#include <mach/mach.h>
#include <pthread.h>
#include <stdbool.h>

/*
 * A task has its own port names and its own identity. A thread acts for the
 * task it entered last; threads and queued work inherit it from their creator.
 */
int task_create(uint32_t pid, uint32_t euid, uint32_t egid);
void task_enter(int task);
int task_current(void);
/* pthread_create() for the library, which run.sh compiles with this name. */
int task_thread_create(pthread_t *thread, const pthread_attr_t *attributes,
                       void *(*function)(void *), void *argument);
/* What exec does: the same pid with a new pidversion and effective user. */
void task_exec(int task, uint32_t euid);
/* From here on the task sends nothing more, but keeps its rights. */
void task_stop(int task);
/* Around a real fork(), so that the child finds the model in order. */
void model_quiesce(bool quiet);
/* What exit does to a task's ports. */
void task_kill(int task);
/* Names in use, but for its threads' reply ports. */
int task_names(int task);
/* Gives `to` a send right to `from`'s port; returns its name there. */
mach_port_t task_copy_send(int from, mach_port_t name, int to);
/* Moves a receive right, with the messages in the port; returns its name. */
mach_port_t task_move_receive(int from, mach_port_t name, int to);
/* Messages waiting on a port the task receives on. */
int task_queued(int task, mach_port_t name);

/* launchd.c. A service exists from launchd_add(), before anybody serves it. */
void launchd_start(void);
void launchd_add(const char *name, bool privileged);
extern mach_port_t inherited_bootstrap_port;
/* What the end of a service's process does with the port it had checked in. */
void launchd_reclaim(const char *name, mach_port_t port);
void launchd_stop(void);
/* The entitlements blob of the running program, or NULL. */
void codesign_set(const void *blob, size_t length);

/* Queues, semaphores and heap blocks not yet freed. */
int dispatch_live(void);
int blocks_live(void);

#endif
