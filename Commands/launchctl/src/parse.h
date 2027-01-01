/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Numbers, names and options of the command line. */

#ifndef LAUNCHCTL_PARSE_H
#define LAUNCHCTL_PARSE_H

#include <stdbool.h>
#include <stdint.h>

/* The number that stands for "unlimited" in the limits of Darwin. */
#define LIMIT_UNLIMITED ((uint64_t)INT64_MAX)

/* Decimal digits and nothing else, without a leading zero, up to max. */
bool parse_number(const char *text, uint64_t max, uint64_t *number);
/* A signal's name, with or without SIG and in any case, or its number; 0 for neither. */
int parse_signal(const char *text);
/* "unlimited" or a number below it. */
bool parse_limit(const char *text, uint64_t *limit);
bool parse_limit_name(const char *text);
/* Decimal, or hexadecimal after 0x, as Mach errors are written; 32 bits, either sign. */
bool parse_error_code(const char *text, int32_t *code);

/*
 * Options, as getopt(3) of BSD reads them, but without state between two uses.
 * index is that of the first argument after the options.
 */
struct options {
    int argc;
    char **argv;
    int index;
    const char *cluster;
    const char *value;
};

/* The next option, 0 after the last, '?' for one not in spec ("wS:") or without its value. */
int option_next(struct options *options, const char *spec);

#endif
