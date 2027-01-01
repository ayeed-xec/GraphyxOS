/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchctl's use of target.c: this file and target.c are linked alone, so the
 * link fails when target.c needs anything of launchd.
 */

#include "target.h"

#include <string.h>

int main(void)
{
    char text[TARGET_MAX];
    struct target target;

    if (target_parse("gui/501/com.example.job", &target) != 0 ||
        !target_label_valid(target.label)) {
        return 1;
    }
    return target_format(&target, text) != strlen("gui/501/com.example.job");
}
