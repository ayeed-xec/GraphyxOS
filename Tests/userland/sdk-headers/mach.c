// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The headers that reach into libsyscall's: mach.h pulls in the interfaces
// mig writes (task.h, thread_act.h, vm_map.h, ...), unistd.h needs
// gethostuuid.h, and malloc.h needs mach/vm_page_size.h. IOReturn.h is found
// as a framework header, in the IOKit.framework xnu-headers stages. A header mig wrote
// is used here the way a caller uses it, so a prototype that lost its types
// fails the compile.

#include <IOKit/IOReturn.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/vm_page_size.h>
#include <malloc/malloc.h>
#include <os/proc.h>
#include <servers/netname.h>
#include <spawn.h>
#include <unistd.h>

_Static_assert(KERN_SUCCESS == 0 && MACH_PORT_NULL == 0, "the kernel's mach headers");
_Static_assert(sizeof(mach_port_t) == 4 && sizeof(mach_vm_address_t) == 8, "mach types");
_Static_assert(sizeof(posix_spawnattr_t) == 8 && sizeof(uuid_t) == 16, "spawn.h, gethostuuid.h");
_Static_assert(PROC_PIDPATHINFO_MAXSIZE == 4 * 1024, "libproc.h");
_Static_assert(kIOReturnSuccess == KERN_SUCCESS, "IOKit.framework, as the kernel stages it");

int main(void)
{
    mach_vm_address_t address = 0;
    mach_msg_type_number_t count = TASK_BASIC_INFO_64_COUNT;
    task_basic_info_64_data_t info;
    kern_return_t kr =
        mach_vm_allocate(mach_task_self(), &address, vm_page_size, VM_FLAGS_ANYWHERE);
    if (kr == KERN_SUCCESS) {
        kr = task_info(mach_task_self(), TASK_BASIC_INFO_64, (task_info_t)&info, &count);
    }
    return kr == KERN_SUCCESS && getpid() > 0 && malloc_size(NULL) == 0 ? 0 : 1;
}
