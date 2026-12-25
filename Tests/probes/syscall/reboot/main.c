// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// reboot(RB_HALT) from an ordinary user, through the raw trap T0 uses. As root
// this call would halt the Mac, so the probe refuses to run as root.
// Spec: Docs/spec/syscall/reboot.md.

#include <sys/reboot.h>

#include "../../probe.h"

enum { SYS_reboot_ = 55 };

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    if (geteuid() == 0 || getuid() == 0) {
        printf("refused running-as-root\n");
        return 1;
    }
    probe_trap("halt-as-user", unix_trap(SYS_reboot_, RB_HALT, 0, 0, 0));
    return 0;
}
