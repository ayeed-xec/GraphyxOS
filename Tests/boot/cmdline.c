// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for cmdline_from_utf16(): the boot firmware hands the
// loader its arguments as UTF-16 in LoadOptions, and boot_args.CommandLine is a
// fixed ASCII buffer, so the conversion is proven here rather than only inside a
// QEMU smoke, where OVMF boots the image with no LoadOptions at all.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cmdline.h"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("not ok: %s\n", what);
        failures++;
    }
    else {
        printf("ok: %s\n", what);
    }
}

int main(void)
{
    char out[32];
    static const char fallback[] = "bootline debug=0x14e";
    static const uint16_t args[] = {'b', 'o', 'o', 't', '=', '1', 0};
    static const uint16_t spaced[] = {' ', ' ', 'a', '=', 'b', 0};
    static const uint16_t odd[] = {'a', 0x00e9, 'b', 0};
    static const uint16_t no_nul[] = {'x', 'y', 'z', 'w'};
    static const uint16_t empty[] = {0};

    check(cmdline_from_utf16(0, 0, out, sizeof(out), fallback) == 0,
          "no LoadOptions uses the fallback");
    check(strcmp(out, fallback) == 0, "the fallback is the built-in line");
    check(cmdline_from_utf16(args, sizeof(args), out, sizeof(out), fallback) == 1,
          "arguments in LoadOptions are used");
    check(strcmp(out, "boot=1") == 0, "the arguments are copied as ASCII");
    check(cmdline_from_utf16(spaced, sizeof(spaced), out, sizeof(out), fallback) == 1,
          "leading spaces are dropped");
    check(strcmp(out, "a=b") == 0, "the line starts at the first argument");
    check(cmdline_from_utf16(odd, sizeof(odd), out, sizeof(out), fallback) == 1,
          "a non-ASCII character is not fatal");
    check(strcmp(out, "a b") == 0, "a non-ASCII character becomes a space");
    check(cmdline_from_utf16(empty, sizeof(empty), out, sizeof(out), fallback) == 0,
          "a NUL-only LoadOptions uses the fallback");
    check(strcmp(out, fallback) == 0, "a NUL-only LoadOptions keeps the built-in line");
    check(cmdline_from_utf16(no_nul, sizeof(no_nul), out, 3, fallback) == 1,
          "a line with no NUL still converts");
    check(strcmp(out, "xy") == 0, "the buffer is capped and stays terminated");
    check(cmdline_from_utf16(args, sizeof(args), out, 6, fallback) == 1,
          "a short buffer is filled");
    check(strcmp(out, "boot=") == 0, "a short buffer keeps cap - 1 characters");

    // The boot configuration file on the ESP: the arguments an operator sets
    // without a firmware that passes any.
    static const char config[] = "# GRAPHYX boot\n\nboot-args = bootline debug=0x800  \n";
    check(cmdline_from_config(config, sizeof(config) - 1, out, sizeof(out)) == 1,
          "a boot-args line is found");
    check(strcmp(out, "bootline debug=0x800") == 0, "the value is trimmed of spaces around =");

    static const char crlf[] = "boot-args=bootprobe\r\n";
    check(cmdline_from_config(crlf, sizeof(crlf) - 1, out, sizeof(out)) == 1,
          "a CRLF line is a line");
    check(strcmp(out, "bootprobe") == 0, "the carriage return is trimmed");

    static const char commented[] = "#boot-args=nope\nother=1\n";
    check(cmdline_from_config(commented, sizeof(commented) - 1, out, sizeof(out)) == 0,
          "a commented boot-args line does not count");

    static const char other_key[] = "boot-args-x=1\n";
    check(cmdline_from_config(other_key, sizeof(other_key) - 1, out, sizeof(out)) == 0,
          "a key that only starts with boot-args does not count");

    static const char empty_value[] = "boot-args=\n";
    check(cmdline_from_config(empty_value, sizeof(empty_value) - 1, out, sizeof(out)) == 0,
          "an empty value leaves the fallback");

    strcpy(out, fallback);
    check(cmdline_from_config(other_key, sizeof(other_key) - 1, out, sizeof(out)) == 0,
          "no boot-args line reports nothing found");
    check(strcmp(out, fallback) == 0, "a config without boot-args leaves the line alone");

    static const char long_line[] = "boot-args=abcdefgh\n";
    check(cmdline_from_config(long_line, sizeof(long_line) - 1, out, 5) == 1,
          "a short buffer is filled from the configuration");
    check(strcmp(out, "abcd") == 0, "the configuration value is capped and terminated");

    static const char control[] = "boot-args=a\001b\n";
    check(cmdline_from_config(control, sizeof(control) - 1, out, sizeof(out)) == 1,
          "a control character is not fatal");
    check(strcmp(out, "a b") == 0, "a control character becomes a space");

    if (failures) {
        printf("cmdline tests: %d failed\n", failures);
        return 1;
    }
    printf("cmdline tests: 26 passed, 0 failed\n");
    return 0;
}
