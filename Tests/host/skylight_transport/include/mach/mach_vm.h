// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef MACH_MACH_VM_H
#define MACH_MACH_VM_H

#include <mach/mach.h>

#define VM_PURGABLE_GET_STATE 1
typedef struct {
    vm_prot_t protection;
    boolean_t is_submap;
    unsigned char external_pager;
} vm_region_submap_short_info_data_64_t;
typedef integer_t *vm_region_recurse_info_t;
#define VM_REGION_SUBMAP_SHORT_INFO_COUNT_64                                                       \
    ((mach_msg_type_number_t)(sizeof(vm_region_submap_short_info_data_64_t) / sizeof(natural_t)))

kern_return_t mach_vm_map(mach_port_t task, mach_vm_address_t *address, mach_vm_size_t size,
                          uint64_t mask, int flags, mach_port_t object, uint64_t offset,
                          boolean_t copy, vm_prot_t protection, vm_prot_t most,
                          vm_inherit_t inheritance);
kern_return_t mach_vm_deallocate(mach_port_t task, mach_vm_address_t address, mach_vm_size_t size);
kern_return_t mach_vm_region_recurse(mach_port_t task, mach_vm_address_t *address,
                                     mach_vm_size_t *size, natural_t *depth,
                                     vm_region_recurse_info_t info, mach_msg_type_number_t *count);
kern_return_t mach_vm_purgable_control(mach_port_t task, mach_vm_address_t address, int control,
                                       int *state);

#endif
