// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Of the kernel the queue sees only these two calls; memory.c answers them.
#pragma once
#include <IOKit/IOReturn.h>
#include <mach/mach.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define __OS_ENUM_ATTR
#define __unused __attribute__((unused))
#define KERN_SUCCESS 0

typedef mach_port_t io_connect_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef char io_struct_inband_t[4096];

kern_return_t io_connect_map_shared_memory(io_connect_t connection, uint32_t type, mach_port_t task,
                                           mach_vm_address_t *address, mach_vm_size_t *size,
                                           uint32_t flags, char *property, char *output,
                                           mach_msg_type_number_t *output_count);
kern_return_t IOConnectUnmapMemory(io_connect_t connection, uint32_t type, mach_port_t task,
                                   mach_vm_address_t address);
