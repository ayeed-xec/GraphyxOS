/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Which system an image says it is (ADR-841): the keys of SystemVersion.plist that programs look
 * up, read through CoreFoundation as they do, and that the copyright in it is not Apple's.
 * launchd trusts the file only when it is a regular file of root that nobody else may write.
 */

#include <CoreFoundation/CFPriv.h>
#include <CoreFoundation/CoreFoundation.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

#include "check.h"

#define PATH "/System/Library/CoreServices/SystemVersion.plist"

static int is(CFStringRef key, CFStringRef expected)
{
    CFStringRef value = _CFCopySystemVersionDictionaryValue(key);
    int same = value != NULL && CFEqual(value, expected);

    if (value != NULL)
        CFRelease(value);
    return same;
}

int main(void)
{
    struct stat info;
    CFStringRef text;
    CFStringRef copyright;
    char line[128] = "";
    char build[256] = "";
    size_t size = sizeof(build) - 1;

    CHECK(lstat(PATH, &info) == 0 && S_ISREG(info.st_mode) && (info.st_mode & 07777) == 0644);
    CHECK(info.st_uid == 0);
    CHECK(is(_kCFSystemVersionProductNameKey, CFSTR("macOS")));
    CHECK(is(_kCFSystemVersionProductVersionKey, CFSTR("26.5")));
    CHECK(is(_kCFSystemVersionProductUserVisibleVersionKey, CFSTR("26.5")));
    CHECK(is(_kCFSystemVersionBuildVersionKey, CFSTR("25F71")));
    CHECK(is(CFSTR("iOSSupportVersion"), CFSTR("26.5")));

    copyright = _CFCopySystemVersionDictionaryValue(_kCFSystemVersionProductCopyrightKey);
    CHECK(copyright != NULL && CFStringFind(copyright, CFSTR("GRAPHYX"), 0).length > 0);
    CHECK(copyright != NULL && CFStringFind(copyright, CFSTR("Apple"), 0).length == 0);
    if (copyright != NULL)
        CFRelease(copyright);

    text = CFCopySystemVersionString();
    CHECK(text != NULL && CFEqual(text, CFSTR("Version 26.5 (Build 25F71)")));
    if (text != NULL) {
        CFStringGetCString(text, line, sizeof(line), kCFStringEncodingUTF8);
        CFRelease(text);
    }
    printf("system-version: %s\n", line);
    /* init.c is process 1 here, not launchd, so nothing has written this one yet. */
    CHECK(sysctlbyname("kern.osversion", build, &size, NULL, 0) == 0);
    printf("system-version: kern.osversion is \"%s\" before launchd sets it\n", build);
    return finish("system-version");
}
