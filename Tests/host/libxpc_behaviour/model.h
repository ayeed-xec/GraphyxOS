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
/* The port is one that launchd made for a service. */
void port_is_service(mach_port_t name);
/* Moves a receive right, with the messages in the port; returns its name. */
mach_port_t task_move_receive(int from, mach_port_t name, int to);
/* Messages waiting on a port the task receives on. */
int task_queued(int task, mach_port_t name);

/*
 * launchd.c. A service exists from launchd_add(), before anybody serves it; one in a
 * bundle from the first look-up of a client, for that client alone. Of those,
 * only the task launchd_spawn() returns can check the name in.
 */
void launchd_start(void);
int launchd_spawn(int client, const char *name, uint32_t pid);
/* Whether the client has the name, and how many messages wait for it. */
int launchd_waiting(int client, const char *name);
/* xpcproxy found fault with the bundle. */
void launchd_refuse(int client, const char *name);
/* The client's process ended, and its services with it. */
void launchd_client_ended(int client);
int launchd_look_ups(void);
/* The path the client's bundle was asked for with, or NULL. */
const char *launchd_path(int client, const char *name);
void launchd_add(const char *name, bool privileged);
extern mach_port_t inherited_bootstrap_port;
/* What the end of a service's process does with the port it had checked in. */
void launchd_reclaim(int task, const char *name, mach_port_t port);
void launchd_stop(void);
/* The entitlements blob of the running program, or NULL. */
void codesign_set(const void *blob, size_t length);

/* Queues, semaphores and heap blocks not yet freed. */
int dispatch_live(void);
int blocks_live(void);
/* Lets the main queue run, as dispatch_main() and a run loop do. */
void main_queue_run(void);
bool on_main_queue(void);

/* dyld.c. The program's path, and an image loaded into it. */
void program_set(const char *path);
void image_load(const char *path, void (*initializer)(void));
/* Calls `load` once in the middle of the next registration with dyld. */
void image_load_between(void (*load)(void));
unsigned int image_watchers(void);
/* CFRunLoopRun() of a CoreFoundation the program has, or NULL. */
void core_foundation_set(void (*function)(void));
/* The nth allocation of the library in this thread from now on fails; 0 for none. */
void fail_allocation(long nth);
/* Whether it did, and ends it. */
bool allocation_failed(void);
/* Calls the function in the middle of the nth allocation from now on. */
void call_at_allocation(long nth, void (*function)(void));

/* run.sh compiles the library with these names. */
void *model_dlopen(const char *path, int mode);
void *model_dlsym(void *library, const char *name);
void *library_malloc(size_t size);
void *library_calloc(size_t count, size_t size);
void *library_realloc(void *memory, size_t size);
char *library_strdup(const char *string);

#endif
