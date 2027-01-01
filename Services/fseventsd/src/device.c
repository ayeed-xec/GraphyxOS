/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "device.h"

#include <string.h>

/* bsd/sys/fsevents.h */
enum {
    ARG_STRING = 0x0002,
    ARG_INT64 = 0x0005,
    ARG_FINFO = 0x000c,
    ARG_DONE = 0xb33f,
    TYPE_MASK = 0x0fff,
    FLAG_SHIFT = 12,
};

/* What FSE_ARG_FINFO holds: fse_info without its nlink (KFSE_INFO_COPYSIZE). */
struct file_info {
    uint64_t ino;
    int32_t dev;
    uint32_t mode;
    uint32_t uid;
    uint32_t document;
};
_Static_assert(sizeof(struct file_info) == 24, "the kernel's layout");

struct reader {
    const unsigned char *bytes;
    size_t left;
};

static bool take(struct reader *from, void *to, size_t size)
{
    if (from->left < size) {
        return false;
    }
    memcpy(to, from->bytes, size);
    from->bytes += size;
    from->left -= size;
    return true;
}

static bool take_path(struct device_event *event, const unsigned char *bytes, size_t size)
{
    struct device_file *file;

    if (event->files == 2 || size < 2 || size > DEVICE_PATH_MAX || bytes[0] != '/' ||
        memchr(bytes, 0, size) != bytes + size - 1) {
        return false;
    }
    file = &event->file[event->files++];
    file->path = (const char *)bytes;
    file->length = size - 1;
    return true;
}

/* The information is that of the path before it. */
static bool take_information(struct device_event *event, const unsigned char *bytes, size_t size)
{
    struct device_file *file;
    struct file_info info;

    if (size != sizeof(info) || event->files == 0 || event->file[event->files - 1].known) {
        return false;
    }
    memcpy(&info, bytes, sizeof(info));
    file = &event->file[event->files - 1];
    file->known = true;
    file->ino = info.ino;
    file->dev = info.dev;
    file->mode = info.mode;
    file->uid = info.uid;
    return true;
}

static bool take_argument(struct device_event *event, uint16_t kind, const unsigned char *bytes,
                          size_t size)
{
    switch (kind) {
    case ARG_STRING:
        return take_path(event, bytes, size);
    case ARG_FINFO:
        return take_information(event, bytes, size);
    case ARG_INT64:
        if (size != sizeof(event->time)) {
            return false;
        }
        memcpy(&event->time, bytes, size);
        return true;
    default:
        return true;
    }
}

enum device_result device_next(const void *buffer, size_t length, size_t *at,
                               struct device_event *event)
{
    struct reader from = {(const unsigned char *)buffer + *at, length - *at};
    uint32_t type;

    if (from.left == 0) {
        return DEVICE_END;
    }
    memset(event, 0, sizeof(*event));
    if (!take(&from, &type, sizeof(type)) || !take(&from, &event->pid, sizeof(event->pid))) {
        return DEVICE_MALFORMED;
    }
    event->type = type & TYPE_MASK;
    event->flags = type >> FLAG_SHIFT;
    for (;;) {
        uint16_t kind;
        uint16_t size;

        if (!take(&from, &kind, sizeof(kind))) {
            return DEVICE_MALFORMED;
        }
        if (kind == ARG_DONE) {
            *at = length - from.left;
            return DEVICE_EVENT;
        }
        if (!take(&from, &size, sizeof(size)) || from.left < size ||
            !take_argument(event, kind, from.bytes, size)) {
            return DEVICE_MALFORMED;
        }
        from.bytes += size;
        from.left -= size;
    }
}
