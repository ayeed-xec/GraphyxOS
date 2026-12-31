/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_MACH_STUB_H
#define LAUNCHD_MACH_STUB_H

#include <mach/mach.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/*
 * What a port is to the kernel. A message to anything but a queue raises a guard in the
 * sender, which is the end of process 1, unless the send says that it knows.
 */
enum mk_kind {
    MK_QUEUE,
    MK_KERNEL_OBJECT,
    MK_TIMER,
    MK_IMMOVABLE, /* a queue whose send rights stay where they are: whoever sends one on ends */
};

void mk_reset(void);
/* The guards launchd raised, and the messages it sent to kernel objects. */
int mk_guards(void);
int mk_kernel_calls(void);
int mk_launchd_right_count(void);
/* Bytes beside out-of-line data that a receiver got to see. */
int mk_ool_leaks(void);
int mk_client_right_count(void);
int mk_service_port_id(int index);
mach_port_name_t mk_service_recv_name(int index);
mach_port_name_t mk_service_send_name(int index);
mach_port_name_t mk_client_send_right_for_launchd_name(mach_port_name_t launchd_name);
mach_port_name_t mk_client_reply_port(void);
mach_port_name_t mk_client_port(enum mk_kind kind);
kern_return_t mk_client_make_send(mach_port_name_t client_recv);
kern_return_t mk_client_destroy_receive(mach_port_name_t client_recv);
kern_return_t mk_client_dealloc(mach_port_name_t client_name);
mach_msg_return_t mk_client_send(mach_port_name_t dest_client_send,
                                 mach_port_name_t reply_client_recv, const void *msg, size_t size);
mach_msg_return_t mk_client_recv(mach_port_name_t recv_client, void *buf, size_t cap,
                                 size_t *out_size);
void mk_set_client_identity(uid_t euid, pid_t pid);
int mk_client_right_is_dead(mach_port_name_t client_name);
int mk_launchd_name_is_dead(mach_port_name_t launchd_name);
int mk_port_name_is_held(int port_id);
void mk_drop_receive(int port_id);
/* The next `count` attempts to watch a port with kqueue fail with ENOMEM. */
void mk_fail_watches(int count);
/* What kqueue gives back with an event of the port that was watched last. */
uint32_t mk_last_watch(void);
/* The wall clock is set: whoever asked gets one message. How many had asked. */
int mk_set_clock(void);
/* The next request for that message fails. */
void mk_fail_clock_request(void);

#endif
