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

static void NSLogWrite(NSString *message)
{
    CFStringRef cfMessage = _NSCreateCFString(message);
    CFIndex maximum =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(cfMessage), kCFStringEncodingUTF8) + 1;
    char *buffer = (char *)malloc((size_t)maximum);
    if (buffer == NULL) {
        CFRelease(cfMessage);
        return;
    }
    if (!CFStringGetCString(cfMessage, buffer, maximum, kCFStringEncodingUTF8)) {
        free(buffer);
        CFRelease(cfMessage);
        return;
    }
    CFRelease(cfMessage);

    struct timeval now;
    gettimeofday(&now, NULL);
    struct tm local;
    localtime_r(&now.tv_sec, &local);
    char stamp[64];
    long offset = local.tm_gmtoff;
    char sign = offset < 0 ? '-' : '+';
    long absoluteOffset = offset < 0 ? -offset : offset;
    snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d %02d:%02d:%02d.%06d%c%02ld%02ld",
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
             local.tm_sec, (int)now.tv_usec, sign, absoluteOffset / 3600,
             (absoluteOffset % 3600) / 60);

    const char *name = *_CFGetProgname();
    if (name == NULL) {
        name = "unknown";
    }
    char prefix[160];
    snprintf(prefix, sizeof(prefix), "%s %s[%d:%lu] ", stamp, name, (int)getpid(),
             (unsigned long)pthread_self());

    fprintf(stderr, "%s%s\n", prefix, buffer);
    fflush(stderr);
    free(buffer);
}

void NSLogv(NSString *format, va_list args)
{
    if (format == nil) {
        return;
    }
    CFStringRef cfFormat = _NSCreateCFString(format);
    CFStringRef message =
        CFStringCreateWithFormatAndArguments(kCFAllocatorDefault, NULL, cfFormat, args);
    CFRelease(cfFormat);
    if (message != NULL) {
        NSLogWrite((NSString *)message);
        CFRelease(message);
    }
}

void NSLog(NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSLogv(format, arguments);
    va_end(arguments);
}
