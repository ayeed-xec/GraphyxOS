// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for the operator's part of the command line: the firmware
// hands the loader its arguments as UTF-16 in LoadOptions, and the loader takes
// them only when they are plain text that fits. Proven here rather than only
// inside a QEMU smoke, where OVMF boots the image with no LoadOptions at all.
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

static int checks;

#define UTF16(name, ...) static const uint16_t name[] = {__VA_ARGS__}

static void utf16_case(const uint16_t *opts, uint64_t bytes, uint32_t cap, int want,
                       const char *text, const char *what)
{
    char out[32];
    memset(out, 'Z', sizeof(out));
    int got = cmdline_from_utf16(opts, bytes, out, cap);
    checks++;
    check(got == want && strcmp(out, text) == 0, what);
}

static void config_case(const char *config, uint32_t cap, int want, const char *text,
                        const char *what)
{
    char out[32];
    memset(out, 'Z', sizeof(out));
    int got = cmdline_from_config(config, (uint32_t)strlen(config), out, cap);
    checks++;
    check(got == want && strcmp(out, text) == 0, what);
}

int main(void)
{
    UTF16(args, 'b', 'o', 'o', 't', '=', '1', 0);
    UTF16(spaced, ' ', ' ', 'a', '=', 'b', ' ', 0);
    UTF16(accent, 'a', 0x00e9, 'b', 0);
    UTF16(control, 'a', 0x0009, 'b', 0);
    UTF16(high, 'a', 0x4100, 'b', 0);
    UTF16(no_nul, 'x', 'y', 'z', 'w');
    UTF16(empty, 0);
    UTF16(blank, ' ', ' ', 0);
    UTF16(after_nul, 'a', 0, 0x0001, 0xffff);
    UTF16(shell, 'B', 'O', 'O', 'T', 'X', '6', '4', '.', 'E', 'F', 'I', ' ', '-', 'v', 0);
    UTF16(shell_alone, 'f', 's', '0', ':', '\\', 'a', '.', 'e', 'f', 'i', 0);
    UTF16(not_image, 'x', '.', 'e', 'f', 'i', 'x', ' ', '-', 'v', 0);
    UTF16(later_image, '-', 'v', ' ', 'a', '.', 'e', 'f', 'i', 0);

    utf16_case(0, 0, 32, CMDLINE_NONE, "", "no LoadOptions is no arguments");
    utf16_case(args, 0, 32, CMDLINE_NONE, "", "LoadOptions of size zero is no arguments");
    utf16_case(args, sizeof(args), 32, CMDLINE_TEXT, "boot=1", "plain text is taken as it is");
    utf16_case(spaced, sizeof(spaced), 32, CMDLINE_TEXT, "a=b", "spaces at either end go");
    utf16_case(accent, sizeof(accent), 32, CMDLINE_NOT_TEXT, "",
               "a character outside ASCII is not a command line");
    utf16_case(control, sizeof(control), 32, CMDLINE_NOT_TEXT, "",
               "a control character is not a command line");
    utf16_case(high, sizeof(high), 32, CMDLINE_NOT_TEXT, "",
               "a unit whose low byte alone is ASCII is not a command line");
    utf16_case(args, sizeof(args) - 1, 32, CMDLINE_NOT_TEXT, "",
               "an odd size is not a command line");
    utf16_case(no_nul, sizeof(no_nul), 32, CMDLINE_TEXT, "xyzw", "the end stands in for a NUL");
    utf16_case(empty, sizeof(empty), 32, CMDLINE_NONE, "", "a NUL alone is no arguments");
    utf16_case(blank, sizeof(blank), 32, CMDLINE_NONE, "", "spaces alone are no arguments");
    utf16_case(after_nul, sizeof(after_nul), 32, CMDLINE_TEXT, "a",
               "what follows the NUL is not read");
    utf16_case(shell, sizeof(shell), 32, CMDLINE_TEXT, "-v", "the shell's image name is left out");
    utf16_case(shell_alone, sizeof(shell_alone), 32, CMDLINE_NONE, "",
               "an image name alone is no arguments");
    utf16_case(not_image, sizeof(not_image), 32, CMDLINE_TEXT, "x.efix -v",
               "a first word that only holds .efi stays");
    utf16_case(later_image, sizeof(later_image), 32, CMDLINE_TEXT, "-v a.efi",
               "a later word that ends in .efi stays");
    utf16_case(args, sizeof(args), 7, CMDLINE_TEXT, "boot=1", "a line that just fits is taken");
    utf16_case(args, sizeof(args), 6, CMDLINE_TOO_LONG, "", "a line that does not fit is not cut");
    utf16_case(no_nul, sizeof(no_nul), 3, CMDLINE_TOO_LONG, "",
               "a line without a NUL that does not fit is not cut");

    config_case("# comment\n\n  boot-args  =  bootline debug=0x800  \nother=1\n", 32, CMDLINE_TEXT,
                "bootline debug=0x800", "the value is trimmed of spaces around =");
    config_case("boot-args=bootprobe\r\n", 32, CMDLINE_TEXT, "bootprobe",
                "the carriage return is trimmed");
    config_case("# boot-args=hidden\n", 32, CMDLINE_NONE, "", "a commented line is skipped");
    config_case("boot-argsx=1\nargs=2\n", 32, CMDLINE_NONE, "", "another key is not boot-args");
    config_case("boot-args=\n", 32, CMDLINE_NONE, "", "an empty value is no arguments");
    config_case("boot-args=abcd\n", 5, CMDLINE_TEXT, "abcd", "a value that just fits is taken");
    config_case("boot-args=abcde\n", 5, CMDLINE_TOO_LONG, "",
                "a value that does not fit is not cut");
    config_case("boot-args=a\001b\n", 32, CMDLINE_NOT_TEXT, "",
                "a control character is not a command line");
    config_case("boot-args=a\tb\n", 32, CMDLINE_NOT_TEXT, "", "a tab inside is not a command line");
    config_case("boot-args=one\nboot-args=two\n", 32, CMDLINE_TEXT, "one", "the first line counts");
    checks++;
    {
        char out[4] = "ZZZ";
        check(cmdline_from_config(0, 0, out, sizeof(out)) == CMDLINE_NONE && out[0] == 0,
              "no file is no arguments");
    }

    if (failures) {
        printf("cmdline tests: %d failed\n", failures);
        return 1;
    }
    printf("cmdline tests: %d passed, 0 failed\n", checks);
    return 0;
}
