/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What kernelmanagerd uses of Mach, for a host that has none. check.c answers the calls. */
#pragma once

#include <stdint.h>

typedef int kern_return_t;
typedef unsigned int mach_port_t;
typedef mach_port_t host_priv_t;
typedef unsigned int mach_msg_type_number_t;
typedef uintptr_t vm_offset_t;
typedef uint32_t user_log_flags_t;

#define KERN_SUCCESS 0
#define KERN_FAILURE 5

mach_port_t mach_host_self(void);
kern_return_t kext_request(host_priv_t host, user_log_flags_t flags, vm_offset_t request,
                           mach_msg_type_number_t request_size, vm_offset_t *response,
                           mach_msg_type_number_t *response_size, vm_offset_t *log,
                           mach_msg_type_number_t *log_size, kern_return_t *result);
const char *mach_error_string(kern_return_t error);
