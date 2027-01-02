/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * What a log handle is: an object of the class OS_os_log, whose first three fields are
 * those of every os object (os/object_private.h). log_object.m has the class and
 * _os_log_default.
 */

#ifndef LOG_OBJECT_H
#define LOG_OBJECT_H

struct os_log_s {
    const void *isa;
    int volatile references;
    int volatile outside_references;
    struct os_log_s *next;
    char *subsystem;
    char *category;
};

/*
 * A handle without names. Nothing that holds it frees it: retain and release do nothing.
 * os_log_create() destroys one only if nobody has seen it.
 */
__attribute__((visibility("hidden"))) struct os_log_s *log_object_create(void);
__attribute__((visibility("hidden"))) void log_object_destroy(struct os_log_s *log);

#endif /* LOG_OBJECT_H */
