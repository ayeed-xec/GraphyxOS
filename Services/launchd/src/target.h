/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The targets of launchctl(1): "system", "user/501", "gui/501/com.example.job".
 * Kernel-free, and shared with Commands/launchctl.
 */

#ifndef LAUNCHD_TARGET_H
#define LAUNCHD_TARGET_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define LABEL_MAX 256

enum domain_kind {
    DOMAIN_SYSTEM,
    DOMAIN_USER,
    DOMAIN_GUI,
    DOMAIN_PID,
};

struct target {
    enum domain_kind kind;
    uid_t uid;             /* DOMAIN_USER, DOMAIN_GUI */
    pid_t pid;             /* DOMAIN_PID */
    char label[LABEL_MAX]; /* empty: the domain itself */
};

#define TARGET_MAX (LABEL_MAX + 32)

/*
 * Returns 0, EINVAL for what is no target, or ENOTSUP for "login/" and
 * "session/". Numbers are decimal, without sign, space or leading zero, and fit
 * the type. A label is 1 to LABEL_MAX - 1 printable bytes other than '/'.
 */
int target_parse(const char *text, struct target *out);
/* Writes the text of the target and returns its length. */
size_t target_format(const struct target *target, char text[TARGET_MAX]);
bool target_label_valid(const char *label);

#endif
