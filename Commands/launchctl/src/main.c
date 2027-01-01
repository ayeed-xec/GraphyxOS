/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* launchctl(1) on the system it is made for. */

#include "launchctl.h"
#include "transport.h"
#include "xpc_values.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* What enter_user puts aside. */
static struct {
    gid_t group;
    gid_t groups[NGROUPS_MAX];
    int count;
} saved;

static int plist_label(void *ctx, const void *bytes, size_t length, char label[LABEL_MAX])
{
    (void)ctx;
    return xpc_plist_label(bytes, length, label);
}

static const struct passwd *account(uid_t uid, int *error)
{
    const struct passwd *entry;

    errno = 0;
    entry = getpwuid(uid);
    *error = entry != NULL ? 0 : errno != 0 ? errno : ENOENT;
    return entry;
}

static int home_directory(void *ctx, uid_t uid, char *path, size_t size)
{
    int error;
    const struct passwd *entry = account(uid, &error);

    (void)ctx;
    if (entry == NULL) {
        return error;
    }
    return strlcpy(path, entry->pw_dir, size) < size ? 0 : ENAMETOOLONG;
}

static void leave_user(void *ctx)
{
    (void)ctx;
    /* Going on with half of another user's rights would be worse than to stop. */
    if (seteuid(0) != 0 || setegid(saved.group) != 0 || setgroups(saved.count, saved.groups) != 0) {
        abort();
    }
}

static int enter_user(void *ctx, uid_t uid)
{
    int error;
    const struct passwd *entry = account(uid, &error);
    gid_t group;

    if (entry == NULL) {
        return error;
    }
    group = entry->pw_gid;
    saved.group = getegid();
    saved.count = getgroups(NGROUPS_MAX, saved.groups);
    if (saved.count < 0) {
        return errno;
    }
    /* The user's own group and no other: less than the user has, and never more. */
    if (setgroups(1, &group) != 0 || setegid(group) != 0 || seteuid(uid) != 0) {
        error = errno;
        leave_user(ctx);
        return error;
    }
    return 0;
}

static const char *system_error(void *ctx, enum error_domain domain, int32_t code)
{
    (void)ctx;
    return domain == ERROR_BOOTSTRAP ? bootstrap_strerror(code) : mach_error_string(code);
}

int main(int argc, char **argv)
{
    static const struct system platform = {
        .send = transport_send,
        .plist_label = plist_label,
        .home_directory = home_directory,
        .enter_user = enter_user,
        .leave_user = leave_user,
        .system_error = system_error,
    };
    struct context c = {
        .platform = &platform,
        .euid = geteuid(),
        .root = "",
        .out = stdout,
        .err = stderr,
    };

    return launchctl_run(&c, argc, argv);
}
