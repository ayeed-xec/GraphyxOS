/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "parse.h"

#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

/* Darwin has 31 signals, and NSIG is one more. */
#define SIGNAL_LAST 31

static const struct {
    const char *name;
    int number;
} signals[] = {
    {"HUP", SIGHUP},     {"INT", SIGINT},       {"QUIT", SIGQUIT}, {"ILL", SIGILL},
    {"TRAP", SIGTRAP},   {"ABRT", SIGABRT},     {"IOT", SIGIOT},   {"FPE", SIGFPE},
    {"KILL", SIGKILL},   {"BUS", SIGBUS},       {"SEGV", SIGSEGV}, {"SYS", SIGSYS},
    {"PIPE", SIGPIPE},   {"ALRM", SIGALRM},     {"TERM", SIGTERM}, {"URG", SIGURG},
    {"STOP", SIGSTOP},   {"TSTP", SIGTSTP},     {"CONT", SIGCONT}, {"CHLD", SIGCHLD},
    {"TTIN", SIGTTIN},   {"TTOU", SIGTTOU},     {"IO", SIGIO},     {"XCPU", SIGXCPU},
    {"XFSZ", SIGXFSZ},   {"VTALRM", SIGVTALRM}, {"PROF", SIGPROF}, {"USR1", SIGUSR1},
    {"WINCH", SIGWINCH}, {"USR2", SIGUSR2},
#ifdef SIGEMT
    {"EMT", SIGEMT},
#endif
#ifdef SIGINFO
    {"INFO", SIGINFO},
#endif
};

bool parse_number(const char *text, uint64_t max, uint64_t *number)
{
    uint64_t n = 0;

    if (*text == '\0' || (text[0] == '0' && text[1] != '\0')) {
        return false;
    }
    for (; *text != '\0'; text++) {
        uint64_t digit;

        if (*text < '0' || *text > '9') {
            return false;
        }
        digit = (uint64_t)(*text - '0');
        if (n > max / 10 || digit > max - n * 10) {
            return false;
        }
        n = n * 10 + digit;
    }
    *number = n;
    return true;
}

int parse_signal(const char *text)
{
    uint64_t number;

    if (parse_number(text, SIGNAL_LAST, &number)) {
        return (int)number;
    }
    if (strncasecmp(text, "SIG", 3) == 0) {
        text += 3;
    }
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
        if (strcasecmp(text, signals[i].name) == 0) {
            return signals[i].number;
        }
    }
    return 0;
}

bool parse_limit(const char *text, uint64_t *limit)
{
    if (strcmp(text, "unlimited") == 0) {
        *limit = LIMIT_UNLIMITED;
        return true;
    }
    return parse_number(text, LIMIT_UNLIMITED - 1, limit);
}

bool parse_limit_name(const char *text)
{
    static const char *const names[] = {"cpu", "filesize", "data",    "stack",   "core",
                                        "rss", "memlock",  "maxproc", "maxfiles"};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(text, names[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool parse_error_code(const char *text, int32_t *code)
{
    static const char digits[] = "0123456789abcdef";
    bool negative = *text == '-';
    uint64_t number;

    text += negative ? 1 : 0;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        size_t length = strlen(text + 2);

        if (negative || length == 0 || length > 8) {
            return false;
        }
        number = 0;
        for (text += 2; *text != '\0'; text++) {
            int c = *text >= 'A' && *text <= 'F' ? *text - 'A' + 'a' : *text;
            const char *digit = strchr(digits, c);

            if (digit == NULL) {
                return false;
            }
            number = number * 16 + (uint64_t)(digit - digits);
        }
        *code = (int32_t)(uint32_t)number;
        return true;
    }
    if (!parse_number(text, negative ? (uint64_t)INT32_MAX + 1 : INT32_MAX, &number)) {
        return false;
    }
    *code = (int32_t)(negative ? -(int64_t)number : (int64_t)number);
    return true;
}

int option_next(struct options *options, const char *spec)
{
    const char *found;
    char option;

    options->value = NULL;
    if (options->cluster == NULL || *options->cluster == '\0') {
        const char *argument;

        options->cluster = NULL;
        if (options->index >= options->argc) {
            return 0;
        }
        argument = options->argv[options->index];
        if (argument[0] != '-' || argument[1] == '\0') {
            return 0;
        }
        options->index++;
        if (strcmp(argument, "--") == 0) {
            return 0;
        }
        options->cluster = argument + 1;
    }
    option = *options->cluster++;
    found = option != ':' ? strchr(spec, option) : NULL;
    if (found == NULL) {
        return '?';
    }
    if (found[1] == ':') {
        if (*options->cluster != '\0') {
            options->value = options->cluster;
        }
        else if (options->index < options->argc) {
            options->value = options->argv[options->index++];
        }
        else {
            return '?';
        }
        options->cluster = NULL;
    }
    return option;
}
