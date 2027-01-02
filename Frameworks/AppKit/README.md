<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# AppKit

The windowing and control framework, as a dylib with the install name
`/System/Library/Frameworks/AppKit.framework/AppKit`. It lands in Wave 2
(DESIGN.md 7): Objective-C against the objc4 ABI, with the interface read from
the macOS 26 SDK headers (DESIGN.md 6).

Nothing is built here yet. The C prototype this component started from is
archived at [Docs/design/archive/c-prototype/AppKit-src/](../../Docs/design/archive/c-prototype/AppKit-src/),
with its headers and the harness that drove it;
[its manifest](../../Manifests/AppKit/manifest.toml) lists no sources and exports nothing until the
rewrite, so `forge build` produces no AppKit product.

The design, the phases and what each needs are in
[Docs/spec/AppKit.md](../../Docs/spec/AppKit.md) (ADR-990 to ADR-1004); phase A0 is that
document and adds no code.

What Wave 2 must hold: one seam to the window server, the drawing primitives
CoreGraphics already provides, and no hand-written surface without resolved
behaviour (DESIGN.md 2). The first windowed application lands in
`Applications/`, with the services it needs behind it (DESIGN.md 3.2).
