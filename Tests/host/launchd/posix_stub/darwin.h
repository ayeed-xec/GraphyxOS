/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What src/posix.c uses of Darwin and Linux does not have. setup_check.c is the
 * kernel behind it: kqueues, and processes that exist only as numbers.
 */

#ifndef POSIX_STUB_DARWIN_H
#define POSIX_STUB_DARWIN_H

#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

/* mach */
typedef uint32_t mach_port_name_t;
#define MACH_PORT_NULL 0u
#define TASK_BOOTSTRAP_PORT 4

/* sys/event.h */
/* The console of a test: a pipe that the test reads, or not. */
extern const char *test_console_device;
#define CONSOLE_DEVICE test_console_device

#define EVFILT_READ (-1)
#define EVFILT_WRITE (-2)
#define EVFILT_PROC (-5)
#define EVFILT_SIGNAL (-6)
#define EVFILT_MACHPORT (-8)
#define EVFILT_FS (-9)
#define EV_ADD 0x0001
#define EV_DELETE 0x0002
#define EV_ENABLE 0x0004
#define EV_ONESHOT 0x0010
#define EV_CLEAR 0x0020
#define NOTE_EXIT 0x80000000u
#define NOTE_EXEC 0x20000000u

struct kevent {
    uintptr_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    intptr_t data;
    void *udata;
};

#define EV_SET(kevp, a, b, c, d, e, f)                                                             \
    do {                                                                                           \
        (kevp)->ident = (a);                                                                       \
        (kevp)->filter = (b);                                                                      \
        (kevp)->flags = (c);                                                                       \
        (kevp)->fflags = (d);                                                                      \
        (kevp)->data = (e);                                                                        \
        (kevp)->udata = (f);                                                                       \
    } while (0)

int kqueue(void);
int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout);

/* sys/mount.h and time.h */
#define VQ_MOUNT 0x0008
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC

/* sys/socket.h: an option that Linux takes and that changes nothing here. */
#define SO_NOSIGPIPE SO_KEEPALIVE

/* spawn_private.h */
int posix_spawnattr_setprocesstype_np(posix_spawnattr_t *attr, int type);
int posix_spawnattr_setcoalition_np(const posix_spawnattr_t *attr, uint64_t id, int type, int role);
int posix_spawnattr_setspecialport_np(posix_spawnattr_t *attr, mach_port_name_t port, int which);

/* sys/coalition.h */
#define COALITION_TYPE_RESOURCE 0
#define COALITION_TASKROLE_NONE (-1)
#define COALITION_CREATE_FLAGS_SET_TYPE(flags, type) ((flags) |= (uint32_t)(type) << 4)
int coalition_create(uint64_t *id, uint32_t flags);
int coalition_terminate(uint64_t id, uint32_t flags);
int coalition_reap(uint64_t id, uint32_t flags);

/* sys/reboot.h: the test must never reach the host's own. */
#define RB_AUTOBOOT 0
#define RB_NOSYNC 0x04
#define RB_HALT 0x08
#define RB_QUICK 0x400
int reboot(int how);

/* sys/sysctl.h and libproc.h: only the clients of XPC services need these. */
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

#define PROC_PIDUNIQIDENTIFIERINFO 17

struct proc_uniqidentifierinfo {
    int32_t p_idversion;
};

int sysctl(int *name, unsigned count, void *old, size_t *old_length, void *new, size_t new_length);
int sysctlbyname(const char *name, void *old, size_t *old_length, void *new, size_t new_length);
int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int size);

/* libproc.h: what the shutdown asks about processes. */
#define PROC_PIDT_SHORTBSDINFO 13
#define PROC_ALL_PIDS 1
#define PROC_PPID_ONLY 6

struct proc_bsdshortinfo {
    uint32_t pbsi_pid;
};

#define PROC_PIDEXITREASONBASICINFO 25

struct proc_exitreasonbasicinfo {
    uint32_t beri_namespace;
    uint64_t beri_code;
};

int proc_terminate(pid_t pid, int *sig);
int proc_get_dirty(pid_t pid, uint32_t *flags);
int proc_name(int pid, void *buffer, uint32_t size);
int proc_listpids(uint32_t type, uint32_t info, void *buffer, int size);

#endif
