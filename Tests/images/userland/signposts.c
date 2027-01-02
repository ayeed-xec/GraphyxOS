/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Signposts from <os/signpost.h> to the log socket (ADR-557). The program listens where
 * syslogd does, emits, and reads back what arrived. The socket is a datagram socket of
 * this machine, so what was sent is there when the call returns.
 */

#include <errno.h>
#include <os/log.h>
#include <os/log_simple_private.h>
#include <os/signpost.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <syslog.h>
#include <unistd.h>

#include "check.h"

static int listener;

static int open_listener(void)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};

    strlcpy(address.sun_path, _PATH_LOG, sizeof(address.sun_path));
    listener = socket(AF_UNIX, SOCK_DGRAM, 0);
    return listener >= 0 && bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0;
}

/* Whether the next message is this text, as a debug message of this process and subsystem. */
static int received(const char *subsystem, const char *text)
{
    _Alignas(8) char buffer[2048];
    os_log_simple_payload_t message = {0};
    ssize_t size = recv(listener, buffer, sizeof(buffer), MSG_DONTWAIT);

    if (size < 0) {
        printf("signposts: nothing arrived for \"%s\": %s\n", text, strerror(errno));
        return 0;
    }
    if (_os_log_simple_parse(buffer, (size_t)size, &message) != 0) {
        printf("signposts: %zd bytes are not a message\n", size);
        return 0;
    }
    if (strcmp(message.message, text) != 0) {
        printf("signposts: got \"%s\"\n", message.message);
        return 0;
    }
    return message.type == OS_LOG_TYPE_DEBUG && message.pid == (uint64_t)getpid() &&
           message.subsystem != NULL && strcmp(message.subsystem, subsystem) == 0;
}

static int silent(void)
{
    char byte;

    return recv(listener, &byte, sizeof(byte), MSG_DONTWAIT) == -1 && errno == EAGAIN;
}

int main(void)
{
    static const char subsystem[] = "org.graphyx.signposts";
    os_log_t log = os_log_create(subsystem, "test");
    os_signpost_id_t first, second;
    char expected[128];
    int evaluated = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!open_listener()) {
        printf("signposts: %s: %s\n", _PATH_LOG, strerror(errno));
        return 1;
    }

    CHECK(os_signpost_enabled(log));
    first = os_signpost_id_generate(log);
    second = os_signpost_id_generate(log);
    CHECK(first != OS_SIGNPOST_ID_NULL && first != OS_SIGNPOST_ID_INVALID && first != second);
    CHECK(os_signpost_id_make_with_pointer(log, &first) ==
          os_signpost_id_make_with_pointer(log, &first));

    os_signpost_interval_begin(log, first, "scan", "items=%d of %s", 3, "metadata");
    snprintf(expected, sizeof(expected), "signpost begin scan id=0x%llx: items=3 of metadata",
             first);
    CHECK(received(subsystem, expected));
    os_signpost_event_emit(log, OS_SIGNPOST_ID_EXCLUSIVE, "tick");
    CHECK(received(subsystem, "signpost event tick id=0xeeeeb0b5b2b2eeee"));
    os_signpost_interval_end(log, first, "scan", "%{private}s %{public}s", "secret", "done");
    snprintf(expected, sizeof(expected), "signpost end scan id=0x%llx: <private> done", first);
    CHECK(received(subsystem, expected));
    CHECK(silent());

    /* Nothing is sent, and no argument is worked out, for a log that is off or no identifier. */
    CHECK(!os_signpost_enabled(OS_LOG_DISABLED));
    CHECK(os_signpost_id_generate(OS_LOG_DISABLED) == OS_SIGNPOST_ID_NULL);
    os_signpost_event_emit(OS_LOG_DISABLED, first, "off", "%d", ++evaluated);
    os_signpost_event_emit(log, OS_SIGNPOST_ID_NULL, "null", "%d", ++evaluated);
    os_signpost_event_emit(log, OS_SIGNPOST_ID_INVALID, "invalid", "%d", ++evaluated);
    CHECK(evaluated == 0);
    CHECK(silent());

    close(listener);
    CHECK(unlink(_PATH_LOG) == 0);
    return finish("signposts");
}
