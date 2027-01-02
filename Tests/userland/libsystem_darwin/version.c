/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs os_system_version_get_current_version on the build host with a kernel whose
 * answer the test chooses. A failed call must leave the caller's numbers alone: the
 * Swift runtime does not look at the result.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

struct version {
    unsigned int major, minor, patch;
};

int os_system_version_get_current_version(struct version *version);

static const char *kernel_text;
static size_t kernel_size;

int sysctlbyname(const char *name, void *old, size_t *old_size, void *new, size_t new_size)
{
    if (strcmp(name, "kern.osproductversion") != 0 || new != NULL || new_size != 0) {
        errno = EINVAL;
        return -1;
    }
    if (kernel_text == NULL) {
        errno = EPERM;
        return -1;
    }
    if (*old_size < kernel_size) {
        errno = ENOMEM;
        return -1;
    }
    memcpy(old, kernel_text, kernel_size);
    *old_size = kernel_size;
    return 0;
}

static const struct {
    const char *text;
    struct version version;
    int error;
} cases[] = {
    {"26.5", {26, 5, 0}, 0},
    {"26.5.1", {26, 5, 1}, 0},
    {"26", {26, 0, 0}, 0},
    {"10.15.07", {10, 15, 7}, 0},
    {"4294967295.0.0", {4294967295u, 0, 0}, 0},
    {"4294967296.0.0", {7, 7, 7}, ENOENT},
    {"", {7, 7, 7}, ENOENT},
    {"26.", {7, 7, 7}, ENOENT},
    {".5", {7, 7, 7}, ENOENT},
    {"26..5", {7, 7, 7}, ENOENT},
    {"26.5.1.2", {7, 7, 7}, ENOENT},
    {"26.5 ", {7, 7, 7}, ENOENT},
    {"-26.5", {7, 7, 7}, ENOENT},
    {"26.5b", {7, 7, 7}, ENOENT},
    {NULL, {7, 7, 7}, EPERM},
};

static int check(const char *text, size_t size, struct version want, int error)
{
    struct version got = {7, 7, 7};
    int result;

    kernel_text = text;
    kernel_size = size;
    errno = 0;
    result = os_system_version_get_current_version(&got);
    if (result == (error == 0 ? 0 : -1) && (error == 0 || errno == error) &&
        memcmp(&got, &want, sizeof(got)) == 0) {
        return 0;
    }
    printf("\"%s\": result %d, errno %d, version %u.%u.%u\n", text == NULL ? "(none)" : text,
           result, errno, got.major, got.minor, got.patch);
    return 1;
}

int main(void)
{
    int failed = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t size = cases[i].text == NULL ? 0 : strlen(cases[i].text) + 1;

        failed += check(cases[i].text, size, cases[i].version, cases[i].error);
    }
    /* An answer with no byte at all, and one without its NUL. */
    failed += check("", 0, (struct version){7, 7, 7}, ENOENT);
    failed += check("26.5", 4, (struct version){7, 7, 7}, ENOENT);
    if (failed == 0) {
        puts("version: ok");
    }
    return failed != 0;
}
