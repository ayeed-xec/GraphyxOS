/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Minimal host Mach ABI used to compile Services/launchd/src/mach.c on Linux
 * against an in-memory kernel model (mach_stub.c). Field order and sizes
 * follow Kernel/xnu/osfmk/mach/message.h, port.h and notify.h for x86_64.
 */

#ifndef LAUNCHD_MACH_STUB_MACH_H
#define LAUNCHD_MACH_STUB_MACH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int kern_return_t;
typedef int boolean_t;
typedef int mach_msg_return_t;
typedef unsigned int mach_msg_bits_t;
typedef unsigned int mach_msg_size_t;
typedef unsigned int mach_msg_id_t;
typedef unsigned int mach_port_t;
typedef unsigned int mach_port_name_t;
typedef unsigned int mach_msg_type_name_t;
typedef unsigned int mach_msg_descriptor_type_t;
typedef unsigned int mach_msg_descriptor_count_t;
typedef unsigned int mach_msg_type_number_t;
typedef unsigned int mach_msg_trailer_type_t;
typedef unsigned int mach_msg_trailer_size_t;
typedef unsigned int mach_msg_option_t;
typedef unsigned int mach_msg_timeout_t;
typedef uint64_t mach_port_context_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef uint32_t mach_port_seqno_t;
typedef uint32_t mach_port_msgcount_t;
typedef uint32_t mach_port_mscount_t;
typedef int mach_port_right_t;
typedef uint32_t mach_port_flags_t;
typedef unsigned int mach_port_type_number_t;

#define TRUE 1
#define FALSE 0

#define KERN_SUCCESS 0
#define KERN_NO_SPACE 3
#define KERN_INVALID_ARGUMENT 4
#define KERN_FAILURE 5
#define KERN_RESOURCE_SHORTAGE 6
#define KERN_INVALID_NAME 15
#define KERN_INVALID_RIGHT 17
#define KERN_INVALID_CAPABILITY 20
#define KERN_NO_ACCESS 23

#define MACH_PORT_NULL ((mach_port_name_t)0)
#define MACH_PORT_DEAD ((mach_port_name_t)0xffffffffu)
#define MACH_PORT_VALID(name) ((name) != MACH_PORT_NULL && (name) != MACH_PORT_DEAD)

#define MACH_PORT_RIGHT_SEND 0
#define MACH_PORT_RIGHT_RECEIVE 1
#define MACH_PORT_RIGHT_SEND_ONCE 2
#define MACH_PORT_RIGHT_PORT_SET 3
#define MACH_PORT_RIGHT_DEAD_NAME 4

#define MACH_MSG_TYPE_MOVE_RECEIVE 16
#define MACH_MSG_TYPE_MOVE_SEND 17
#define MACH_MSG_TYPE_MOVE_SEND_ONCE 18
#define MACH_MSG_TYPE_COPY_SEND 19
#define MACH_MSG_TYPE_MAKE_SEND 20
#define MACH_MSG_TYPE_MAKE_SEND_ONCE 21
#define MACH_MSG_TYPE_COPY_SEND_ONCE 22
#define MACH_MSG_TYPE_DISPOSE_RECEIVE 24
#define MACH_MSG_TYPE_DISPOSE_SEND 25
#define MACH_MSG_TYPE_DISPOSE_SEND_ONCE 26

#define MACH_MSGH_BITS_REMOTE_MASK 0x0000001fu
#define MACH_MSGH_BITS_LOCAL_MASK 0x00001f00u
#define MACH_MSGH_BITS_VOUCHER_MASK 0x001f0000u
#define MACH_MSGH_BITS_COMPLEX 0x80000000u
#define MACH_MSGH_BITS_REMOTE(bits) ((bits) & MACH_MSGH_BITS_REMOTE_MASK)
#define MACH_MSGH_BITS_LOCAL(bits) (((bits) & MACH_MSGH_BITS_LOCAL_MASK) >> 8)
#define MACH_MSGH_BITS_VOUCHER(bits) (((bits) & MACH_MSGH_BITS_VOUCHER_MASK) >> 16)
#define MACH_MSGH_BITS(remote, local) ((remote) | ((local) << 8))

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
    mach_msg_bits_t msgh_bits;
    mach_msg_size_t msgh_size;
    mach_port_t msgh_remote_port;
    mach_port_t msgh_local_port;
    mach_port_name_t msgh_voucher_port;
    mach_msg_id_t msgh_id;
    mach_msg_body_t body;
} mach_msg_base_t;

#define MACH_MSG_PORT_DESCRIPTOR 0
#define MACH_MSG_OOL_DESCRIPTOR 1
#define MACH_MSG_VIRTUAL_COPY 1
#define MACH_MSG_OOL_PORTS_DESCRIPTOR 2
#define MACH_MSG_OOL_VOLATILE_DESCRIPTOR 3
#define MACH_MSG_GUARDED_PORT_DESCRIPTOR 4

typedef struct {
    mach_port_t name;
    unsigned int pad1;
    unsigned int pad2 : 16;
    unsigned int disposition : 8;
    unsigned int type : 8;
} mach_msg_port_descriptor_t;

#pragma pack(push, 4) /* as in <mach/message.h> */
typedef struct {
    void *address;
    unsigned int deallocate : 8;
    unsigned int copy : 8;
    unsigned int pad1 : 8;
    unsigned int type : 8; /* where every kind of descriptor has it */
    mach_msg_size_t size;
} mach_msg_ool_descriptor_t;
#pragma pack(pop)

typedef struct {
    unsigned int type;
    unsigned int pad1;
    unsigned int pad2;
} mach_msg_type_descriptor_t;

typedef struct {
    mach_msg_type_descriptor_t type;
    mach_msg_port_descriptor_t port;
} mach_msg_descriptor_t;

/* MPO options and port types (Kernel/xnu/osfmk/mach/port.h). */
#define MPO_CONTEXT_AS_GUARD 0x0001
#define MPO_QLIMIT 0x0002
#define MPO_INSERT_SEND_RIGHT 0x0010
#define MPO_STRICT 0x0020
#define MPO_IMMOVABLE_RECEIVE 0x0080
#define MPO_FILTER_MSG 0x0100
#define MPO_TG_BLOCK_TRACKING 0x0200
#define MPO_SERVICE_PORT 0x0400
#define MPO_CONNECTION_PORT 0x0800
#define MPO_REPLY_PORT 0x1000
#define MPO_ENFORCE_REPLY_PORT_SEMANTICS 0x2000
#define MPO_WEAK_REPLY_PORT 0x4000
#define MPO_NOTIFICATION_PORT 0x4400

#define MACH_SERVICE_DOMAIN_SYSTEM 0
#define MACH_SERVICE_DOMAIN_PORT 7

#define MACH_PORT_QLIMIT_DEFAULT 5
#define MACH_PORT_QLIMIT_MAX 1024

#define MACH_SERVICE_PORT_INFO_STRING_NAME_MAX_BUF_LEN 255

typedef struct mach_service_port_info {
    char mspi_string_name[MACH_SERVICE_PORT_INFO_STRING_NAME_MAX_BUF_LEN];
    uint8_t mspi_domain_type;
} mach_service_port_info_data_t;
typedef struct mach_service_port_info *mach_service_port_info_t;

typedef struct mach_port_limits {
    mach_port_msgcount_t mpl_qlimit;
} mach_port_limits_t;

typedef struct mach_port_options {
    uint32_t flags;
    mach_port_limits_t mpl;
    union {
        uint64_t reserved[2];
        mach_port_name_t work_interval_port;
        mach_service_port_info_t service_port_info;
        mach_port_name_t service_port_name;
    };
} mach_port_options_t;

#define MACH_PORT_STATUS_COUNT 10
#define MACH_PORT_RECEIVE_STATUS 0
#define MACH_PORT_RECEIVE_STATUS_COUNT 10

struct mach_port_status {
    mach_port_t mps_pset;
    mach_port_seqno_t mps_seqno;
    mach_port_mscount_t mps_mscount;
    mach_port_msgcount_t mps_qlimit;
    mach_port_msgcount_t mps_msgcount;
    mach_port_right_t mps_sorights;
    boolean_t mps_srights;
    boolean_t mps_pdrequest;
    boolean_t mps_nsrequest;
    mach_port_flags_t mps_flags;
};

typedef struct mach_port_status mach_port_status_t;
typedef void *mach_port_info_t;

typedef struct {
    uint32_t val[8];
} audit_token_t;

typedef struct {
    uint32_t val[2];
} security_token_t;

#define MACH_MSG_TRAILER_FORMAT_0 0
#define MACH_RCV_TRAILER_NULL 0
#define MACH_RCV_TRAILER_TYPE(x) (((x) & 0xf) << 28)
#define MACH_RCV_TRAILER_ELEMENTS(x) (((x) & 0xf) << 24)
#define MACH_RCV_TRAILER_AUDIT 0x1
#define MACH_RCV_TRAILER_SENDER 0x2
#define MACH_RCV_TRAILER_NONE 0

#define round_msg(x)                                                                               \
    ((mach_msg_size_t)(((x) + sizeof(mach_msg_size_t) - 1) & ~(sizeof(mach_msg_size_t) - 1)))

typedef struct {
    mach_msg_trailer_type_t msgh_trailer_type;
    mach_msg_trailer_size_t msgh_trailer_size;
} mach_msg_trailer_t;

typedef struct {
    mach_msg_trailer_type_t msgh_trailer_type;
    mach_msg_trailer_size_t msgh_trailer_size;
    mach_port_seqno_t msgh_seqno;
    security_token_t msgh_sender;
    audit_token_t msgh_audit;
} mach_msg_audit_trailer_t;

typedef struct {
    unsigned char mig_vers;
    unsigned char if_vers;
    unsigned char reserved1;
    unsigned char mig_encoding;
    unsigned char int_rep;
    unsigned char char_rep;
    unsigned char float_rep;
    unsigned char reserved2;
} NDR_record_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    kern_return_t RetCode;
} mig_reply_error_t;

#define MACH_NOTIFY_FIRST 64
#define MACH_NOTIFY_PORT_DESTROYED (MACH_NOTIFY_FIRST + 5)
#define MACH_NOTIFY_NO_SENDERS (MACH_NOTIFY_FIRST + 6)
#define MACH_NOTIFY_SEND_ONCE (MACH_NOTIFY_FIRST + 7)
#define MACH_NOTIFY_DEAD_NAME (MACH_NOTIFY_FIRST + 10)

#define MACH_MSG_SUCCESS 0
#define MACH_MSG_OPTION_NONE 0
#define MACH_SEND_MSG 0x00000001
#define MACH_SEND_TIMEOUT 0x00000010
#define MACH_SEND_INTERRUPTED 0x00000040
#define MACH_SEND_INVALID_DATA 0x00000041
#define MACH_SEND_INVALID_DEST 0x00000044
#define MACH_SEND_TIMED_OUT 0x00000048
#define MACH_SEND_INVALID_HEADER 0x0000004a
#define MACH_SEND_INVALID_RIGHT 0x1000000a
#define MACH_SEND_INVALID_TYPE 0x0000004b
#define MACH_SEND_INVALID_REPLY 0x0000004d
#define MACH_SEND_TOO_LARGE 0x0000004f

#define MACH_RCV_MSG 0x00000002
#define MACH_RCV_LARGE 0x00000004
#define MACH_RCV_TIMEOUT 0x00000100
#define MACH_RCV_INTERRUPTED 0x00000400
#define MACH_RCV_TOO_LARGE 0x00001008
#define MACH_RCV_TIMED_OUT 0x00001003
#define MACH_RCV_INVALID_NAME 0x00001002
#define MACH_RCV_INVALID_DATA 0x00001006
#define MACH_RCV_PORT_DIED 0x00001009
#define MACH_MSG_TIMEOUT_NONE 0

#define TASK_BOOTSTRAP_PORT 4
#define TASK_KERNEL_PORT 1

/* Notify message layouts (Kernel/xnu/osfmk/mach/notify.h). */
typedef struct {
    mach_msg_header_t not_header;
    NDR_record_t NDR;
    mach_msg_type_number_t not_count;
} mach_no_senders_notification_t;

typedef struct {
    mach_msg_header_t not_header;
    NDR_record_t NDR;
    mach_port_name_t not_port;
} mach_dead_name_notification_t;

typedef struct {
    mach_msg_header_t not_header;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t port;
} mach_port_destroyed_notification_t;

extern NDR_record_t NDR_record;

mach_port_t mach_task_self(void);

kern_return_t mach_port_construct(mach_port_t task, mach_port_options_t *options,
                                  mach_port_context_t context, mach_port_name_t *name);
kern_return_t mach_port_destruct(mach_port_t task, mach_port_name_t name, int srdelta,
                                 mach_port_context_t guard);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_name_t name);
kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_name_t name, mach_port_right_t right,
                                 int delta);
kern_return_t mach_port_insert_right(mach_port_t task, mach_port_name_t name, mach_port_t poly,
                                     mach_msg_type_name_t polyPoly);
kern_return_t mach_port_extract_right(mach_port_t task, mach_port_name_t name,
                                      mach_msg_type_name_t msgt_name, mach_port_t *poly,
                                      mach_msg_type_name_t *polyPoly);
kern_return_t mach_port_request_notification(mach_port_t task, mach_port_name_t name,
                                             mach_msg_id_t msgid, boolean_t sync,
                                             mach_port_name_t notify,
                                             mach_msg_type_name_t notifyPoly,
                                             mach_port_t *previous);
kern_return_t mach_port_get_attributes(mach_port_t task, mach_port_name_t name, int flavor,
                                       mach_port_info_t info, mach_port_type_number_t *count);
kern_return_t task_set_special_port(mach_port_t task, int which, mach_port_name_t port);
kern_return_t task_get_special_port(mach_port_t task, int which, mach_port_t *port);

/* The flags of mach_msg2 that say what the sender takes the destination for. */
typedef uint64_t mach_msg_option64_t;
#define MACH64_SEND_MSG 0x0000000000000001ull
#define MACH64_SEND_TIMEOUT 0x0000000000000010ull
#define MACH64_SEND_MQ_CALL 0x0000000400000000ull
#define MACH64_SEND_ANY 0x0000000800000000ull
#define MACH_SEND_INVALID_OPTIONS 0x10000013

mach_msg_return_t mach_msg2(void *data, mach_msg_option64_t option, mach_msg_header_t header,
                            mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                            mach_port_t receive_name, uint64_t timeout, uint32_t priority);
mach_msg_return_t mach_msg(mach_msg_header_t *msg, mach_msg_option_t option,
                           mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                           mach_port_t receive_name, mach_msg_timeout_t timeout,
                           mach_port_t notify);
void mach_msg_destroy(mach_msg_header_t *msg);

#define HOST_NOTIFY_CALENDAR_CHANGE 0
#define HOST_CALENDAR_CHANGED_REPLYID 950

mach_port_t mach_host_self(void);
kern_return_t host_request_notification(mach_port_t host, int type, mach_port_t port);

#endif
