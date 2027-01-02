// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The operator's part of the kernel command line. The signed manifest carries
// the command line; when its policy allows operator arguments, text from the
// firmware's LoadOptions or from \boot.cfg is added after it
// (Docs/design/BOOT-TRUST.md section 5). Both sources are taken only as plain
// text: nothing is repaired and nothing is cut.
#ifndef CMDLINE_H
#define CMDLINE_H

#include <stdint.h>

enum cmdline_result {
    CMDLINE_TEXT = 1,      // out holds the arguments
    CMDLINE_NONE = 0,      // the source carries no arguments; out is empty
    CMDLINE_NOT_TEXT = -1, // the source is not a command line; out is empty
    CMDLINE_TOO_LONG = -2, // the arguments do not fit cap; out is empty
};

// LoadOptions are a command line when their size is even and every UTF-16
// unit up to the first NUL, or up to the end, is printable ASCII. A leading
// word that ends in ".efi", the image name as the UEFI shell passes it, is not
// an argument and is left out, as are spaces at either end.
int cmdline_from_utf16(const uint16_t *opts, uint64_t bytes, char *out, uint32_t cap);

// The value of the first line of a boot configuration file whose key is
// `boot-args` (spaces around `=` allowed), without surrounding spaces or a
// carriage return. Blank lines and lines starting with `#` are skipped. A
// value with a character outside printable ASCII is not text.
int cmdline_from_config(const char *text, uint32_t len, char *out, uint32_t cap);

#endif
