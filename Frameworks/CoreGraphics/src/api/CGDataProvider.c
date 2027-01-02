// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Sources of bytes: memory, a CFData, a file, a part of another provider, or the caller's
// functions. When those functions are called, and with what, is measured (coregraphics/data).

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "objects.h"

enum provider_kind {
    PROVIDER_MEMORY,
    PROVIDER_DATA,
    PROVIDER_FILE,
    PROVIDER_PART,
    PROVIDER_SEQUENTIAL,
    PROVIDER_DIRECT,
};

struct CGDataProvider {
    CFRuntimeBase base;
    enum provider_kind kind;
    void *info;
    size_t size;
    union {
        struct {
            const void *bytes;
            CGDataProviderReleaseDataCallback release;
        } memory;
        CFDataRef data;
        char *path;
        struct {
            CGDataProviderRef parent; // never a part itself
            size_t offset, limit;     // at most `limit` bytes from there on
        } part;
        CGDataProviderSequentialCallbacks sequential;
        CGDataProviderDirectCallbacks direct;
    };
};

static void provider_finalize(CFTypeRef cf)
{
    struct CGDataProvider *provider = (struct CGDataProvider *)cf;

    switch (provider->kind) {
    case PROVIDER_MEMORY:
        if (provider->memory.release != NULL)
            provider->memory.release(provider->info, provider->memory.bytes, provider->size);
        break;
    case PROVIDER_DATA:
        if (provider->data != NULL)
            CFRelease(provider->data);
        break;
    case PROVIDER_FILE:
        free(provider->path);
        break;
    case PROVIDER_PART:
        CGDataProviderRelease(provider->part.parent);
        break;
    case PROVIDER_SEQUENTIAL:
        if (provider->sequential.releaseInfo != NULL)
            provider->sequential.releaseInfo(provider->info);
        break;
    case PROVIDER_DIRECT:
        if (provider->direct.releaseInfo != NULL)
            provider->direct.releaseInfo(provider->info);
        break;
    }
}

static const CFRuntimeClass provider_class = {
    .className = "CGDataProvider",
    .finalize = provider_finalize,
};

static CFTypeID provider_type;
static pthread_once_t provider_once = PTHREAD_ONCE_INIT;

static void provider_register(void)
{
    provider_type = _CFRuntimeRegisterClass(&provider_class);
}

CFTypeID CGDataProviderGetTypeID(void)
{
    pthread_once(&provider_once, provider_register);
    return provider_type;
}

CGDataProviderRef CGDataProviderRetain(CGDataProviderRef provider)
{
    if (provider != NULL)
        CFRetain(provider);
    return provider;
}

void CGDataProviderRelease(CGDataProviderRef provider)
{
    if (provider != NULL)
        CFRelease(provider);
}

// ---- making ----

static CGDataProviderRef provider_create(enum provider_kind kind, void *info, size_t size)
{
    CGDataProviderRef provider = object_create(CGDataProviderGetTypeID(), sizeof(*provider));

    if (provider != NULL) {
        provider->kind = kind;
        provider->info = info;
        provider->size = size;
    }
    return provider;
}

// The structures of callbacks carry a version, which is 0.
CGDataProviderRef CGDataProviderCreateSequential(void *info,
                                                 const CGDataProviderSequentialCallbacks *callbacks)
{
    CGDataProviderRef provider;

    if (callbacks == NULL || callbacks->version != 0 || callbacks->getBytes == NULL)
        return NULL;
    provider = provider_create(PROVIDER_SEQUENTIAL, info, 0);
    if (provider != NULL)
        provider->sequential = *callbacks;
    return provider;
}

CGDataProviderRef CGDataProviderCreateDirect(void *info, off_t size,
                                             const CGDataProviderDirectCallbacks *callbacks)
{
    CGDataProviderRef provider;

    if (callbacks == NULL || callbacks->version != 0 || size < 0 ||
        (callbacks->getBytePointer == NULL && callbacks->getBytesAtPosition == NULL))
        return NULL;
    provider = provider_create(PROVIDER_DIRECT, info, (size_t)size);
    if (provider != NULL)
        provider->direct = *callbacks;
    return provider;
}

CGDataProviderRef CGDataProviderCreateWithData(void *info, const void *data, size_t size,
                                               CGDataProviderReleaseDataCallback releaseData)
{
    CGDataProviderRef provider;

    if (data == NULL && size != 0)
        return NULL;
    provider = provider_create(PROVIDER_MEMORY, info, size);
    if (provider != NULL) {
        provider->memory.bytes = data;
        provider->memory.release = releaseData;
    }
    return provider;
}

// The CFData is kept and not copied. When it can change, its bytes are those of the moment they are
// asked for, and never more of them than there are now.
CGDataProviderRef CGDataProviderCreateWithCFData(CFDataRef data)
{
    CGDataProviderRef provider;

    if (data == NULL)
        return NULL;
    provider = provider_create(PROVIDER_DATA, (void *)data, (size_t)CFDataGetLength(data));
    if (provider != NULL)
        provider->data = CFRetain(data);
    return provider;
}

// The file must be there to be read, and not be empty; its bytes are read when they are wanted.
CGDataProviderRef CGDataProviderCreateWithFilename(const char *filename)
{
    CGDataProviderRef provider;
    struct stat info;
    char *path;

    if (filename == NULL || access(filename, R_OK) != 0 || stat(filename, &info) != 0 ||
        !S_ISREG(info.st_mode) || info.st_size <= 0 || (path = strdup(filename)) == NULL)
        return NULL;
    provider = provider_create(PROVIDER_FILE, NULL, 0);
    if (provider != NULL)
        provider->path = path;
    else
        free(path);
    return provider;
}

CGDataProviderRef CGDataProviderCreateWithURL(CFURLRef url)
{
    UInt8 path[PATH_MAX];

    if (url == NULL || !CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)))
        return NULL;
    return CGDataProviderCreateWithFilename((const char *)path);
}

// A part of a part is one of the whole, so that parts of parts never become a chain.
CGDataProviderRef provider_create_part(CGDataProviderRef parent, size_t offset, size_t size)
{
    CGDataProviderRef provider = provider_create(PROVIDER_PART, NULL, size);
    size_t limit = size;

    if (parent->kind == PROVIDER_PART) {
        size_t most = parent->part.limit;

        // Nothing beyond the end of the part between them.
        offset = offset < most ? offset : most;
        limit = limit < most - offset ? limit : most - offset;
        offset += parent->part.offset;
        parent = parent->part.parent;
    }
    if (provider != NULL) {
        provider->part.limit = limit;
        provider->part.parent = CGDataProviderRetain(parent);
        provider->part.offset = offset;
    }
    return provider;
}

// What was given belongs to the caller only where the caller also gave the functions that use it,
// or a CFData. The others answer with an address that means nothing outside this file.
void *CGDataProviderGetInfo(CGDataProviderRef provider)
{
    if (provider == NULL)
        return NULL;
    switch (provider->kind) {
    case PROVIDER_SEQUENTIAL:
    case PROVIDER_DIRECT:
    case PROVIDER_DATA:
        return provider->info;
    default:
        return &provider->kind;
    }
}

// ---- reading ----

static CFDataRef file_read(const char *path)
{
    CFMutableDataRef data = NULL;
    struct stat info;
    size_t size, done = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);

    if (fd < 0)
        return NULL;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0 &&
        (data = CFDataCreateMutable(NULL, 0)) != NULL) {
        size = (size_t)info.st_size;
        CFDataSetLength(data, (CFIndex)size);
        if (CFDataGetLength(data) != (CFIndex)size) {
            CFRelease(data);
            data = NULL;
        }
        while (data != NULL && done < size) {
            ssize_t got = read(fd, CFDataGetMutableBytePtr(data) + done, size - done);

            if (got > 0) {
                done += (size_t)got;
            }
            else if (got == 0) { // the file became shorter
                CFDataSetLength(data, (CFIndex)done);
                break;
            }
            else if (errno != EINTR) {
                CFRelease(data);
                data = NULL;
            }
        }
    }
    close(fd);
    return data;
}

// From the start, until the caller's function has no more, and back to the start. Each call asks
// for what is left of a block.
static CFDataRef sequential_read(CGDataProviderRef provider)
{
    enum { BLOCK = 65536 };
    const CGDataProviderSequentialCallbacks *from = &provider->sequential;
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
    uint8_t *block = malloc(BLOCK);
    size_t used = 0, got;

    if (data == NULL || block == NULL) {
        if (data != NULL)
            CFRelease(data);
        free(block);
        return NULL;
    }
    if (from->rewind != NULL)
        from->rewind(provider->info);
    while ((got = from->getBytes(provider->info, block + used, BLOCK - used)) != 0 &&
           got <= BLOCK - used) {
        used += got;
        if (used == BLOCK) {
            CFDataAppendBytes(data, block, BLOCK);
            used = 0;
        }
    }
    CFDataAppendBytes(data, block, (CFIndex)used);
    free(block);
    if (from->rewind != NULL)
        from->rewind(provider->info);
    return data;
}

static CFDataRef direct_read(CGDataProviderRef provider)
{
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);
    size_t done = 0;

    if (data == NULL)
        return NULL;
    CFDataSetLength(data, (CFIndex)provider->size);
    if (CFDataGetLength(data) != (CFIndex)provider->size) {
        CFRelease(data);
        return NULL;
    }
    while (done < provider->size) {
        size_t got = provider->direct.getBytesAtPosition(provider->info,
                                                         CFDataGetMutableBytePtr(data) + done,
                                                         (off_t)done, provider->size - done);

        if (got == 0 || got > provider->size - done) {
            CFDataSetLength(data, (CFIndex)done);
            break;
        }
        done += got;
    }
    return data;
}

bool provider_size_known(CGDataProviderRef provider, size_t *size)
{
    if (provider->kind == PROVIDER_FILE || provider->kind == PROVIDER_SEQUENTIAL)
        return false;
    *size = provider->size;
    return true;
}

bool provider_bytes_get(CGDataProviderRef provider, struct provider_bytes *bytes)
{
    *bytes = (struct provider_bytes){0};
    if (provider == NULL)
        return false;
    switch (provider->kind) {
    case PROVIDER_MEMORY:
        bytes->bytes = provider->memory.bytes;
        bytes->size = provider->size;
        return true;
    case PROVIDER_DATA:
        bytes->bytes = CFDataGetBytePtr(provider->data);
        bytes->size = (size_t)CFDataGetLength(provider->data);
        if (bytes->size > provider->size)
            bytes->size = provider->size;
        return true;
    case PROVIDER_PART:
        if (!provider_bytes_get(provider->part.parent, bytes))
            return false;
        // The parent may have fewer bytes than its image needs.
        if (provider->part.offset > bytes->size) {
            bytes->size = 0;
            return true;
        }
        bytes->bytes += provider->part.offset;
        bytes->size -= provider->part.offset;
        if (bytes->size > provider->part.limit)
            bytes->size = provider->part.limit;
        return true;
    case PROVIDER_FILE:
        bytes->copy = file_read(provider->path);
        break;
    case PROVIDER_SEQUENTIAL:
        bytes->copy = sequential_read(provider);
        break;
    case PROVIDER_DIRECT:
        if (provider->direct.getBytePointer != NULL) {
            bytes->borrowed = provider->direct.getBytePointer(provider->info);
            if (bytes->borrowed != NULL) {
                bytes->bytes = bytes->borrowed;
                bytes->size = provider->size;
                return true;
            }
        }
        if (provider->direct.getBytesAtPosition != NULL)
            bytes->copy = direct_read(provider);
        break;
    }
    if (bytes->copy == NULL)
        return false;
    bytes->bytes = CFDataGetBytePtr(bytes->copy);
    bytes->size = (size_t)CFDataGetLength(bytes->copy);
    return true;
}

void provider_bytes_release(CGDataProviderRef provider, struct provider_bytes *bytes)
{
    while (provider->kind == PROVIDER_PART)
        provider = provider->part.parent;
    if (bytes->copy != NULL)
        CFRelease(bytes->copy);
    if (bytes->borrowed != NULL && provider->direct.releaseBytePointer != NULL)
        provider->direct.releaseBytePointer(provider->info, bytes->borrowed);
    *bytes = (struct provider_bytes){0};
}

// ---- lending ----

static const void *lender_retain(const void *info)
{
    return CGDataProviderRetain((CGDataProviderRef)info);
}

static void lender_release(const void *info)
{
    CGDataProviderRelease((CGDataProviderRef)info);
}

static void lent_return(void *bytes, void *info)
{
    CGDataProviderRef provider = info;

    if (provider->kind == PROVIDER_DIRECT && provider->direct.releaseBytePointer != NULL)
        provider->direct.releaseBytePointer(provider->info, bytes);
}

// A CFData with the provider's own bytes. It keeps the provider, and gives a pointer that was
// lent back when it is released itself. NULL without memory; the pointer then is still lent.
static CFDataRef provider_lend(CGDataProviderRef provider, const void *bytes, size_t size)
{
    CFAllocatorContext context = {
        .info = provider,
        .retain = lender_retain,
        .release = lender_release,
        .deallocate = lent_return,
    };
    CFAllocatorRef lender = CFAllocatorCreate(NULL, &context);
    CFDataRef data;

    if (lender == NULL)
        return NULL;
    data = CFDataCreateWithBytesNoCopy(NULL, bytes, (CFIndex)size, lender);
    CFRelease(lender);
    return data;
}

// The bytes of a CFData that can change are copied: its buffer may move, and what was returned here
// would then point to memory that is gone. A copy of one that cannot change is that one itself.
static CFDataRef data_copy(CGDataProviderRef provider, size_t size)
{
    CFDataRef copy = CFDataCreateCopy(NULL, provider->data), part;

    if (copy != provider->data && (copy == NULL || (size_t)CFDataGetLength(copy) == size))
        return copy;
    if (copy == provider->data && size > 0)
        part = provider_lend(provider, CFDataGetBytePtr(copy), size);
    else
        part = CFDataCreate(NULL, CFDataGetBytePtr(copy), (CFIndex)size);
    CFRelease(copy);
    return part;
}

CFDataRef CGDataProviderCopyData(CGDataProviderRef provider)
{
    struct provider_bytes bytes;
    CFDataRef data;

    if (!provider_bytes_get(provider, &bytes))
        return NULL;
    if (bytes.copy != NULL && bytes.bytes == CFDataGetBytePtr(bytes.copy) &&
        bytes.size == (size_t)CFDataGetLength(bytes.copy))
        return bytes.copy;
    if (provider->kind == PROVIDER_DATA)
        return data_copy(provider, bytes.size);
    if (bytes.size > 0 &&
        (provider->kind == PROVIDER_MEMORY || provider->kind == PROVIDER_DIRECT) &&
        (data = provider_lend(provider, bytes.bytes, bytes.size)) != NULL)
        return data;
    data = CFDataCreate(NULL, bytes.bytes, (CFIndex)bytes.size);
    provider_bytes_release(provider, &bytes);
    return data;
}
