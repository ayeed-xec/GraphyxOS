<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Frameworks/IOKitUser

The user-space half of IOKit: the libraries an application links to find, open
and talk to devices, over the same kernel objects the drivers in
[Kernel/Extensions/](../../Kernel/Extensions/) publish (DESIGN.md 3.2).

Nothing here yet. When it lands it is a component of its own — manifest, install
name and test suite — and the kernel side of each call already exists in
[Kernel/xnu/](../../Kernel/xnu/) as a public KPI, so the library is a shape over an interface
that is there, not an invention.
