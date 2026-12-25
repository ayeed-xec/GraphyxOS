<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Critique: platform-kexts design (topic 'platform-kexts')

Status: NOT PERFORMED. The design under review, /home/user/w2d-notes/design-platform-kexts.md,
does not exist (checked 2026-12-17 ~19:50; `find /` finds no file of that name anywhere).
No claim can be checked against it, so this file lists no defects in it. Re-run the
critic once the designer has written the file.

## Pre-review checklist (verified in source by the critic, for use when the design exists)

Each item is a contract the design must handle; the reviewer will check the design against it.

1. VERIFIED: the zero-kext stop is `IOPanicPlatform::start` ->
   `panic("Unable to find driver for this platform: ...")`,
   `Kernel/xnu/iokit/Kernel/IOPlatformExpert.cpp:2364`. The platform kext must out-score it.
2. VERIFIED: `IOPlatformExpert` waits on a matched `IOInterruptController`
   (`IOPlatformExpert.cpp:475`, `waitForService(matching)`, no timeout) and on resources by name
   (`IOPlatformExpert.cpp:1567`, `waitForService(resourceMatching(functionName))`). The design must
   say which names it publishes and which waits are unbounded (hang, not a 30 s delay).
3. VERIFIED: `IOKitBSDInit.cpp:711` and `:1052` wait 30 s (`waitForMatchingService(..., 30ULL *
   kSecondScale)`), the second for the platform expert. The design must name the exact matching
   dictionaries it satisfies.
4. VERIFIED: power management with no PM kext: `pmKextRegister` at
   `Kernel/xnu/osfmk/i386/pmCPU.c:964` installs `pmInitComplete` (`pmCPU.c:302`) as a callback.
   The design must state, from source, what runs when nobody calls `pmKextRegister` (idle loop,
   `pmInitComplete` users).
5. VERIFIED: `ml_set_max_cpus` / `ml_wait_max_cpus` at `Kernel/xnu/osfmk/i386/machine_routines.c:834,856`;
   `ml_wait_max_cpus` blocks until a platform driver calls `ml_set_max_cpus`. The SMP stance must
   name the caller.
6. VERIFIED: `_ml_processor_register` is exported only through `config/Unsupported.exports:154`
   (com.apple.kpi.unsupported). `PE_install_interrupt_handler` does not appear in any
   `config/*.exports` file, so a kext cannot link it; a design that calls it from a kext is wrong.
7. Background (boot-path.md, not re-verified here): built-in personalities are only
   `IOPanicPlatform` and `IOExclaveProxy` (`iokit/KernelConfigTables.cpp:35-47`); kexts can only
   arrive prelinked because `CONFIG_KXLD` is off (`libkern/c++/OSKext.cpp:1492`), so the prelinker
   (boot-path.md X7) is a hard prerequisite the plan must order first.
