/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/* Host-test subset of mach/machine.h: the Mach-O ABI types only. */
#ifndef HOST_MACH_MACHINE_H
#define HOST_MACH_MACHINE_H

#include <stdint.h>

typedef int cpu_type_t;
typedef int cpu_subtype_t;

#define CPU_TYPE_I386 7
#define CPU_TYPE_X86 7
#define CPU_TYPE_X86_64 0x01000007
#define CPU_TYPE_POWERPC 10
#define CPU_TYPE_ARM 12
#define CPU_TYPE_POWERPC64 0x01000012
#define CPU_TYPE_ARM64 0x0100000c

#endif
