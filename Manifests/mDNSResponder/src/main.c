/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * mDNSResponder: takes the socket of launchd, starts Apple's core and client server over
 * the platform layer, and runs until it is told to end (Docs/spec/name-lookup.md).
 */

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "hosts.h"
#include "loop.h"
#include "platform.h"
#include "settings.h"
#include "system.h"
#include "uDNS.h"
#include "uds_daemon.h"

enum { CACHE_PART = 500, CACHE_MOST = 65536 }; /* records (ADR-1191) */

static bool ending;

/* ---- what the core tells ---- */

static void grow_cache(mDNS *m)
{
    static size_t room = CACHE_PART;
    CacheEntity *more;

    if (room + CACHE_PART > CACHE_MOST)
        return; /* it uses the oldest again */
    more = malloc(CACHE_PART * sizeof(*more));
    if (more == NULL)
        return;
    room += CACHE_PART;
    mDNS_GrowCache(m, more, CACHE_PART);
}

static void core_says(mDNS *m, mStatus what)
{
    if (what == mStatus_GrowCache)
        grow_cache(m);
    else if (what == mStatus_ConfigChanged)
        udsserver_handle_configchange(m);
    else if (what == mStatus_NameConflict)
        LogMsg("another machine has the name %#s.local", m->hostlabel.c);
}

/* A new name after a conflict is not written anywhere (ADR-1186). */
void RecordUpdatedNiceLabel(mDNSs32 delay)
{
    (void)delay;
}

/* ---- signals ---- */

/* The state, as lines in the log. */
static void tell_state(void)
{
    FILE *file = tmpfile();
    char line[1024];

    if (file == NULL)
        return;
    udsserver_info_dump_to_fd(fileno(file));
    rewind(file);
    while (fgets(line, sizeof(line), file) != NULL) {
        line[strcspn(line, "\n")] = 0;
        system_log(SYSTEM_DEFAULT, line);
    }
    fclose(file);
}

static void arrived(int signal)
{
    if (signal == SIGTERM || signal == SIGINT)
        ending = true;
    else if (signal == SIGUSR1)
        mDNS_LoggingEnabled = !mDNS_LoggingEnabled;
    else if (signal == SIGUSR2)
        mDNS_PacketLoggingEnabled = !mDNS_PacketLoggingEnabled;
    else
        tell_state();
}

/* ---- the DNS settings ---- */

static void settings_ready(int fd, void *context)
{
    dns_config_t *config = system_settings_read(fd);
    dns_config_t *old = settings_take(context, config);

    if (config != NULL && old != config)
        system_settings_used(config);
    if (old != NULL)
        system_settings_free(old);
}

/* ---- start, work and end ---- */

static int fail(const char *what)
{
    LogMsg("mDNSResponder ends: %s: %s", what, strerror(errno));
    return EXIT_FAILURE;
}

static void allow_descriptors(void)
{
    struct rlimit limit;

    if (getrlimit(RLIMIT_NOFILE, &limit) != 0)
        return;
    limit.rlim_cur = limit.rlim_max < DESCRIPTORS ? limit.rlim_max : DESCRIPTORS;
    if (setrlimit(RLIMIT_NOFILE, &limit) != 0)
        LogMsg("the limit of descriptors stays as it is: %s", strerror(errno));
}

/* One turn: what the core and the programs have to do by now, and then what comes. */
static void turn(mDNS *m)
{
    const mDNSs32 next = udsserver_idle(mDNS_Execute(m));
    const mDNSs32 wait = (mDNSs32)((mDNSu32)next - (mDNSu32)mDNS_TimeNow(m));

    loop_turn(wait > 0 ? wait : 0);
}

static void end(mDNS *m)
{
    dns_config_t *config;

    udsserver_exit();
    hosts_close(m);
    mDNS_StartExit(m); /* says goodbye for the names of this machine */
    while (!mDNS_ExitNow(m, mDNS_TimeNow(m)))
        turn(m);
    mDNS_FinalExit(m);
    config = settings_close();
    if (config != NULL)
        system_settings_free(config);
    loop_close();
    clients_close();
}

int main(void)
{
    static const int signals[] = {SIGTERM, SIGINT, SIGUSR1, SIGUSR2};
    static CacheEntity cache[CACHE_PART];
    mDNS *const m = &mDNSStorage;
    int *listeners;
    size_t count;
    int settings;

    if (geteuid() == 0) {
        LogMsg("mDNSResponder ends: it is not for root");
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN); /* a program may end before it has its answer */
    if (!system_listeners(&listeners, &count))
        return fail("launchd has no socket for it");
    allow_descriptors();
    if (!loop_open() || !clients_open())
        return fail("no event queue");
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        if (!loop_signal(signals[i], arrived))
            return fail("no signals");
    if (!loop_signal(system_state_signal, arrived))
        return fail("no signals");

    if (mDNS_Init(m, NULL, cache, CACHE_PART, mDNS_Init_AdvertiseLocalAddresses, core_says, NULL) !=
        mStatus_NoError)
        return fail("the core did not start");
    if (!hosts_open(m, system_hosts()))
        LogMsg("changes of %s are not followed: %s", system_hosts(), strerror(errno));
    settings = system_settings();
    if (settings >= 0) {
        if (loop_watch(settings, SYSTEM_READ, settings_ready, m) == NULL)
            return fail("no DNS settings");
        settings_ready(settings, m);
    }
    /* Last, so that the first program finds names and servers. */
    if (udsserver_init(listeners, count) != 0)
        return fail("the socket for programs");
    free(listeners);

    while (!ending)
        turn(m);
    end(m);
    return EXIT_SUCCESS;
}
