// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The part of <mach/mach.h> and what it includes that SkyLight's transport uses, for a host
// without Mach. Values and layouts are the documented ones; kernel.c implements the calls.

#ifndef MACH_MACH_H
#define MACH_MACH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t natural_t;
typedef int32_t integer_t;
typedef int kern_return_t;
typedef int boolean_t;
#define TRUE 1
#define FALSE 0
#define KERN_SUCCESS 0
#define KERN_INVALID_ADDRESS 1
#define KERN_NO_SPACE 3
#define KERN_INVALID_ARGUMENT 4
#define KERN_FAILURE 5
#define KERN_RESOURCE_SHORTAGE 6
#define KERN_INVALID_NAME 15
#define KERN_INVALID_RIGHT 17
#define KERN_INVALID_VALUE 18
#define KERN_INVALID_CAPABILITY 20

// ---- ports ----

typedef natural_t mach_port_t;
typedef natural_t mach_port_name_t;
typedef natural_t mach_port_right_t;
typedef natural_t mach_port_type_t;
typedef natural_t mach_port_urefs_t;
typedef integer_t mach_port_delta_t;
typedef natural_t mach_port_mscount_t;
typedef uint64_t mach_port_context_t;

#define MACH_PORT_NULL 0u
#define MACH_PORT_DEAD 0xffffffffu
#define MACH_PORT_VALID(name) ((name) != MACH_PORT_NULL && (name) != MACH_PORT_DEAD)

#define MACH_PORT_RIGHT_SEND 0u
#define MACH_PORT_RIGHT_RECEIVE 1u
#define MACH_PORT_RIGHT_SEND_ONCE 2u
#define MACH_PORT_RIGHT_PORT_SET 3u
#define MACH_PORT_RIGHT_DEAD_NAME 4u

#define MACH_PORT_TYPE(right) ((mach_port_type_t)1 << ((right) + 16u))
#define MACH_PORT_TYPE_SEND MACH_PORT_TYPE(MACH_PORT_RIGHT_SEND)
#define MACH_PORT_TYPE_RECEIVE MACH_PORT_TYPE(MACH_PORT_RIGHT_RECEIVE)
#define MACH_PORT_TYPE_SEND_ONCE MACH_PORT_TYPE(MACH_PORT_RIGHT_SEND_ONCE)
#define MACH_PORT_TYPE_PORT_SET MACH_PORT_TYPE(MACH_PORT_RIGHT_PORT_SET)
#define MACH_PORT_TYPE_DEAD_NAME MACH_PORT_TYPE(MACH_PORT_RIGHT_DEAD_NAME)
#define MACH_PORT_TYPE_ALL_RIGHTS 0x1f0000u
#define MACH_PORT_TYPE_SPREQUEST 0x40000000u
#define MACH_PORT_TYPE_DNREQUEST 0x80000000u

#define MPO_CONTEXT_AS_GUARD 0x01u
#define MPO_QLIMIT 0x02u
#define MPO_INSERT_SEND_RIGHT 0x10u
typedef struct {
    natural_t mpl_qlimit;
} mach_port_limits_t;
typedef struct {
    uint32_t flags;
    mach_port_limits_t mpl;
    uint64_t reserved[2];
} mach_port_options_t;

mach_port_t mach_task_self(void);
kern_return_t mach_port_allocate(mach_port_t task, mach_port_right_t right, mach_port_name_t *name);
kern_return_t mach_port_construct(mach_port_t task, mach_port_options_t *options,
                                  mach_port_context_t context, mach_port_name_t *name);
kern_return_t mach_port_destruct(mach_port_t task, mach_port_name_t name, mach_port_delta_t send,
                                 mach_port_context_t guard);
kern_return_t mach_port_insert_right(mach_port_t task, mach_port_name_t name, mach_port_t right,
                                     natural_t type);
kern_return_t mach_port_insert_member(mach_port_t task, mach_port_name_t name,
                                      mach_port_name_t set);
kern_return_t mach_port_extract_member(mach_port_t task, mach_port_name_t name,
                                       mach_port_name_t set);
kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 mach_port_delta_t delta);
kern_return_t mach_port_get_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 mach_port_urefs_t *refs);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_name_t name);
kern_return_t mach_port_type(mach_port_t task, mach_port_name_t name, mach_port_type_t *type);
kern_return_t mach_port_kobject(mach_port_t task, mach_port_name_t name, natural_t *type,
                                uint64_t *address);
kern_return_t mach_port_request_notification(mach_port_t task, mach_port_name_t name, int32_t id,
                                             mach_port_mscount_t sync, mach_port_t notify,
                                             natural_t type, mach_port_t *previous);

// ---- messages ----

typedef uint32_t mach_msg_bits_t;
typedef natural_t mach_msg_size_t;
typedef int32_t mach_msg_id_t;
typedef int32_t mach_msg_option_t;
typedef natural_t mach_msg_timeout_t;
typedef natural_t mach_msg_type_number_t;
typedef kern_return_t mach_msg_return_t;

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
#define MAX_TRAILER_SIZE 68u
#define round_msg(x) (((mach_msg_size_t)(x) + 3u) & ~3u)

#define MACH_MSG_PORT_DESCRIPTOR 0u
#define MACH_MSG_OOL_DESCRIPTOR 1u

#define MACH_SEND_MSG 0x1
#define MACH_RCV_MSG 0x2
#define MACH_RCV_LARGE 0x4
#define MACH_RCV_LARGE_IDENTITY 0x8
#define MACH_SEND_TIMEOUT 0x10
#define MACH_SEND_NOTIFY 0x20
#define MACH_RCV_TIMEOUT 0x100
#define MACH_MSG_TRAILER_FORMAT_0 0u
#define MACH_RCV_TRAILER_AUDIT 3
#define MACH_RCV_TRAILER_TYPE(x) (((x) & 0xf) << 28)
#define MACH_RCV_TRAILER_ELEMENTS(x) (((x) & 0xf) << 24)

#define MACH_MSG_SUCCESS 0
#define MACH_MSG_MASK 0x3e00
#define MACH_SEND_INVALID_DATA 0x10000002
#define MACH_SEND_INVALID_DEST 0x10000003
#define MACH_SEND_MSG_TOO_SMALL 0x10000008
#define MACH_SEND_TIMED_OUT 0x10000004
#define MACH_SEND_INVALID_RIGHT 0x1000000a
#define MACH_SEND_NO_BUFFER 0x1000000d
#define MACH_RCV_INVALID_NAME 0x10004002
#define MACH_RCV_TIMED_OUT 0x10004003
#define MACH_RCV_TOO_LARGE 0x10004004
#define MACH_RCV_HEADER_ERROR 0x1000400b
#define MACH_RCV_BODY_ERROR 0x1000400c

mach_msg_return_t mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_size,
                           mach_port_name_t receive_name, mach_msg_timeout_t timeout,
                           mach_port_name_t notify);
void mach_msg_destroy(mach_msg_header_t *message);

// ---- memory ----

typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef uint64_t memory_object_size_t;
typedef uint64_t memory_object_offset_t;
typedef int vm_prot_t;
typedef unsigned int vm_inherit_t;
#define VM_PROT_READ 1
#define VM_PROT_WRITE 2
#define VM_INHERIT_NONE 2u
#define VM_FLAGS_ANYWHERE 1
#define MAP_MEM_NOOP 0
#define MAP_MEM_ONLY 0x10000
#define MAP_MEM_NAMED_CREATE 0x20000
extern uint64_t vm_page_size;
#define mach_vm_round_page(x) (((mach_vm_size_t)(x) + vm_page_size - 1) & ~(vm_page_size - 1))
kern_return_t mach_make_memory_entry_64(mach_port_t task, memory_object_size_t *size,
                                        memory_object_offset_t offset, vm_prot_t permission,
                                        mach_port_t *entry, mach_port_t parent);

#endif
