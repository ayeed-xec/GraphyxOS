/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host-side layout of Libraries/libxpc/src/bootstrap_protocol.defs, matching
 * the MIG output generated for launchd. Used only by the host Mach tests.
 */

#ifndef _bootstrap_protocol_user_
#define _bootstrap_protocol_user_

#include "bootstrap_protocol_types.h"
#include <mach/mach.h>
#include <stdint.h>

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    service_name_t name;
    uint64_t flags;
} __Request__check_in_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t service;
    NDR_record_t NDR;
    service_name_t name;
    uint64_t flags;
} __Request__register_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    service_name_t name;
    int target;
    uint64_t flags;
} __Request__look_up_t;

typedef struct {
    mach_msg_header_t Head;
} __Request__parent_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    int in_key;
    int out_key;
    int64_t in_value;
} __Request__swap_integer_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    service_name_t name;
} __Request__switch_session_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    service_name_t name;
    bundle_path_t path;
} __Request__look_up_bundle_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    service_name_t name;
} __Request__activate_socket_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t service;
} __Reply__check_in_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    kern_return_t RetCode;
} __Reply__register_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t service;
} __Reply__look_up_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t parent_port;
} __Reply__parent_t;

typedef struct {
    mach_msg_header_t Head;
    NDR_record_t NDR;
    kern_return_t RetCode;
    int64_t out_value;
} __Reply__swap_integer_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t session;
} __Reply__switch_session_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t service;
} __Reply__look_up_bundle_t;

typedef struct {
    mach_msg_header_t Head;
    mach_msg_body_t msgh_body;
    mach_msg_port_descriptor_t sockets[SOCKET_PORTS_MAX];
    NDR_record_t NDR;
    mach_msg_type_number_t socketsCnt;
} __Reply__activate_socket_t;

kern_return_t bootstrap_handle_check_in(mach_port_t bootstrap, mach_port_t *service,
                                        service_name_t name, uint64_t flags);
kern_return_t bootstrap_handle_register(mach_port_t bootstrap, mach_port_t service,
                                        service_name_t name, uint64_t flags);
kern_return_t bootstrap_handle_look_up(mach_port_t bootstrap, mach_port_t *service,
                                       service_name_t name, int target, uint64_t flags);
kern_return_t bootstrap_handle_parent(mach_port_t bootstrap, mach_port_t *parent_port);
kern_return_t bootstrap_handle_swap_integer(mach_port_t bootstrap, int in_key, int out_key,
                                            int64_t in_value, int64_t *out_value);
kern_return_t bootstrap_handle_switch_session(mach_port_t bootstrap, mach_port_t *session,
                                              service_name_t name);
kern_return_t bootstrap_handle_look_up_bundle(mach_port_t bootstrap, mach_port_t *service,
                                              service_name_t name, bundle_path_t path);
kern_return_t bootstrap_handle_activate_socket(mach_port_t bootstrap, service_name_t name,
                                               socket_ports_t sockets,
                                               mach_msg_type_number_t *socketsCnt);

#endif
