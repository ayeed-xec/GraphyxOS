// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The service for sound (Docs/spec/audio.md). launchd holds its ports, so what programs ask while
// there is no service waits for the next one.
//
//   coreaudiod [file of the settings]

#include <servers/bootstrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "cards.h"
#include "control.h"
#include "file.h"
#include "programs.h"
#include "system.h"
#include "threads.h"

#define SETTINGS "/private/var/db/coreaudiod/settings"

static const char *settings = SETTINGS;
static mach_port_t set, services[2];

static _Noreturn void give_up(const char *why)
{
    fprintf(stderr, "coreaudiod: %s\n", why);
    exit(EXIT_FAILURE); // launchd starts another one
}

static uint64_t get_now(void *context)
{
    (void)context;
    return system_now();
}

static void pause_control(void *context)
{
    (void)context;
    usleep(1000);
}

static void save(void *context, const char *text, size_t size)
{
    (void)context;
    file_save(settings, text, size);
}

static void begin_ports(void)
{
    static const char *const names[] = {AUDIO_PORT_NAME, AUDIO_PORT_OTHER_NAME};
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &set) != KERN_SUCCESS) {
        give_up("no port");
    }
    for (int i = 0; i < 2; i++) {
        if (bootstrap_check_in(bootstrap_port, names[i], &services[i]) != KERN_SUCCESS) {
            give_up("launchd does not give it its ports");
        }
    }
}

static void take(mach_msg_header_t *message)
{
    if (message->msgh_local_port == services[0] || message->msgh_local_port == services[1]) {
        programs_connect(message);
    }
    else if (!programs_message(message)) {
        cards_message(message);
    }
}

int main(int count, char **arguments)
{
    static union audio_port_buffer buffer;
    static char text[SETTINGS_MOST];
    settings = count > 1 ? arguments[1] : settings;
    begin_ports();
    const struct control_calls calls = {.now = get_now,
                                        .ticks_per_second = system_ticks_per_second(),
                                        .pause = pause_control,
                                        .share = programs_share,
                                        .unshare = programs_unshare,
                                        .page = programs_page,
                                        .unpage = programs_unpage,
                                        .tell = programs_tell,
                                        .save = save,
                                        .thread = threads_begin,
                                        .wake = threads_wake,
                                        .start = cards_start,
                                        .stop = cards_stop,
                                        .set = cards_set,
                                        .lost = cards_lost};
    struct control *control = control_make(&calls, text, file_read(settings, text, sizeof text));
    if (control == NULL) {
        give_up("no memory");
    }
    programs_begin(control, set);
    cards_begin(control, set);
    // Only now, when it knows its cards, does it hear the first question.
    for (int i = 0; i < 2; i++) {
        if (mach_port_insert_member(mach_task_self(), services[i], set) != KERN_SUCCESS) {
            give_up("no port");
        }
    }
    const double ticks_per_ms = calls.ticks_per_second / 1e3;
    for (;;) {
        const uint64_t next = control_turn(control);
        const uint64_t now = system_now();
        const bool has_time = next != UINT64_MAX;
        const double wait = next > now ? (double)(next - now) / ticks_per_ms + 1 : 0;
        const mach_msg_return_t result = mach_msg(
            &buffer.header, PROGRAMS_RECEIVE | (has_time ? MACH_RCV_TIMEOUT : 0), 0, sizeof buffer,
            set, has_time ? (mach_msg_timeout_t)wait : MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        // While a card runs this comes ten times a second, and otherwise before each message, so
        // nobody is heard for longer than that who left the screen.
        programs_look();
        switch (result & ~MACH_MSG_MASK) {
        case MACH_MSG_SUCCESS:
            take(&buffer.header);
            mach_msg_destroy(&buffer.header);
            break;
        case MACH_RCV_BODY_ERROR: // no room for a right in it; the rest is here
            mach_msg_destroy(&buffer.header);
            break;
        default: // no message, or one that the kernel dropped
            break;
        }
    }
}
