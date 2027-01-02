/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What src/posix.c is linked with and setup_check.c never gets to. */

#include "helper.h"
#include "mach.h"
#include "state_program.h"

#include <errno.h>
#include <libproc.h>
#include <sys/sysctl.h>

int posix_spawnattr_setspecialport_np(posix_spawnattr_t *attr, mach_port_name_t port, int which)
{
    (void)attr;
    (void)port;
    (void)which;
    return EINVAL;
}

int sysctl(int *name, unsigned count, void *old, size_t *old_length, void *new, size_t new_length)
{
    (void)name;
    (void)count;
    (void)old;
    (void)old_length;
    (void)new;
    (void)new_length;
    errno = ENOTSUP;
    return -1;
}

int sysctlbyname(const char *name, void *old, size_t *old_length, void *new, size_t new_length)
{
    (void)name;
    return sysctl(NULL, 0, old, old_length, new, new_length);
}

int proc_pidinfo(int pid, int flavor, uint64_t arg, void *buffer, int size)
{
    (void)pid;
    (void)flavor;
    (void)arg;
    (void)buffer;
    (void)size;
    return 0;
}

int state_program_start(int kq, const struct alloc *mem, const struct state_request *request)
{
    (void)kq;
    (void)mem;
    (void)request;
    return ENOTSUP;
}

bool state_program_event(const struct kevent *event)
{
    (void)event;
    return false;
}

bool state_program_reaped(pid_t pid, int status)
{
    (void)pid;
    (void)status;
    return false;
}

int state_program_result(struct state_result *result)
{
    (void)result;
    return 0;
}

void state_program_cancel(void) {}

int mach_init(int kq)
{
    (void)kq;
    return 0;
}

void mach_set_domain(void *ctx, struct endpoint_domain *domain)
{
    (void)ctx;
    (void)domain;
}

void mach_set_log(void *ctx, struct log *log)
{
    (void)ctx;
    (void)log;
}

bool mach_kqueue_event(const struct kevent *ev, uint32_t *woken)
{
    (void)ev;
    (void)woken;
    return false;
}

int mach_port_create(void *ctx, const char *name, uint64_t guard, bootstrap_port_t *service_port,
                     bootstrap_port_t *notify_port)
{
    (void)ctx;
    (void)name;
    (void)guard;
    (void)service_port;
    (void)notify_port;
    return ENOTSUP;
}

int mach_domain_port_create(void *ctx, const char *name, uint64_t scope, bootstrap_port_t *port)
{
    (void)ctx;
    (void)name;
    (void)scope;
    (void)port;
    return ENOTSUP;
}

uint32_t mach_domain_port_name(bootstrap_port_t port)
{
    return port;
}

void mach_control_attach(void *ctx,
                         void (*handle)(void *handler, const struct control_request *request),
                         void *handler)
{
    (void)ctx;
    (void)handle;
    (void)handler;
}

int mach_control_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length)
{
    (void)ctx;
    (void)reply;
    (void)bytes;
    (void)length;
    return 0;
}

int mach_port_notify_create(void *ctx, uint64_t guard, bootstrap_port_t *notify_port)
{
    (void)ctx;
    (void)guard;
    (void)notify_port;
    return ENOTSUP;
}

int mach_port_arm_check_in(void *ctx, bootstrap_port_t port, bool no_senders)
{
    (void)ctx;
    (void)port;
    (void)no_senders;
    return ENOTSUP;
}

int mach_port_arm_dead_name(void *ctx, bootstrap_port_t send, bootstrap_port_t notify_port)
{
    (void)ctx;
    (void)send;
    (void)notify_port;
    return ENOTSUP;
}

int mach_port_copy_send(void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send)
{
    (void)ctx;
    (void)port;
    (void)out_send;
    return ENOTSUP;
}

void mach_port_release_send(void *ctx, bootstrap_port_t send)
{
    (void)ctx;
    (void)send;
}

void mach_port_release(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    (void)port;
}

void mach_port_notify_release(void *ctx, bootstrap_port_t notify_port)
{
    (void)ctx;
    (void)notify_port;
}

int mach_port_has_messages(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    (void)port;
    return 0;
}

uint32_t mach_port_send_count(void *ctx, bootstrap_port_t port)
{
    (void)ctx;
    (void)port;
    return 0;
}

int mach_port_service_name(void *ctx, bootstrap_port_t port, char *name, size_t cap)
{
    (void)ctx;
    (void)port;
    (void)name;
    (void)cap;
    return ENOTSUP;
}

int mach_next_bootstrap_event(void *ctx, struct bootstrap_event *event)
{
    (void)ctx;
    (void)event;
    return 0;
}

bool mach_clock_changed(void *ctx)
{
    (void)ctx;
    return false;
}

int mach_descriptor_port(void *ctx, int descriptor, bootstrap_port_t *port)
{
    (void)ctx;
    (void)descriptor;
    (void)port;
    return ENOTSUP;
}

int helper_start(int kq, const struct alloc *mem, const char *name, uid_t uid, int *channel,
                 pid_t *pid)
{
    (void)kq;
    (void)mem;
    (void)name;
    (void)uid;
    (void)channel;
    (void)pid;
    return ENOTSUP;
}

bool helper_event(const struct kevent *event)
{
    (void)event;
    return false;
}

int helper_send(void *ctx, int channel, const void *bytes, size_t length, size_t *sent)
{
    (void)ctx;
    (void)channel;
    (void)bytes;
    (void)length;
    (void)sent;
    return ENOTSUP;
}

int helper_receive(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                   int *descriptors, size_t *count)
{
    (void)ctx;
    (void)channel;
    (void)bytes;
    (void)cap;
    (void)length;
    (void)descriptors;
    (void)count;
    return ENOTSUP;
}

void helper_close(void *ctx, int channel)
{
    (void)ctx;
    (void)channel;
}

int helper_next_ready(void *ctx, int *channel)
{
    (void)ctx;
    (void)channel;
    return 0;
}

int coalition_terminate(uint64_t id, uint32_t flags)
{
    (void)id;
    (void)flags;
    errno = ENOTSUP;
    return -1;
}

int coalition_reap(uint64_t id, uint32_t flags)
{
    (void)id;
    (void)flags;
    errno = ENOTSUP;
    return -1;
}

/* Takes the place of the host's reboot(2), which no test may call. */
int reboot(int how)
{
    (void)how;
    errno = ENOTSUP;
    return -1;
}

int proc_name(int pid, void *buffer, uint32_t size)
{
    (void)pid;
    (void)buffer;
    (void)size;
    errno = ENOTSUP;
    return 0;
}

int proc_listpids(uint32_t type, uint32_t info, void *buffer, int size)
{
    (void)type;
    (void)info;
    (void)buffer;
    (void)size;
    errno = ENOSYS;
    return -1;
}

int proc_terminate(pid_t pid, int *sig)
{
    (void)pid;
    (void)sig;
    return ENOTSUP;
}

int proc_get_dirty(pid_t pid, uint32_t *flags)
{
    (void)pid;
    (void)flags;
    return ENOTSUP;
}
