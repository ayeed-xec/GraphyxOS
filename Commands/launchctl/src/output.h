/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Printing. No text reaches a file or the terminal but through these. */

#ifndef LAUNCHCTL_OUTPUT_H
#define LAUNCHCTL_OUTPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/*
 * The one rule for text that is not ours, from launchd, a property list or an argument:
 * what could steer a terminal, and what is not UTF-8, is printed as \n, \t or \xNN.
 * quoted escapes '"' and '\' too.
 */
void output_untrusted(FILE *file, const char *text, size_t length, bool quoted);

/*
 * Prints a format of texts.h. Only %s, %lld, %llu and %% are known, and every %s goes
 * through output_untrusted, so no caller can forget it.
 */
void output(FILE *file, const char *format, ...) __attribute__((format(printf, 2, 3)));

/* Length of the UTF-8 character at the start of text and the character, or 0. */
size_t utf8_decode(const unsigned char *text, size_t length, unsigned *character);

#endif
