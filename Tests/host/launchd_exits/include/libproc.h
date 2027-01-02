/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What posix.c uses of Darwin's libproc; posix_check.c answers. */

#ifndef MODEL_LIBPROC_H
#define MODEL_LIBPROC_H

#include <stdint.h>
#include <sys/types.h>

#define PROC_ALL_PIDS 1
#define PROC_PPID_ONLY 6
#define PROC_PIDT_SHORTBSDINFO 13
#define PROC_PIDUNIQIDENTIFIERINFO 17
#define PROC_PIDEXITREASONBASICINFO 25

struct proc_uniqidentifierinfo {
    int32_t p_idversion;
};

struct proc_bsdshortinfo {
    uint32_t pbsi_pid;
};

struct proc_exitreasonbasicinfo {
    uint32_t beri_namespace;
    uint64_t beri_code;
    uint64_t beri_flags;
    uint32_t beri_reason_buf_size;
} __attribute__((packed));

int proc_listpids(uint32_t type, uint32_t typeinfo, void *buffer, int buffersize);
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int buffersize);
int proc_name(int pid, void *buffer, uint32_t buffersize);
int proc_track_dirty(pid_t pid, uint32_t flags);
int proc_get_dirty(pid_t pid, uint32_t *flags);
int proc_terminate(pid_t pid, int *sig);

#endif
