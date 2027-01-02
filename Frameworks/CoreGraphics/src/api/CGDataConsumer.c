// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Sinks of bytes: a CFMutableData, a file, or the caller's functions.

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

#include "objects.h"

struct CGDataConsumer {
    CFRuntimeBase base;
    void *info;
    CGDataConsumerCallbacks callbacks;
};

static void consumer_finalize(CFTypeRef cf)
{
    const struct CGDataConsumer *consumer = cf;

    if (consumer->callbacks.releaseConsumer != NULL)
        consumer->callbacks.releaseConsumer(consumer->info);
}

static const CFRuntimeClass consumer_class = {
    .className = "CGDataConsumer",
    .finalize = consumer_finalize,
};

static CFTypeID consumer_type;
static pthread_once_t consumer_once = PTHREAD_ONCE_INIT;

static void consumer_register(void)
{
    consumer_type = _CFRuntimeRegisterClass(&consumer_class);
}

CFTypeID CGDataConsumerGetTypeID(void)
{
    pthread_once(&consumer_once, consumer_register);
    return consumer_type;
}

CGDataConsumerRef CGDataConsumerRetain(CGDataConsumerRef consumer)
{
    if (consumer != NULL)
        CFRetain(consumer);
    return consumer;
}

void CGDataConsumerRelease(CGDataConsumerRef consumer)
{
    if (consumer != NULL)
        CFRelease(consumer);
}

CGDataConsumerRef CGDataConsumerCreate(void *info, const CGDataConsumerCallbacks *cbks)
{
    CGDataConsumerRef consumer;

    if (cbks == NULL || cbks->putBytes == NULL)
        return NULL;
    consumer = object_create(CGDataConsumerGetTypeID(), sizeof(*consumer));
    if (consumer != NULL) {
        consumer->info = info;
        consumer->callbacks = *cbks;
    }
    return consumer;
}

static size_t data_put(void *info, const void *buffer, size_t count)
{
    CFDataAppendBytes(info, buffer, (CFIndex)count);
    return count;
}

static void data_release(void *info)
{
    CFRelease(info);
}

CGDataConsumerRef CGDataConsumerCreateWithCFData(CFMutableDataRef data)
{
    static const CGDataConsumerCallbacks callbacks = {data_put, data_release};
    CGDataConsumerRef consumer = data != NULL ? CGDataConsumerCreate(data, &callbacks) : NULL;

    if (consumer != NULL)
        CFRetain(data);
    return consumer;
}

static size_t file_put(void *info, const void *buffer, size_t count)
{
    int fd = (int)(intptr_t)info;
    size_t done = 0;

    while (done < count) {
        ssize_t written = write(fd, (const char *)buffer + done, count - done);

        if (written > 0)
            done += (size_t)written;
        else if (written == 0 || errno != EINTR)
            break;
    }
    return done;
}

static void file_release(void *info)
{
    close((int)(intptr_t)info);
}

// Creates the file, or empties it, at once.
CGDataConsumerRef CGDataConsumerCreateWithURL(CFURLRef url)
{
    static const CGDataConsumerCallbacks callbacks = {file_put, file_release};
    UInt8 path[PATH_MAX];
    CGDataConsumerRef consumer;
    int fd;

    if (url == NULL || !CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)))
        return NULL;
    fd = open((const char *)path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0)
        return NULL;
    consumer = CGDataConsumerCreate((void *)(intptr_t)fd, &callbacks);
    if (consumer == NULL)
        close(fd);
    return consumer;
}

bool consumer_put(CGDataConsumerRef consumer, const void *bytes, size_t size)
{
    return consumer->callbacks.putBytes(consumer->info, bytes, size) == size;
}
