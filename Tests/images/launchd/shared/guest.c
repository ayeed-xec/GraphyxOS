/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "guest.h"

#include <errno.h>
#include <fcntl.h>
#include <mach/task_info.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MARKER_DIR "/private/tmp"

/* Opens a file for a marker; until /private/tmp is mounted the root is read-only. */
static int marker_open(const char *path)
{
    int tries;

    for (tries = 0; tries < 1000; tries++) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

        if (fd >= 0) {
            return fd;
        }
        if (errno != EROFS && errno != ENOENT) {
            return -1;
        }
        usleep(10000);
    }
    return -1;
}

void mark_done(const char *tag)
{
    char path[256];
    int fd;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    fd = marker_open(path);
    if (fd >= 0) {
        close(fd);
    }
}

void mark_done_with(const char *tag, const char *text)
{
    char path[256];
    char unfinished[256];
    size_t length = strlen(text);
    int fd;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    snprintf(unfinished, sizeof(unfinished), "%s/new-%s", MARKER_DIR, tag);
    fd = marker_open(unfinished);
    if (fd < 0) {
        return;
    }
    if (write(fd, text, length) == (ssize_t)length) {
        (void)rename(unfinished, path);
    }
    close(fd);
}

int marker_exists(const char *tag)
{
    char path[256];
    struct stat st;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    return stat(path, &st) == 0;
}

int marker_read(const char *tag, char *text, size_t size)
{
    char path[256];
    ssize_t length;
    int fd;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    length = read(fd, text, size - 1);
    close(fd);
    if (length < 0) {
        return -1;
    }
    text[length] = '\0';
    return 0;
}

mach_port_t make_reply_port(void)
{
    mach_port_options_t options = {.flags = MPO_REPLY_PORT};
    mach_port_t port = MACH_PORT_NULL;
    kern_return_t kr = mach_port_construct(mach_task_self(), &options, 0, &port);

    return kr == KERN_SUCCESS ? port : MACH_PORT_NULL;
}

static int port_count(task_t task, unsigned *count)
{
    mach_port_name_array_t names = NULL;
    mach_port_type_array_t types = NULL;
    mach_msg_type_number_t namesCnt = 0;
    mach_msg_type_number_t typesCnt = 0;
    kern_return_t kr;

    kr = mach_port_names(task, &names, &namesCnt, &types, &typesCnt);
    if (kr != KERN_SUCCESS) {
        return -1;
    }
    *count = (unsigned)namesCnt;
    if (names != NULL && namesCnt > 0) {
        (void)vm_deallocate(mach_task_self(), (vm_address_t)names, namesCnt * sizeof(*names));
    }
    if (types != NULL && typesCnt > 0) {
        (void)vm_deallocate(mach_task_self(), (vm_address_t)types, typesCnt * sizeof(*types));
    }
    return 0;
}

static int resident_bytes(task_t task, uint64_t *bytes)
{
    task_basic_info_64_data_t info;
    mach_msg_type_number_t count = TASK_BASIC_INFO_64_COUNT;
    kern_return_t kr;

    memset(&info, 0, sizeof(info));
    kr = task_info(task, TASK_BASIC_INFO_64, (task_info_t)&info, &count);
    if (kr != KERN_SUCCESS) {
        return -1;
    }
    *bytes = (uint64_t)info.resident_size;
    return 0;
}

int task_usage(task_t task, unsigned *ports, uint64_t *bytes)
{
    return port_count(task, ports) == 0 && resident_bytes(task, bytes) == 0 ? 0 : -1;
}
