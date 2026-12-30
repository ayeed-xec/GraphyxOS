/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

extern const char **_CFGetProgname(void);

/* The date, the program, the process and the thread. Gives the length. */
static size_t FormatPrefix(char *buffer, size_t size)
{
    const char *const name = *_CFGetProgname();
    struct timeval now;
    struct tm local;
    uint64_t thread = 0;
    long offset;
    int length;

    gettimeofday(&now, NULL);
    localtime_r(&now.tv_sec, &local);
    offset = labs(local.tm_gmtoff) / 60;
    pthread_threadid_np(NULL, &thread);
    length = snprintf(
        buffer, size, "%04d-%02d-%02d %02d:%02d:%02d.%06d%c%02ld%02ld %.255s[%d:%llu] ",
        local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
        local.tm_sec, (int)now.tv_usec, local.tm_gmtoff < 0 ? '-' : '+', offset / 60, offset % 60,
        name != NULL ? name : "unknown", (int)getpid(), (unsigned long long)thread);
    return length < 0 ? 0 : (size_t)length;
}

/*
 * A line goes to the file in one piece if it fits the buffer, and in several while the file is
 * locked if not: no memory has to be found for it. A lone surrogate becomes a question mark.
 */
static void WriteLine(CFStringRef message)
{
    char buffer[4096];
    size_t used = FormatPrefix(buffer, sizeof(buffer));
    CFRange rest = CFRangeMake(0, CFStringGetLength(message));

    flockfile(stderr);
    while (rest.length > 0) {
        CFIndex bytes = 0, converted;

        /* Less room than this may be too little for the next character. */
        if (sizeof(buffer) - used < 8) {
            fwrite(buffer, 1, used, stderr);
            used = 0;
        }
        converted =
            CFStringGetBytes(message, rest, kCFStringEncodingUTF8, 0, false, (UInt8 *)buffer + used,
                             (CFIndex)(sizeof(buffer) - 1 - used), &bytes);
        used += (size_t)bytes;
        if (converted == 0) {
            buffer[used++] = '?';
            converted = 1;
        }
        rest.location += converted;
        rest.length -= converted;
    }
    buffer[used++] = '\n';
    fwrite(buffer, 1, used, stderr);
    fflush(stderr);
    funlockfile(stderr);
}

void NSLogv(NSString *format, va_list args)
{
    CFStringRef message;

    if (format == nil)
        return;
    message = _NSCreateStringWithFormat(format, NULL, args);
    if (message == NULL)
        return;
    WriteLine(message);
    CFRelease(message);
}

void NSLog(NSString *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    NSLogv(format, arguments);
    va_end(arguments);
}
