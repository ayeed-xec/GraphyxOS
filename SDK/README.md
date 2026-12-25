<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# SDK

Where the generated `MacOSX.sdk` is written: headers, module maps and `.tbd`
stubs, derived from what [../Frameworks/](../Frameworks/) and
[../Libraries/](../Libraries/) declare and export (DESIGN.md 3.2).

Nothing generated is committed here. The SDK is a build product — `forge build sdk`
writes it under the run's `.scratch/` directory — and this directory exists to
say where the one we ship is assembled, so nobody hand-writes a `.tbd` beside a
framework.

A stub that names a symbol the dylib does not export is a lie the linker
believes; the export list comes from the component's manifest (ADR-46), which is
why the SDK is generated rather than curated.
