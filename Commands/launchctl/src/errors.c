/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "launchctl.h"
#include "parse.h"
#include "texts.h"

#include <string.h>

/* pending-probe R95 */
static const struct {
    int number;
    const char *text;
} own[] = {
    {LAUNCHD_NO_DOMAIN, TEXT_ERROR_NO_DOMAIN},
    {LAUNCHD_NO_SERVICE, TEXT_ERROR_NO_SERVICE},
    {LAUNCHD_DISABLED, TEXT_ERROR_DISABLED},
    {LAUNCHD_WRONG_SESSION, TEXT_ERROR_SESSION},
};

/* The last errno value of Darwin, <sys/errno.h>. strerror has a text for any number. */
#define ERRNO_LAST 107
/* The codes of <bootstrap_priv.h>. */
#define BOOTSTRAP_FIRST 1100
#define BOOTSTRAP_LAST 1105

const char *error_text(struct context *c, enum error_domain domain, int64_t code, bool *known)
{
    const char *text = NULL;

    *known = true;
    if (domain == ERROR_ANY) {
        for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
            if (own[i].number == code) {
                return own[i].text;
            }
        }
    }
    if (domain == ERROR_ANY || domain == ERROR_POSIX) {
        if (code >= 0 && code <= ERRNO_LAST) {
            return strerror((int)code);
        }
    }
    if (domain == ERROR_ANY && code >= BOOTSTRAP_FIRST && code <= BOOTSTRAP_LAST) {
        domain = ERROR_BOOTSTRAP;
    }
    else if (domain == ERROR_ANY && (code < 0 || code > UINT16_MAX)) {
        /* Mach errors have their system and subsystem in the upper bits. */
        domain = ERROR_MACH;
    }
    if ((domain == ERROR_MACH || domain == ERROR_BOOTSTRAP) && code >= INT32_MIN &&
        code <= INT32_MAX) {
        text = c->platform->system_error(c->platform->ctx, domain, (int32_t)code);
    }
    if (text != NULL) {
        return text;
    }
    *known = false;
    return TEXT_ERROR_UNKNOWN;
}

int command_error(struct context *c, int argc, char **argv)
{
    static const struct {
        const char *name;
        enum error_domain domain;
    } domains[] = {{"posix", ERROR_POSIX}, {"mach", ERROR_MACH}, {"bootstrap", ERROR_BOOTSTRAP}};
    enum error_domain domain = ERROR_ANY;
    const char *text;
    int32_t code;
    bool known;

    if (argc == 2) {
        for (size_t i = 0; i < sizeof(domains) / sizeof(domains[0]); i++) {
            if (strcmp(argv[0], domains[i].name) == 0) {
                domain = domains[i].domain;
            }
        }
        if (domain == ERROR_ANY) {
            return usage(c);
        }
    }
    else if (argc != 1) {
        return usage(c);
    }
    if (!parse_error_code(argv[argc - 1], &code)) {
        output(c->err, TEXT_BAD_ERROR_CODE, argv[argc - 1]);
        return STATUS_USAGE;
    }
    text = error_text(c, domain, code, &known);
    output(known ? c->out : c->err, TEXT_ERROR_LINE, (long long)code, text);
    return known ? 0 : STATUS_FAILED;
}
