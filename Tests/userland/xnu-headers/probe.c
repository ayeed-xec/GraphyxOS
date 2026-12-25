// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Reads only headers that stand on the kernel's own: sys/types.h and the mach
// types need libpthread's and Libc's headers beside them, which the
// components that stage those test.

#include <mach/kern_return.h>
#include <mach/vm_prot.h>
#include <sys/errno.h>
#include <sys/syscall.h>

_Static_assert(SYS_syscall == 0 && SYS_exit == 1 && SYS_write == 4,
               "the first calls keep their numbers");
_Static_assert(SYS_MAXSYSCALL > 500, "the table is the macOS 26 one");
_Static_assert(SYS_invalid == 63, "the number no call has");
_Static_assert(KERN_SUCCESS == 0 && KERN_INVALID_ARGUMENT == 4, "kern_return.h");
_Static_assert(EAGAIN == 35 && ENOSYS == 78, "errno.h is the BSD one");
_Static_assert((VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE) == 7, "vm_prot.h");
