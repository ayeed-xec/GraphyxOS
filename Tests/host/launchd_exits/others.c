/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What posix.c and spawn.c call in the rest of launchd. The tests of these files are elsewhere;
 * here a call that a test does not expect ends the program.
 */

#include "others.h"
#include "environment.h"
#include "helper.h"
#include "launchd.h"
#include "mach.h"
#include "state_file.h"
#include "state_program.h"
#include "transaction.h"

#include <errno.h>
#include <stdlib.h>

#define UNEXPECTED(name, result, ...)                                                              \
    result name(__VA_ARGS__)                                                                       \
    {                                                                                              \
        abort();                                                                                   \
    }

struct state_files {
    int unused;
};
const struct state_files state_files_system;
struct others others;

int mach_init(int kq)
{
    (void)kq;
    return 0;
}

void mach_set_log(void *ctx, struct log *log)
{
    (void)ctx;
    others.mach_log = log;
}

uint32_t mach_domain_port_name(bootstrap_port_t port)
{
    (void)port;
    return 0;
}

bool mach_kqueue_event(const struct kevent *ev, uint32_t *woken)
{
    (void)ev;
    (void)woken;
    return false;
}

bool helper_event(const struct kevent *event)
{
    (void)event;
    return false;
}

bool state_program_event(const struct kevent *event)
{
    (void)event;
    return false;
}

bool state_program_reaped(pid_t pid, int status)
{
    (void)status;
    return pid == others.state_program;
}

uint32_t transaction_track_flags(const struct transaction_def *def)
{
    return def->enabled ? 1 : 0;
}

#pragma GCC diagnostic ignored "-Wunused-parameter"

UNEXPECTED(helper_start, int, int kq, const struct alloc *mem, const char *name, uid_t uid,
           int *channel, pid_t *pid)
UNEXPECTED(helper_send, int, void *ctx, int channel, const void *bytes, size_t length, size_t *sent)
UNEXPECTED(helper_receive, int, void *ctx, int channel, void *bytes, size_t cap, size_t *length,
           int *descriptors, size_t *count)
UNEXPECTED(helper_close, void, void *ctx, int channel)
UNEXPECTED(helper_next_ready, int, void *ctx, int *channel)
UNEXPECTED(mach_set_domain, void, void *ctx, struct endpoint_domain *domain)
UNEXPECTED(mach_clock_changed, bool, void *ctx)
UNEXPECTED(mach_descriptor_port, int, void *ctx, int descriptor, bootstrap_port_t *port)
UNEXPECTED(mach_port_create, int, void *ctx, const char *name, uint64_t guard,
           bootstrap_port_t *service_port, bootstrap_port_t *notify_port)
UNEXPECTED(mach_domain_port_create, int, void *ctx, const char *name, uint64_t scope,
           bootstrap_port_t *port)
UNEXPECTED(mach_control_attach, void, void *ctx,
           void (*handle)(void *handler, const struct control_request *request), void *handler)
UNEXPECTED(mach_control_reply, void, void *ctx, uint64_t reply, const unsigned char *bytes,
           size_t length)
UNEXPECTED(mach_port_notify_create, int, void *ctx, uint64_t guard, bootstrap_port_t *notify_port)
UNEXPECTED(mach_port_arm_check_in, int, void *ctx, bootstrap_port_t port, bool no_senders)
UNEXPECTED(mach_port_arm_dead_name, int, void *ctx, bootstrap_port_t send,
           bootstrap_port_t notify_port)
UNEXPECTED(mach_port_copy_send, int, void *ctx, bootstrap_port_t port, bootstrap_port_t *out_send)
UNEXPECTED(mach_port_release_send, void, void *ctx, bootstrap_port_t send)
UNEXPECTED(mach_port_release, void, void *ctx, bootstrap_port_t port)
UNEXPECTED(mach_port_notify_release, void, void *ctx, bootstrap_port_t notify_port)
UNEXPECTED(mach_port_has_messages, int, void *ctx, bootstrap_port_t port)
UNEXPECTED(mach_port_send_count, uint32_t, void *ctx, bootstrap_port_t port)
UNEXPECTED(mach_port_service_name, int, void *ctx, bootstrap_port_t port, char *name, size_t cap)
UNEXPECTED(mach_next_bootstrap_event, int, void *ctx, struct bootstrap_event *event)
UNEXPECTED(state_file_read, int, const struct state_files *files, int directory, const char *name,
           size_t cap, unsigned char **bytes, size_t *length)
UNEXPECTED(state_program_start, int, int kq, const struct alloc *mem,
           const struct state_request *request)
UNEXPECTED(state_program_result, int, struct state_result *result)
UNEXPECTED(state_program_cancel, void, void)
