/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The part of <mach/mach.h> that libxpc uses, for a host with no Mach. The
 * values and layouts are the documented ones; mach.c implements the calls.
 */

#ifndef MACH_MACH_H
#define MACH_MACH_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t mach_port_t;
typedef uint32_t mach_port_name_t;
typedef uint32_t mach_port_right_t;
typedef uint32_t mach_port_type_t;
typedef uint32_t mach_port_mscount_t;
typedef uint32_t mach_msg_bits_t;
typedef uint32_t mach_msg_size_t;
typedef int32_t mach_msg_id_t;
typedef int32_t mach_msg_option_t;
typedef uint32_t mach_msg_timeout_t;
typedef uint32_t mach_msg_type_name_t;
typedef uint32_t mach_msg_type_number_t;
typedef int kern_return_t;
typedef int mach_msg_return_t;
typedef int boolean_t;
typedef int *mach_port_info_t;
typedef uintptr_t vm_address_t;
typedef size_t vm_size_t;

#define TRUE 1
#define FALSE 0

#define MACH_PORT_NULL 0u
#define MACH_PORT_DEAD 0xffffffffu
#define MACH_PORT_VALID(name) ((name) != MACH_PORT_NULL && (name) != MACH_PORT_DEAD)

#define KERN_SUCCESS 0
#define KERN_INVALID_ARGUMENT 4
#define KERN_FAILURE 5
#define KERN_INVALID_NAME 15
#define KERN_INVALID_RIGHT 17
#define KERN_INVALID_VALUE 18

#define MACH_PORT_RIGHT_SEND 0u
#define MACH_PORT_RIGHT_RECEIVE 1u
#define MACH_PORT_RIGHT_PORT_SET 3u

#define MACH_PORT_LIMITS_INFO 1
#define MACH_PORT_LIMITS_INFO_COUNT 1u
#define MACH_PORT_QLIMIT_LARGE 1024u
typedef struct {
    uint32_t mpl_qlimit;
} mach_port_limits_t;

#define MACH_MSG_TYPE_MOVE_RECEIVE 16u
#define MACH_MSG_TYPE_MOVE_SEND 17u
#define MACH_MSG_TYPE_MOVE_SEND_ONCE 18u
#define MACH_MSG_TYPE_COPY_SEND 19u
#define MACH_MSG_TYPE_MAKE_SEND 20u
#define MACH_MSG_TYPE_MAKE_SEND_ONCE 21u
#define MACH_MSG_TYPE_PORT_RECEIVE MACH_MSG_TYPE_MOVE_RECEIVE
#define MACH_MSG_TYPE_PORT_SEND MACH_MSG_TYPE_MOVE_SEND
#define MACH_MSG_TYPE_PORT_SEND_ONCE MACH_MSG_TYPE_MOVE_SEND_ONCE

#define MACH_MSGH_BITS(remote, local) ((remote) | ((local) << 8))
#define MACH_MSGH_BITS_REMOTE(bits) ((bits) & 0x1fu)
#define MACH_MSGH_BITS_LOCAL(bits) (((bits) >> 8) & 0x1fu)
#define MACH_MSGH_BITS_COMPLEX 0x80000000u

#pragma pack(push, 4)
typedef struct {
    mach_msg_bits_t msgh_bits;
    mach_msg_size_t msgh_size;
    mach_port_t msgh_remote_port;
    mach_port_t msgh_local_port;
    mach_port_name_t msgh_voucher_port;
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
    void *address;
    unsigned int deallocate : 8;
    unsigned int copy : 8;
    unsigned int pad1 : 8;
    unsigned int type : 8;
    mach_msg_size_t size;
} mach_msg_ool_descriptor_t;

typedef struct {
    uint32_t val[2];
} security_token_t;
typedef struct {
    uint32_t val[8];
} audit_token_t;
#define INVALID_AUDIT_TOKEN_VALUE                                                                  \
    {                                                                                              \
        {                                                                                          \
            UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,    \
                UINT32_MAX                                                                         \
        }                                                                                          \
    }

typedef struct {
    uint32_t msgh_trailer_type;
    uint32_t msgh_trailer_size;
    uint32_t msgh_seqno;
    security_token_t msgh_sender;
    audit_token_t msgh_audit;
} mach_msg_audit_trailer_t;
#pragma pack(pop)

_Static_assert(sizeof(mach_msg_header_t) == 24, "header");
_Static_assert(sizeof(mach_msg_port_descriptor_t) == 12, "port descriptor");
_Static_assert(sizeof(mach_msg_ool_descriptor_t) == 16, "out-of-line descriptor");
_Static_assert(sizeof(mach_msg_audit_trailer_t) == 52, "audit trailer");

#define MACH_MSG_PORT_DESCRIPTOR 0u
#define MACH_MSG_OOL_DESCRIPTOR 1u
#define MACH_MSG_VIRTUAL_COPY 1u

#define MACH_MSG_TIMEOUT_NONE 0u
#define MACH_SEND_MSG 0x1
#define MACH_RCV_MSG 0x2
#define MACH_SEND_TIMEOUT 0x10
#define MACH_RCV_TIMEOUT 0x100
#define MACH_MSG_TRAILER_FORMAT_0 0u
#define MACH_RCV_TRAILER_AUDIT 3
#define MACH_RCV_TRAILER_TYPE(x) (((x) & 0xf) << 28)
#define MACH_RCV_TRAILER_ELEMENTS(x) (((x) & 0xf) << 24)

#define MACH_MSG_SUCCESS 0
#define MACH_SEND_INVALID_DEST 0x10000003
#define MACH_SEND_TIMED_OUT 0x10000004
#define MACH_SEND_INVALID_REPLY 0x10000009
#define MACH_SEND_INVALID_RIGHT 0x1000000a
#define MACH_SEND_NO_BUFFER 0x1000000d
#define MACH_RCV_INVALID_NAME 0x10004002
#define MACH_RCV_TIMED_OUT 0x10004003
#define MACH_RCV_TOO_LARGE 0x10004004
#define MACH_RCV_INTERRUPTED 0x10004005
#define MACH_RCV_PORT_CHANGED 0x10004006
#define MACH_RCV_PORT_DIED 0x10004009
#define MACH_RCV_IN_SET 0x1000400a

#define MACH_PORT_TYPE_SEND (1u << 16)
#define MACH_PORT_TYPE_RECEIVE (1u << 17)
#define MACH_PORT_TYPE_SEND_ONCE (1u << 18)
#define MACH_PORT_TYPE_DEAD_NAME (1u << 20)

mach_port_t mach_task_self(void);
kern_return_t mach_port_insert_member(mach_port_t task, mach_port_t name, mach_port_t set);
kern_return_t mach_port_type(mach_port_t task, mach_port_t name, mach_port_type_t *type);
kern_return_t mach_port_allocate(mach_port_t task, mach_port_right_t right, mach_port_t *name);
kern_return_t mach_port_insert_right(mach_port_t task, mach_port_t name, mach_port_t right,
                                     mach_msg_type_name_t type);
kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, mach_port_right_t right,
                                 int delta);
kern_return_t task_set_bootstrap_port(mach_port_t task, mach_port_t port);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name);
kern_return_t mach_port_destroy(mach_port_t task, mach_port_t name);
kern_return_t mach_port_set_attributes(mach_port_t task, mach_port_t name, int flavor,
                                       mach_port_info_t info, mach_msg_type_number_t count);
kern_return_t mach_port_request_notification(mach_port_t task, mach_port_t name, mach_msg_id_t id,
                                             mach_port_mscount_t sync, mach_port_t notify,
                                             mach_msg_type_name_t type, mach_port_t *previous);
kern_return_t vm_deallocate(mach_port_t task, vm_address_t address, vm_size_t size);
mach_msg_return_t mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                           mach_port_t receive_name, mach_msg_timeout_t timeout,
                           mach_port_t notify);
void mach_msg_destroy(mach_msg_header_t *message);

#endif
