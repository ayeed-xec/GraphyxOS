/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Signposts of libsystem_trace on the build host (Docs/spec/os-signpost.md):
 * the macros encode the arguments, the library decodes them, and harness.c's
 * transport keeps the line that would have been sent.
 */

#include <os/log.h>
#include <os/signpost.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wchar.h>

#include "harness.h"

#define SENT(line) (sent == 1 && last_type == OS_LOG_TYPE_DEBUG && strcmp(last_message, line) == 0)

static int evaluated(int *count)
{
    return ++*count;
}

static void ids(os_log_t log)
{
    os_signpost_id_t first = os_signpost_id_generate(log);
    os_signpost_id_t second = os_signpost_id_generate(log);
    int object = 0;

    CHECK(first != second);
    CHECK(first != OS_SIGNPOST_ID_NULL && first != OS_SIGNPOST_ID_INVALID);
    CHECK(second != OS_SIGNPOST_ID_NULL && second != OS_SIGNPOST_ID_INVALID);
    CHECK(os_signpost_id_make_with_pointer(log, &object) ==
          os_signpost_id_make_with_pointer(log, &object));
    CHECK(os_signpost_id_make_with_pointer(log, &object) !=
          os_signpost_id_make_with_pointer(log, &first));
    CHECK(os_signpost_id_make_with_pointer(log, NULL) == OS_SIGNPOST_ID_NULL);
    CHECK(os_signpost_id_generate(OS_LOG_DISABLED) == OS_SIGNPOST_ID_NULL);
    CHECK(os_signpost_id_make_with_pointer(OS_LOG_DISABLED, &object) == OS_SIGNPOST_ID_NULL);
    CHECK(os_signpost_enabled(log) && os_signpost_enabled(OS_LOG_DEFAULT));
    CHECK(!os_signpost_enabled(OS_LOG_DISABLED));
}

static void kinds(os_log_t log)
{
    int count = 0;

    reset();
    os_signpost_interval_begin(log, 0x10, "scan");
    CHECK(SENT("signpost begin scan id=0x10"));
    CHECK(strcmp(last_subsystem, "org.graphyx.test") == 0);
    reset();
    os_signpost_interval_end(log, 0x10, "scan", "result=%d", -3);
    CHECK(SENT("signpost end scan id=0x10: result=-3"));
    reset();
    os_signpost_event_emit(log, OS_SIGNPOST_ID_EXCLUSIVE, "tick", "plain");
    CHECK(SENT("signpost event tick id=0xeeeeb0b5b2b2eeee: plain"));

    /* Nothing is sent, and no argument is evaluated. */
    reset();
    os_signpost_event_emit(OS_LOG_DISABLED, 1, "off", "%d", evaluated(&count));
    os_signpost_event_emit(log, OS_SIGNPOST_ID_NULL, "off", "%d", evaluated(&count));
    os_signpost_event_emit(log, OS_SIGNPOST_ID_INVALID, "off", "%d", evaluated(&count));
    CHECK(sent == 0 && count == 0);
    /* A caller that skips the macro's own checks gets the same answer. */
    uint8_t empty[2] = {0, 0};
    _os_signpost_emit_with_name_impl(NULL, OS_LOG_DISABLED, OS_SIGNPOST_EVENT, 1, "n", "", empty,
                                     2);
    _os_signpost_emit_with_name_impl(NULL, log, OS_SIGNPOST_EVENT, 0, "n", "", empty, 2);
    _os_signpost_emit_with_name_impl(NULL, log, 3, 1, "n", "", empty, 2);
    _os_signpost_emit_with_name_impl(NULL, log, OS_SIGNPOST_EVENT, 1, NULL, "", empty, 2);
    CHECK(sent == 0);
}

/* The line must be what printf makes of the same format and arguments. */
#define SAME(log, format, ...)                                                                     \
    do {                                                                                           \
        char expect[1024];                                                                         \
        snprintf(expect, sizeof(expect), "signpost event f id=0x1: " format, __VA_ARGS__);         \
        reset();                                                                                   \
        os_signpost_event_emit(log, 1, "f", format, __VA_ARGS__);                                  \
        if (!SENT(expect)) {                                                                       \
            fprintf(stderr, "got  %s\nwant %s\n", last_message, expect);                           \
        }                                                                                          \
        CHECK(SENT(expect));                                                                       \
    } while (0)

static void formats(os_log_t log)
{
    const char *name = "abcdef";
    /* Not terminated: only the precision stops the read. */
    const char bytes[3] = {'x', 'y', 'z'};

    SAME(log, "%d %i %u %x %X %o", INT_MIN, 7, UINT_MAX, 0xabcu, 0xABCu, 8u);
    SAME(log, "%ld %lu %lld %zu", LONG_MIN, 5ul, LLONG_MAX, (size_t)9);
    SAME(log, "%hhd %hu %c", (signed char)-1, (unsigned short)65535, 'q');
    SAME(log, "[%5d|%-5d|%05d|%+d|%#x]", 42, 42, 42, 42, 42u);
    SAME(log, "[%*d|%.*d|%-*.*d]", 6, 42, 4, 42, 8, 3, 42);
    SAME(log, "%f %.2f %e %g %.*f", 1.5, 2.345, 1e10, 0.25, 3, 3.14159);
    SAME(log, "%Lf", (long double)2.5);
    SAME(log, "%s [%.3s] [%.*s] [%8s]", name, name, 2, name, name);
    SAME(log, "%.*s", (int)sizeof(bytes), bytes);
    SAME(log, "%p", (const void *)name);
    SAME(log, "100%% %d%%", 50);
    SAME(log, "%ls", L"wide");

    reset();
    os_signpost_event_emit(log, 1, "f", "%{private}s %{public}s %{private}d", name, name, 3);
    CHECK(SENT("signpost event f id=0x1: <private> abcdef <private>"));
    reset();
    os_signpost_event_emit(log, 1, "f", "%s", (const char *)NULL);
    CHECK(SENT("signpost event f id=0x1: (null)"));
    reset();
    os_signpost_event_emit(log, 1, "f", "%.*P", (int)sizeof(bytes), bytes);
    CHECK(SENT("signpost event f id=0x1: 78797a"));
    {
        char expect[200];
        snprintf(expect, sizeof(expect), "signpost event f id=0x1: %s", strerror(ENOENT));
        reset();
        errno = ENOENT;
        os_signpost_event_emit(log, 1, "f", "%m");
        CHECK(errno == ENOENT);
        CHECK(SENT(expect));
    }
}

/* Emits with the bytes at the very end of a page whose next page cannot be read:
 * one byte read past the size ends the test. */
static void emit_guarded(os_log_t log, const char *format, const uint8_t *bytes, size_t size)
{
    static uint8_t *pages;
    const size_t page = (size_t)getpagesize();

    if (pages == NULL) {
        pages = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (pages == MAP_FAILED || mprotect(pages + page, page, PROT_NONE) != 0) {
            perror("guard page");
            exit(1);
        }
    }
    memcpy(pages + page - size, bytes, size);
    reset();
    _os_signpost_emit_with_name_impl(NULL, log, OS_SIGNPOST_EVENT, 1, "n", format,
                                     pages + page - size, (uint32_t)size);
}

static void damaged(os_log_t log)
{
    /* No argument; one cut before its value, in its header; one of a size no
     * integer has; a count with no string behind it. */
    const uint8_t none[] = {0, 0};
    const uint8_t cut[] = {0, 1, 0x00, 4};
    const uint8_t header[] = {0, 1, 0x00};
    const uint8_t odd[] = {0, 1, 0x00, 3, 1, 2, 3};
    const uint8_t count[] = {0, 2, 0x10, 4, 1, 0, 0, 0};
    char text[3000];

    emit_guarded(log, "a %d b", none, sizeof(none));
    CHECK(SENT("signpost event n id=0x1: a <?>"));
    emit_guarded(log, "a %d b", none, 1);
    CHECK(SENT("signpost event n id=0x1: a <?>"));
    emit_guarded(log, "a %d b", none, 0);
    CHECK(SENT("signpost event n id=0x1: a <?>"));
    emit_guarded(log, "a %d b", cut, sizeof(cut));
    CHECK(SENT("signpost event n id=0x1: a <?>"));
    emit_guarded(log, "a %d b", header, sizeof(header));
    CHECK(SENT("signpost event n id=0x1: a <?>"));
    emit_guarded(log, "%d b", odd, sizeof(odd));
    CHECK(SENT("signpost event n id=0x1: <?> b"));
    emit_guarded(log, "%.*s b", count, sizeof(count));
    CHECK(SENT("signpost event n id=0x1: <?>"));
    emit_guarded(log, "end %", none, sizeof(none));
    CHECK(SENT("signpost event n id=0x1: end "));
    emit_guarded(log, "end %{public", none, sizeof(none));
    CHECK(SENT("signpost event n id=0x1: end "));
    reset();
    _os_signpost_emit_with_name_impl(NULL, log, OS_SIGNPOST_EVENT, 1, "n", "a %d b", NULL, 0);
    CHECK(SENT("signpost event n id=0x1: a <?>"));

    memset(text, 'a', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    reset();
    os_signpost_event_emit(log, 1, "long", "%s", text);
    CHECK(sent == 1 && strlen(last_message) == 1023);
    reset();
    os_signpost_event_emit(log, 1, "long", "%s%s%d", text, text, 5);
    CHECK(sent == 1 && strlen(last_message) == 1023);
}

void signposts(os_log_t log)
{
    ids(log);
    kinds(log);
    formats(log);
    damaged(log);
}
