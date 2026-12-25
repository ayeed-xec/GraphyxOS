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
/* What exit does to a task's ports. */
void task_kill(int task);
/* Names in use, and how many of them are dead. */
int task_names(int task);
/* Gives `to` a send right to `from`'s port; returns its name there. */
mach_port_t task_copy_send(int from, mach_port_t name, int to);
/* Messages waiting on a port the task receives on. */
int task_queued(int task, mach_port_t name);

/* Queues, semaphores and heap blocks not yet freed. */
int dispatch_live(void);
int blocks_live(void);

#endif
