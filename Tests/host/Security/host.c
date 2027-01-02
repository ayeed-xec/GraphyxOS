/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What Security and CoreFoundation take from other parts of the system, for a Linux
 * host: the calendar, which there is ICU's, as plain Gregorian arithmetic in UTC.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <CoreFoundation/CoreFoundation.h>

CFCalendarRef CFCalendarCreateWithIdentifier(CFAllocatorRef allocator,
                                             CFCalendarIdentifier identifier)
{
    (void)identifier;
    return (CFCalendarRef)CFDataCreateMutable(allocator, 0);
}

void CFCalendarSetTimeZone(CFCalendarRef calendar, CFTimeZoneRef zone)
{
    (void)calendar;
    (void)zone;
}

/* Days from 1970-01-01 to a date of the proleptic Gregorian calendar. */
static long days(long year, long month, long day)
{
    long total = (year - 1) * 365 + (year - 1) / 4 - (year - 1) / 100 + (year - 1) / 400;
    static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;

    return total + before[month - 1] + (leap && month > 2) + day - 1 - 719162;
}

Boolean CFCalendarComposeAbsoluteTime(CFCalendarRef calendar, CFAbsoluteTime *at,
                                      const char *fields, ...)
{
    long value[6] = {1, 1, 1, 0, 0, 0}; /* y M d H m s */
    va_list list;

    (void)calendar;
    va_start(list, fields);
    for (; *fields != '\0'; fields++) {
        static const char order[] = "yMdHms";
        int given = va_arg(list, int);

        for (int i = 0; i < 6; i++) {
            if (order[i] == *fields) {
                value[i] = given;
            }
        }
    }
    va_end(list);
    /* Lenient, as ICU's is: a month past its range moves the year. */
    value[0] += (value[1] - 1) / 12;
    value[1] = (value[1] - 1) % 12 + 1;
    *at = (double)(days(value[0], value[1], value[2]) * 86400L + value[3] * 3600 + value[4] * 60 +
                   value[5]) -
          kCFAbsoluteTimeIntervalSince1970;
    return true;
}

void libdispatch_init(void) {}

dispatch_queue_t dispatch_queue_create(const char *label, dispatch_queue_attr_t attributes)
{
    static int queue;

    (void)label;
    (void)attributes;
    return (dispatch_queue_t)&queue;
}

void dispatch_retain(void *object)
{
    (void)object;
}

void dispatch_release(void *object)
{
    (void)object;
}

char *strnstr(const char *text, const char *wanted, size_t size)
{
    return memmem(text, strnlen(text, size), wanted, strlen(wanted));
}
