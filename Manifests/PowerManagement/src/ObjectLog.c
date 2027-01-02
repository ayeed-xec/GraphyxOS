/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "ObjectLog.h"

#include <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>

/* "%{public}@" as "%@": who may read a value is a matter for a log that is stored. */
static char *without_privacy(const char *format)
{
    char *plain = malloc(strlen(format) + 1);
    char *to = plain;

    if (plain == NULL)
        return NULL;
    while (*format != 0) {
        const char *end;

        *to++ = *format++;
        if (to[-1] != '%')
            continue;
        if (*format == '%')
            *to++ = *format++;
        else if (*format == '{' && (end = strchr(format, '}')) != NULL)
            format = end + 1;
    }
    *to = 0;
    return plain;
}

void log_with_objects(os_log_t log, os_log_type_t type, const char *format, ...)
{
    CFStringRef wanted = NULL, message = NULL;
    char *plain, *text = NULL;
    CFIndex size;
    va_list arguments;

    if (!os_log_type_enabled(log, type))
        return;
    plain = without_privacy(format);
    if (plain != NULL)
        wanted = CFStringCreateWithCString(NULL, plain, kCFStringEncodingUTF8);
    free(plain);
    if (wanted == NULL)
        return;
    va_start(arguments, format);
    message = CFStringCreateWithFormatAndArguments(NULL, NULL, wanted, arguments);
    va_end(arguments);
    CFRelease(wanted);
    if (message == NULL)
        return;
    size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(message), kCFStringEncodingUTF8) + 1;
    text = malloc((size_t)size);
    if (text != NULL && CFStringGetCString(message, text, size, kCFStringEncodingUTF8))
        os_log_with_type(log, type, "%s", text);
    free(text);
    CFRelease(message);
}
