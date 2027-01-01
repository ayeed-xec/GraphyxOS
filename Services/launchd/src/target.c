/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The targets of launchctl(1). It uses nothing but libc, because
 * Commands/launchctl compiles it too.
 */

#include "target.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The last uid_t means "no user" in setreuid(2) and chown(2), so nobody has it. */
#define UID_LAST (UINT32_MAX - 1)

_Static_assert(sizeof(uid_t) == 4 && sizeof(pid_t) == 4, "the bounds below are 32 bits wide");

static bool starts_with(const char **at, const char *prefix)
{
    size_t length = strlen(prefix);

    if (strncmp(*at, prefix, length) != 0) {
        return false;
    }
    *at += length;
    return true;
}

/* One spelling for each number, so that a target has one text. max is below 2^32. */
static bool read_number(const char **at, uint64_t max, uint64_t *number)
{
    const char *c = *at;
    uint64_t value = 0;

    if (*c < '0' || *c > '9' || (c[0] == '0' && c[1] >= '0' && c[1] <= '9')) {
        return false;
    }
    for (; *c >= '0' && *c <= '9'; c++) {
        value = value * 10 + (uint64_t)(*c - '0');
        if (value > max) {
            return false;
        }
    }
    *at = c;
    *number = value;
    return true;
}

bool target_label_valid(const char *label)
{
    size_t length = 0;

    if (label == NULL) {
        return false;
    }
    /* Not isprint(3): it follows the locale of whoever runs launchctl. */
    for (; label[length] != '\0'; length++) {
        if (length == LABEL_MAX - 1 || label[length] < ' ' || label[length] > '~' ||
            label[length] == '/') {
            return false;
        }
    }
    return length != 0;
}

int target_parse(const char *text, struct target *out)
{
    struct target target;
    const char *at = text;
    uint64_t number = 0;

    if (text == NULL) {
        return EINVAL;
    }
    memset(&target, 0, sizeof(target));
    if (starts_with(&at, "login/") || starts_with(&at, "session/")) {
        return ENOTSUP;
    }
    if (starts_with(&at, "system")) {
        target.kind = DOMAIN_SYSTEM;
    }
    else if (starts_with(&at, "pid/")) {
        /* Process 0 is the kernel's. */
        if (!read_number(&at, INT32_MAX, &number) || number == 0) {
            return EINVAL;
        }
        target.kind = DOMAIN_PID;
        target.pid = (pid_t)number;
    }
    else {
        if (starts_with(&at, "user/")) {
            target.kind = DOMAIN_USER;
        }
        else if (starts_with(&at, "gui/")) {
            target.kind = DOMAIN_GUI;
        }
        else {
            return EINVAL;
        }
        if (!read_number(&at, UID_LAST, &number)) {
            return EINVAL;
        }
        target.uid = (uid_t)number;
    }
    if (*at == '/') {
        at++;
        if (!target_label_valid(at)) {
            return EINVAL;
        }
        memcpy(target.label, at, strlen(at));
    }
    else if (*at != '\0') {
        return EINVAL;
    }
    *out = target;
    return 0;
}

size_t target_format(const struct target *target, char text[TARGET_MAX])
{
    const char *slash = target->label[0] != '\0' ? "/" : "";
    int label = LABEL_MAX - 1;
    int length = 0;

    text[0] = '\0';
    switch (target->kind) {
    case DOMAIN_SYSTEM:
        length = snprintf(text, TARGET_MAX, "system%s%.*s", slash, label, target->label);
        break;
    case DOMAIN_USER:
        length = snprintf(text, TARGET_MAX, "user/%u%s%.*s", (unsigned)target->uid, slash, label,
                          target->label);
        break;
    case DOMAIN_GUI:
        length = snprintf(text, TARGET_MAX, "gui/%u%s%.*s", (unsigned)target->uid, slash, label,
                          target->label);
        break;
    case DOMAIN_PID:
        length = snprintf(text, TARGET_MAX, "pid/%d%s%.*s", (int)target->pid, slash, label,
                          target->label);
        break;
    }
    return length > 0 ? (size_t)length : 0;
}
