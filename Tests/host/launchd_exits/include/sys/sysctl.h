/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef MODEL_SYSCTL_H
#define MODEL_SYSCTL_H

#include <stddef.h>
#include <sys/types.h>

#define CTL_KERN 1
#define KERN_PROC 14
#define KERN_PROC_PID 1
#define P_SUGID 0x100

struct kinfo_proc {
    struct {
        int p_flag;
    } kp_proc;
    struct {
        struct {
            short cr_ngroups;
            gid_t cr_groups[16];
        } e_ucred;
    } kp_eproc;
};

int sysctl(int *name, unsigned count, void *old, size_t *old_size, void *new_value, size_t size);
int sysctlbyname(const char *name, void *old, size_t *old_size, void *new_value, size_t size);

#endif
