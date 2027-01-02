// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFURL for file paths: create from a path, read the path and the string back.
//
// What differs from the real runtime:
// - Only POSIX paths; no other URL can be made, so there is no parser.
// - "." and ".." in a relative path are kept. The real runtime removes them when it joins the path
//   with the current directory.
// - Path bytes are kept as given. macOS decomposes accented letters for the file system.
// - Characters that RFC 3986 allows in a path (pchar and "/") stay, all others become %XX. Newer
//   versions of macOS also escape the semicolon.
#include "standin.h"

#include <CoreFoundation/CFURL.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { DIRECTORY_MAX = 4096 };

struct __CFURL {
    CFRuntimeBase base;
    CFStringRef string;
    char *path;      // without a slash at the end, except for "/"
    char *directory; // the current directory when a relative path was given, else NULL
};

static void url_finalize(CFTypeRef cf)
{
    CFURLRef url = cf;

    if (url->string != NULL)
        CFRelease(url->string);
    free(url->path);
    free(url->directory);
}

static Boolean url_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFURLRef a = cf1, b = cf2;

    if ((a->directory == NULL) != (b->directory == NULL) ||
        (a->directory != NULL && strcmp(a->directory, b->directory) != 0))
        return false;
    return CFEqual(a->string, b->string);
}

static CFHashCode url_hash(CFTypeRef cf)
{
    return CFHash(((CFURLRef)cf)->string);
}

static CFStringRef url_format(CFTypeRef cf, CFDictionaryRef options)
{
    (void)options;
    return CFRetain(((CFURLRef)cf)->string);
}

const CFRuntimeClass url_class = {.className = "CFURL",
                                  .finalize = url_finalize,
                                  .equal = url_equal,
                                  .hash = url_hash,
                                  .copyFormattingDesc = url_format};

CFTypeID CFURLGetTypeID(void)
{
    return TYPE_URL;
}

static bool stays_in_path(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           (c != '\0' && strchr("-._~!$&'()*+,;=:@/", c) != NULL);
}

static CFStringRef create_string(const char *path, bool is_absolute, bool is_directory)
{
    static const char hex[] = "0123456789ABCDEF", scheme[] = "file://";
    size_t length = strlen(path), at = 0;
    char *text = standin_alloc(sizeof scheme + length * 3 + 1);

    if (is_absolute) {
        memcpy(text, scheme, sizeof scheme - 1);
        at = sizeof scheme - 1;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)path[i];

        if (stays_in_path(c)) {
            text[at++] = (char)c;
        }
        else {
            text[at++] = '%';
            text[at++] = hex[c >> 4];
            text[at++] = hex[c & 15];
        }
    }
    if (is_directory && path[length - 1] != '/')
        text[at++] = '/';
    text[at] = '\0';

    CFStringRef string = CFStringCreateWithCString(NULL, text, kCFStringEncodingASCII);

    free(text);
    return string;
}

CFURLRef CFURLCreateFromFileSystemRepresentation(CFAllocatorRef allocator, const UInt8 *buffer,
                                                 CFIndex bufLen, Boolean isDirectory)
{
    if (bufLen < 0 || (buffer == NULL && bufLen > 0))
        standin_die("%s: %ld bytes at %p", __func__, (long)bufLen, (const void *)buffer);
    // NUL bytes at the end do no harm; inside a path they would cut it.
    while (bufLen > 0 && buffer[bufLen - 1] == '\0')
        bufLen--;
    if (bufLen == 0 || memchr(buffer, '\0', (size_t)bufLen) != NULL)
        return NULL;
    while (bufLen > 1 && buffer[bufLen - 1] == '/')
        bufLen--;

    struct __CFURL *url = (struct __CFURL *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_URL, sizeof *url - sizeof(CFRuntimeBase), NULL);

    if (url == NULL)
        return NULL;
    url->path = standin_alloc((size_t)bufLen + 1);
    memcpy(url->path, buffer, (size_t)bufLen);
    url->path[bufLen] = '\0';
    url->string = create_string(url->path, url->path[0] == '/', isDirectory);
    if (url->path[0] != '/') {
        url->directory = standin_alloc(DIRECTORY_MAX);
        if (getcwd(url->directory, DIRECTORY_MAX) == NULL)
            standin_die("%s: there is no current directory", __func__);
    }
    return url;
}

CFURLRef CFURLCreateWithFileSystemPath(CFAllocatorRef allocator, CFStringRef filePath,
                                       CFURLPathStyle pathStyle, Boolean isDirectory)
{
    size_t length;
    char *path = string_copy_utf8(filePath, &length);
    CFURLRef url = NULL;

    if (pathStyle != kCFURLPOSIXPathStyle)
        standin_die("%s: only POSIX paths are supported", __func__);
    if (path != NULL)
        url = CFURLCreateFromFileSystemRepresentation(allocator, (const UInt8 *)path,
                                                      (CFIndex)length, isDirectory);
    free(path);
    return url;
}

Boolean CFURLGetFileSystemRepresentation(CFURLRef url, Boolean resolveAgainstBase, UInt8 *buffer,
                                         CFIndex maxBufLen)
{
    standin_check(url, TYPE_URL, __func__);

    const char *directory = resolveAgainstBase && url->directory != NULL ? url->directory : "";
    size_t before = strlen(directory), length = strlen(url->path);
    bool slash = before > 0 && directory[before - 1] != '/';

    if (maxBufLen < 0 || before + slash + length + 1 > (size_t)maxBufLen)
        return false;
    memcpy(buffer, directory, before);
    if (slash)
        buffer[before++] = '/';
    memcpy(buffer + before, url->path, length + 1);
    return true;
}

CFStringRef CFURLGetString(CFURLRef anURL)
{
    standin_check(anURL, TYPE_URL, __func__);
    return anURL->string;
}
