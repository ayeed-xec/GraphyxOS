// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The window server (Docs/design/WINDOWSERVER.md): SkyLight's server half with the machine's
// displays, keyboards and mice. launchd holds the port of the service, so what programs send while
// there is no server waits for the next one. All that survives of a server is its epoch file and
// the order of the windows.
//
//   WindowServer [directory of the two files]

#include <servers/bootstrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "book.h"
#include "epoch.h"
#include "seal.h"
#include "ws_book.h"
#include "ws_port_displays.h"
#include "ws_port_input.h"
#include "ws_scene.h"

#define SERVICE "org.graphyx.windowserver"
#define DIRECTORY "/private/var/run/windowserver"
#define BACKGROUND 0xFF204060u // until a program draws a desktop

_Static_assert(SEAL_SIZE == WS_WIRE_TOKEN_SIZE, "a seal is a token");

static struct epoch epoch;

// `context` is the displays', as every callback's.
static void seal_with_epoch(void *context, const uint8_t *bytes, size_t length,
                            uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    (void)context;
    seal(epoch.key, bytes, length, out);
}

// The screen is the console user's, who owns /dev/console from login to logout, and root's.
static bool admits(uint32_t user)
{
    struct stat console;
    return user == 0 || (stat("/dev/console", &console) == 0 && console.st_uid == user);
}

static _Noreturn void give_up(const char *why)
{
    fprintf(stderr, "WindowServer: %s\n", why);
    exit(EXIT_FAILURE); // launchd starts another one
}

// Whenever there are others: a display may come, or still be another server's when this one starts.
static void displays_say(const struct ws_port_displays *displays)
{
    static size_t said_on = SIZE_MAX, said_swapped;
    const size_t on = ws_port_displays_count(displays),
                 swapped = ws_port_displays_swapped(displays);
    if (on == said_on && swapped == said_swapped)
        return;
    said_on = on;
    said_swapped = swapped;
    fprintf(stderr, "WindowServer: epoch %u, displays: %zu, with buffers to swap: %zu\n",
            epoch.number, on, swapped);
}

static void input_say(const struct ws_port_input *input)
{
    static struct ws_port_input_counts said;
    const struct ws_port_input_counts now = ws_port_input_count(input);
    if (now.devices != said.devices)
        fprintf(stderr, "WindowServer: input devices: %zu\n", now.devices);
    if (now.losses != said.losses || now.malformed != said.malformed)
        fprintf(stderr, "WindowServer: input queues that were too full: %llu, malformed: %llu\n",
                now.losses, now.malformed);
    said = now;
}

int main(int count, char **arguments)
{
    const char *directory = count > 1 ? arguments[1] : DIRECTORY;
    mach_port_t service = MACH_PORT_NULL;
    if (bootstrap_check_in(bootstrap_port, SERVICE, &service) != KERN_SUCCESS)
        give_up("launchd does not give it the port of " SERVICE);
    // On disk before the first program hears of it.
    const bool saved = epoch_next(directory, WS_EPOCH_MAX, &epoch);
    if (!saved)
        fprintf(stderr,
                "WindowServer: %s: the epoch cannot be saved: windows will not outlive "
                "this server\n",
                directory);
    void *const book = book_map(directory, sizeof(struct ws_book));
    if (book == NULL && saved)
        fprintf(stderr,
                "WindowServer: %s: the order of windows cannot be kept: windows of different "
                "programs may change places when this server ends\n",
                directory);
    struct ws_port_displays *displays = ws_port_displays_create();
    if (displays == NULL)
        give_up("no IOKit, or no memory");
    const struct ws_port_server_config config = {
        .server = {.epoch = epoch.number,
                   .background = BACKGROUND,
                   .seal = seal_with_epoch,
                   .book = book},
        .service = service,
        .admits = admits,
    };
    const struct ws_port_server_host host = ws_port_displays_host(displays);
    struct ws_port_server *server = ws_port_server_create(&config, &host);
    struct ws_port_input *input = ws_port_input_create(displays);
    if (server == NULL || input == NULL || !ws_port_displays_start(displays, server) ||
        !ws_port_input_start(input, server))
        give_up("no memory");
    // A server with too few numbers for new windows makes room for one that has them all.
    const struct ws_server *logic = ws_port_server_logic(server);
    while (ws_server_numbers_left(logic) >= WS_SERVER_CREATED_WINDOWS_MAX) {
        displays_say(displays);
        input_say(input);
        ws_port_server_turn(server, true);
        ws_port_displays_settle(displays);
        ws_port_input_settle(input);
    }
    fprintf(stderr, "WindowServer: no more numbers for windows in epoch %u\n", epoch.number);
    return EXIT_SUCCESS;
}
