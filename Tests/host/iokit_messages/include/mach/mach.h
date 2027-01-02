// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The part of Mach that a reader of messages and a data queue use, for a Linux host. ports.c
// counts what is done to each port.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define __kernel_ptr_semantics
#define TRUE 1
#define FALSE 0

typedef int kern_return_t;
typedef uint32_t natural_t;
typedef int boolean_t;
typedef uintptr_t vm_size_t;
typedef uint32_t mach_port_t;
typedef uint32_t mach_port_urefs_t;
typedef uint32_t mach_msg_size_t;
typedef uint32_t mach_msg_bits_t;
typedef int32_t mach_msg_id_t;
typedef natural_t mach_msg_type_number_t;
typedef natural_t *mach_port_info_t;
typedef uint64_t io_user_reference_t;

#pragma pack(push, 4)
typedef struct {
    mach_msg_bits_t msgh_bits;
    mach_msg_size_t msgh_size;
    mach_port_t msgh_remote_port;
    mach_port_t msgh_local_port;
    mach_port_t msgh_voucher_port;
    mach_msg_id_t msgh_id;
} mach_msg_header_t;
typedef struct {
    mach_msg_size_t msgh_descriptor_count;
} mach_msg_body_t;
typedef struct {
    mach_port_t name;
    mach_msg_size_t pad1;
    unsigned int pad2 : 16;
    unsigned int disposition : 8;
    unsigned int type : 8;
} mach_msg_port_descriptor_t;
typedef struct {
    uint32_t msgh_trailer_type;
    mach_msg_size_t msgh_trailer_size;
} mach_msg_trailer_t;
#pragma pack(pop)
typedef struct {
    natural_t mpl_qlimit;
} mach_port_limits_t;

enum {
    MACH_PORT_NULL = 0,
    KERN_SUCCESS = 0,
    KERN_INVALID_NAME = 15,
    MACH_MSG_SUCCESS = 0,
    MACH_SEND_INVALID_DEST = 0x10000003,
    MACH_SEND_TIMED_OUT = 0x10000004,
    MACH_SEND_MSG = 1,
    MACH_RCV_MSG = 2,
    MACH_SEND_TIMEOUT = 0x10,
    MACH_MSG_TIMEOUT_NONE = 0,
    MACH_MSG_PORT_DESCRIPTOR = 0,
    MACH_MSG_TYPE_MOVE_SEND = 17,
    MACH_MSG_TYPE_MOVE_SEND_ONCE = 18,
    MACH_MSG_TYPE_COPY_SEND = 19,
    MACH_PORT_RIGHT_SEND = 0,
    MACH_PORT_RIGHT_RECEIVE = 1,
    MACH_PORT_LIMITS_INFO = 1,
    MACH_PORT_LIMITS_INFO_COUNT = 1,
};
#define MACH_MSGH_BITS_COMPLEX 0x80000000u
#define MACH_MSGH_BITS(remote, local) ((mach_msg_bits_t)((remote) | ((local) << 8)))
#define MACH_MSGH_BITS_LOCAL(bits) (((bits) >> 8) & 0x1f)
#define MACH_PORT_VALID(name) ((name) != MACH_PORT_NULL && (name) != ~0u)

mach_port_t mach_task_self(void);
kern_return_t mach_port_get_refs(mach_port_t task, mach_port_t name, int right,
                                 mach_port_urefs_t *refs);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name);
kern_return_t mach_port_allocate(mach_port_t task, int right, mach_port_t *name);
kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, int right, int delta);
kern_return_t mach_port_get_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t *count);
kern_return_t mach_port_set_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t count);
void mach_msg_destroy(mach_msg_header_t *msg);
kern_return_t mach_msg(mach_msg_header_t *msg, int option, mach_msg_size_t send,
                       mach_msg_size_t receive, mach_port_t name, natural_t timeout,
                       mach_port_t notify);

// What the tests set and read.
enum { PORTS = 8 };
extern int port_refs[PORTS]; // what the task holds of each name
extern mach_msg_header_t last_sent;
extern mach_msg_size_t last_sent_size;
extern int sends;
