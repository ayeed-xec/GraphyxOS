<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Commands/kext_tools

The tools that load, inspect and unload kexts from user space: `kextload`,
`kextutil`, `kextstat` and the library they share (DESIGN.md 3.2).

Nothing here yet. They call the kernel's kext KPI, so they land after the kernel
boots and after [Kernel/Extensions/](../../Kernel/Extensions/) has a driver worth loading, and
they arrive as a component with a manifest, an install path and a test.
