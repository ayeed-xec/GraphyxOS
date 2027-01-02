/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "exits.h"

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define REASON_SIGNAL 2u /* OS_REASON_SIGNAL */

void exits_add(struct exits *exits, const struct exit_record *record)
{
    exits->last[exits->count++ % EXITS_KEPT] = *record;
}

const struct exit_record *exits_get(const struct exits *exits, size_t back)
{
    if (back >= exits->count || back >= EXITS_KEPT) {
        return NULL;
    }
    return &exits->last[(exits->count - 1 - back) % EXITS_KEPT];
}

/* A name for each OS_REASON_* of Kernel/xnu/bsd/sys/reason.h. */
static const char *const spaces[] = {
    [1] = "jetsam",
    [2] = "signal",
    [3] = "codesigning",
    [4] = "hangtracer",
    [5] = "test",
    [6] = "dyld",
    [7] = "libxpc",
    [8] = "objc",
    [9] = "exec",
    [10] = "springboard",
    [11] = "tcc",
    [12] = "reportcrash",
    [13] = "coreanimation",
    [14] = "aggregated",
    [15] = "runningboard",
    [16] = "skywalk",
    [17] = "settings",
    [18] = "libsystem",
    [19] = "foundation",
    [20] = "watchdog",
    [21] = "metal",
    [22] = "watchkit",
    [23] = "guard",
    [24] = "analytics",
    [25] = "sandbox",
    [26] = "security",
    [27] = "endpointsecurity",
    [28] = "pac exception",
    [29] = "bluetooth chip",
    [30] = "port space",
    [31] = "webkit",
    [32] = "backlightservices",
    [33] = "media",
    [34] = "rosetta",
    [35] = "libignition",
    [36] = "bootmount",
    [37] = "mte fail",
    [38] = "realitykit",
    [39] = "audio",
    [40] = "wakeboard",
    [41] = "corerc",
    [42] = "self restrict",
    [43] = "arkit",
    [44] = "camera",
    [45] = "backboard",
    [46] = "powerexceptions",
    [47] = "secinit",
    [48] = "security soft traps",
    [49] = "resources",
};

/* Those of a fault come first; the numbers are not the same on every system. */
static const struct {
    int number;
    const char *name;
} signals[] = {
    {SIGILL, "SIGILL"},       {SIGTRAP, "SIGTRAP"}, {SIGABRT, "SIGABRT"}, {SIGFPE, "SIGFPE"},
    {SIGBUS, "SIGBUS"},       {SIGSEGV, "SIGSEGV"}, {SIGSYS, "SIGSYS"},   {SIGHUP, "SIGHUP"},
    {SIGINT, "SIGINT"},       {SIGQUIT, "SIGQUIT"}, {SIGKILL, "SIGKILL"}, {SIGPIPE, "SIGPIPE"},
    {SIGALRM, "SIGALRM"},     {SIGTERM, "SIGTERM"}, {SIGXCPU, "SIGXCPU"}, {SIGXFSZ, "SIGXFSZ"},
    {SIGVTALRM, "SIGVTALRM"}, {SIGPROF, "SIGPROF"}, {SIGUSR1, "SIGUSR1"}, {SIGUSR2, "SIGUSR2"},
#ifdef SIGEMT
    {SIGEMT, "SIGEMT"},
#endif
};

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define FAULTS 7u

bool exits_is_fault(int signal)
{
    for (size_t i = 0; i < FAULTS; i++) {
        if (signal == signals[i].number) {
            return true;
        }
    }
    return false;
}

bool exits_is_crash(const struct exit_record *record)
{
    return !record->by_launchd && exits_is_fault(record->signal);
}

/* Like snprintf after what is in text already; what does not fit is cut. */
static void append(char *text, size_t cap, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void append(char *text, size_t cap, const char *format, ...)
{
    size_t used = strlen(text);
    va_list args;

    va_start(args, format);
    (void)vsnprintf(text + used, cap - used, format, args);
    va_end(args);
}

void exits_describe(const struct exit_record *record, char *text, size_t cap)
{
    const struct exit_reason *reason = &record->reason;
    const char *name = NULL;

    if (cap == 0) {
        return;
    }
    text[0] = '\0';
    if (record->signal == 0) {
        append(text, cap, "exited with status %d", record->status);
    }
    else {
        for (size_t i = 0; i < COUNT(signals) && name == NULL; i++) {
            name = signals[i].number == record->signal ? signals[i].name : NULL;
        }
        if (name != NULL) {
            append(text, cap, "%s", name);
        }
        else {
            append(text, cap, "signal %d", record->signal);
        }
    }
    /* That it was a signal is said already. */
    if (reason->space == 0 || reason->space == REASON_SIGNAL) {
        return;
    }
    if (reason->space < COUNT(spaces)) {
        append(text, cap, ": %s (%llu)", spaces[reason->space], (unsigned long long)reason->code);
    }
    else {
        append(text, cap, ": reason %u (%llu)", reason->space, (unsigned long long)reason->code);
    }
}
