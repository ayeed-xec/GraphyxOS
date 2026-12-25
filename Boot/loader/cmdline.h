// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// boot_args.CommandLine is a fixed ASCII buffer and the firmware hands an
// application its arguments as one UTF-16 string in LoadOptions, so the loader
// converts instead of filling the field with a built-in line (W1: the command
// line is the one the firmware passed).
#ifndef CMDLINE_H
#define CMDLINE_H

#include <stdint.h>

// Copies at most cap - 1 characters of the UTF-16 arguments into out, turning
// anything outside printable ASCII into a space and stopping at the first NUL.
// Returns 1 when the arguments were used and 0 when the fallback was, because
// the firmware passed nothing.
int cmdline_from_utf16(const uint16_t *opts, uint64_t bytes, char *out, uint32_t cap,
                       const char *fallback);

// Takes the arguments from a boot configuration file: the first line whose key
// is `boot-args` (spaces around `=` allowed), trimmed of surrounding spaces and
// of a carriage return. Blank lines and lines starting with `#` are skipped.
// Returns 1 and writes the value into out when such a line carries one, and 0
// without touching out otherwise, so the caller's fallback stands.
int cmdline_from_config(const char *text, uint32_t len, char *out, uint32_t cap);

#endif
