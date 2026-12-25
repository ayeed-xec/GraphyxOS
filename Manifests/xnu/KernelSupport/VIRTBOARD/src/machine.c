/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Machine-level functions xnu's arm64 code calls and Apple's board archive
 * defines, for the VIRTBOARD board. Each is written from its declaration and call
 * sites in the published tree (named at each function); none is copied from
 * a Kernel Debug Kit or a closed source.
 */

#include <mach/boolean.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * osfmk/kern/ast.h: `__options_decl(ast_t, uint32_t, ...)` with
 * AST_URGENT = 0x04, and `extern ast_t *ast_pending(void)`, the current CPU's
 * pending-AST mask (osfmk/arm/cpu_common.c). That header is not exported to
 * this unit's view, so the two facts are restated here and build.sh checks
 * them against the tree being built.
 */
typedef uint32_t ast_t;
#define AST_URGENT ((ast_t)0x04)
extern ast_t *ast_pending(void);

bool pmap_pending_preemption(void);
boolean_t ml_device_is_prod_fused(void);
void ml_enable_monitor(void);
int pmap_cs_configuration(void);
bool pmap_has_iofilter_protected_write(void);

/*
 * osfmk/arm/pmap/pmap.h: with SCHED_HYGIENE_DEBUG on a DEVELOPMENT or DEBUG
 * kernel, pmap_pending_preemption() is an external function instead of the
 * inline _pmap_pending_preemption_real(). The batched pmap operations call it
 * to decide whether to stop early and let an urgent preemption run. This is
 * the same test as the inline: an urgent AST is pending on this CPU. (No
 * scheduling-hygiene bookkeeping is kept for these checks.)
 */
bool pmap_pending_preemption(void)
{
    return (*(volatile ast_t *)ast_pending() & AST_URGENT) != 0;
}

/*
 * osfmk/arm/machine_routines.h; read once by bsd/kern/kern_mib.c to set
 * `eng_sample_dev_fused`. QEMU's virt machine has no fuses: VIRTBOARD reports
 * production, as the x86_64 kernel does (osfmk/i386/machine_routines.h).
 */
boolean_t ml_device_is_prod_fused(void)
{
    return TRUE;
}

/*
 * osfmk/arm/machine_routines.h; called once by arm_vm_init() after the
 * physical aperture is built, to start the kernel's integrity monitor (the
 * PPL on Apple boards). VIRTBOARD has no monitor (no XNU_MONITOR in its
 * board_config.h block), so there is nothing to start.
 */
void ml_enable_monitor(void) {}

/*
 * osfmk/vm/pmap.h; exported to kexts (config/Private.exports). Both are the
 * monitor pmap's (osfmk/arm64/sptm/pmap); the classic pmap VIRTBOARD builds does
 * not define them. With no monitor there is no pmap_cs configuration to
 * report and no guarded-mode register filter, which is what the x86_64 pmap,
 * also monitor-less, answers (osfmk/x86_64/pmap.c).
 */
int pmap_cs_configuration(void)
{
    return 0;
}

bool pmap_has_iofilter_protected_write(void)
{
    return false;
}
