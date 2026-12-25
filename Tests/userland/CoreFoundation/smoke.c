// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// A small CoreFoundation program for GRAPHYX: it uses only CoreFoundation
// public API and raw exit/write syscalls, so it needs no libc startup.

#include <CoreFoundation/CoreFoundation.h>

#if defined(__x86_64__)
static long raw_write(long fd, const void *buf, unsigned long len)
{
    long r;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(4L), "D"(fd), "S"(buf), "d"(len)
                     : "rcx", "r11", "memory");
    return r;
}

__attribute__((noreturn)) static void raw_exit(int code)
{
    __asm__ volatile("syscall" ::"a"(1L), "D"((long)code) : "rcx", "r11", "memory");
    __builtin_unreachable();
}
#elif defined(__aarch64__)
static long raw_write(long fd, const void *buf, unsigned long len)
{
    register long x0 __asm__("x0") = fd;
    register long x1 __asm__("x1") = (long)buf;
    register long x2 __asm__("x2") = (long)len;
    register long x16 __asm__("x16") = 4;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x16) : "memory");
    return x0;
}

__attribute__((noreturn)) static void raw_exit(int code)
{
    register long x0 __asm__("x0") = (long)code;
    register long x16 __asm__("x16") = 1;
    __asm__ volatile("svc 0" ::"r"(x0), "r"(x16) : "memory");
    __builtin_unreachable();
}
#else
#error "cf-smoke: no syscall path for this architecture"
#endif

static int passed;
static int failed;

static void say(const char *s)
{
    unsigned long n = 0;
    while (s[n])
        n++;
    raw_write(1, s, n);
}

static void say_num(int v)
{
    char buf[16];
    int i = 0, j;
    if (v < 0) {
        say("-");
        v = -v;
    }
    do {
        buf[i++] = (char)('0' + v % 10);
        v /= 10;
    } while (v > 0);
    for (j = 0; j < i / 2; j++) {
        char t = buf[j];
        buf[j] = buf[i - 1 - j];
        buf[i - 1 - j] = t;
    }
    raw_write(1, buf, (unsigned long)i);
}

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
        say("ok   - ");
    }
    else {
        failed++;
        say("FAIL - ");
    }
    say(what);
    say("\n");
}

__attribute__((noreturn)) void _start(void)
{
    const char *text = "CoreFoundation";
    CFStringRef str = CFStringCreateWithCString(kCFAllocatorDefault, text, kCFStringEncodingUTF8);
    check(str != NULL, "CFStringCreateWithCString returns a string");
    check(str != NULL && CFStringGetLength(str) == 14, "CFStringGetLength is 14");

    char buf[32];
    Boolean got =
        str != NULL && CFStringGetCString(str, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8);
    check(got && buf[0] == 'C' && buf[13] == 'n' && buf[14] == '\0',
          "CFStringGetCString round-trips");

    CFStringRef copy = str != NULL ? CFStringCreateCopy(kCFAllocatorDefault, str) : NULL;
    check(copy != NULL && CFEqual(copy, str), "CFStringCreateCopy compares equal");
    check(str != NULL && CFStringCompare(str, str, 0) == kCFCompareEqualTo,
          "CFStringCompare reports equal");
    if (copy != NULL)
        CFRelease(copy);

    CFStringRef values[1];
    values[0] = str;
    CFArrayRef array = str != NULL ? CFArrayCreate(kCFAllocatorDefault, (const void **)values, 1,
                                                   &kCFTypeArrayCallBacks)
                                   : NULL;
    check(array != NULL && CFArrayGetCount(array) == 1 && CFArrayGetValueAtIndex(array, 0) == str,
          "CFArrayCreate stores the string");
    if (array != NULL)
        CFRelease(array);

    int number = 42;
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &number);
    int out = 0;
    check(num != NULL && CFNumberGetValue(num, kCFNumberIntType, &out) && out == 42,
          "CFNumberCreate and CFNumberGetValue round-trip 42");
    if (num != NULL)
        CFRelease(num);

    const unsigned char bytes[4] = {1, 2, 3, 4};
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, bytes, 4);
    const unsigned char *p = data != NULL ? CFDataGetBytePtr(data) : NULL;
    check(data != NULL && CFDataGetLength(data) == 4 && p != NULL && p[0] == 1 && p[3] == 4,
          "CFDataCreate keeps the bytes");
    if (data != NULL)
        CFRelease(data);

    const void *keys[1];
    const void *vals[1];
    keys[0] = (const void *)str;
    vals[0] = (const void *)str;
    CFDictionaryRef dict = str != NULL ? CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                                            &kCFTypeDictionaryKeyCallBacks,
                                                            &kCFTypeDictionaryValueCallBacks)
                                       : NULL;
    check(dict != NULL && CFDictionaryGetCount(dict) == 1 && CFDictionaryGetValue(dict, str) == str,
          "CFDictionaryCreate looks up its key");
    if (dict != NULL)
        CFRelease(dict);

    CFUUIDRef uuid = CFUUIDCreate(kCFAllocatorDefault);
    CFStringRef uuidStr = uuid != NULL ? CFUUIDCreateString(kCFAllocatorDefault, uuid) : NULL;
    check(uuid != NULL && uuidStr != NULL && CFStringGetLength(uuidStr) == 36,
          "CFUUIDCreateString gives a 36-character UUID");
    if (uuidStr != NULL)
        CFRelease(uuidStr);
    if (uuid != NULL)
        CFRelease(uuid);

    check(CFBooleanGetValue(kCFBooleanTrue) == true, "kCFBooleanTrue is true");

    if (str != NULL)
        CFRelease(str);

    say("cf-smoke: ");
    say_num(passed);
    say(" passed, ");
    say_num(failed);
    say(" failed\n");
    raw_exit(failed == 0 ? 0 : 1);
}
