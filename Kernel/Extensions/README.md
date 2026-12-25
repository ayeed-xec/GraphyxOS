<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Kernel/Extensions

Our IOKit drivers, as kexts: the storage, network, GPU and input families each
export the IOKit classes its devices are matched by (DESIGN.md 3.2).

- [ACPIPlatform/](ACPIPlatform/) holds the ACPI table reader and CMOS calendar
  (`Tests/host/acpi-tables` checks them); its IOKit expert, CPU and RTC classes
  come next (design-platform-kexts.md).

- The kernel itself is [../xnu/](../xnu/), pristine and pinned, and the local
  changes are a patch series in [../patches/](../patches/).
- The kext-side corecrypto replacement is
  [../libcc_kext/](../libcc_kext/), which an extension links against rather
  than calling a libc it cannot see.
- Tools that load and inspect kexts from user space are
  [../kext_tools/](../kext_tools/).
