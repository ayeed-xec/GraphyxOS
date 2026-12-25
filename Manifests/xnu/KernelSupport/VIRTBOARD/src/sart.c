/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * sart_bootstrap() for VIRTBOARD. Apple's version programs the SART, an Apple
 * SoC block that limits which physical ranges a coprocessor may reach. QEMU's
 * virt machine has no SART, so there is nothing to program; a device tree
 * that names one was not built for this board, and booting on would leave a
 * DMA filter unconfigured, so that is a panic rather than a silent return.
 */

#include <arm64/ppl/sart.h>
#include <kern/debug.h>
#include <pexpert/device_tree.h>

void sart_bootstrap(void)
{
    DTEntry entry;

    if (SecureDTFindEntry("device_type", "sart", &entry) == kSuccess) {
        panic("sart: the device tree names a SART, and VIRTBOARD has no SART support");
    }
}
