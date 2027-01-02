<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The C framework prototypes

AppKit and Foundation were first written as C cores with a thin Objective-C
class on top, to prove the object model and the drawing seam before either
framework had a design. [DESIGN.md](../../DESIGN.md) 7 replaces both with
Objective-C against the objc4 ABI in Wave 2, so the prototypes are archived
here and nothing in this directory is built, run or gated (ADR-52).

| Path | What it was |
|---|---|
| [AppKit-src/](AppKit-src/) | `NSApplication.c`, `NSControl.c`, `NSView.c`, `NSWindow.c`, `Bridge.c` and the Objective-C classes in `objc/` that called them |
| [AppKit-include/](AppKit-include/) | The `AppKit/` headers those sources implemented |
| [Foundation-src/](Foundation-src/) | `NSGeometry.c`, `NSRange.c`, `NSEdgeInsets.c`, `NSString.c` |
| [Foundation-include/](Foundation-include/) | The `Foundation/` headers those sources implemented |
| [CoreGraphics-src/](CoreGraphics-src/) | `CGContext.c`, `CGGeometry.c`, `CGImage.c`: the drawing seam under the two cores (ADR-890) |
| [CoreGraphics-include/](CoreGraphics-include/) | The `CoreGraphics.h` those sources implemented |
| [objc-appkit/](objc-appkit/) | The host app that drove the AppKit classes |
| [ui-runtime/](ui-runtime/) | The frame loop benchmark `run-host.sh` built over both cores |
| [foundation_geometry/](foundation_geometry/) | The host test for the Foundation geometry calls |
| [check-objc.sh](check-objc.sh) | The gate that compiled and ran the three of them; `Tools/ci/gates.sh` no longer calls it |

To read the prototype, start with `AppKit-include/AppKit/NSView.h`: every
header names the C file that implemented it and the seam the class used. Treat
the paths inside as they were when written: `Frameworks/AppKit/src/` is
`AppKit-src/` here, and `Foundation/objc4/` is `Libraries/objc4/` today.

The interface these files described is not the interface Wave 2 will ship.
Apple's own headers at the macOS 26 SDK are the specification (DESIGN.md 6);
the prototype is kept for the seam it proved, not as a contract.

What replaces this benchmark: the ui-runtime rows left `Tools/ci/check-quality.sh`
with the prototype and return with the Objective-C AppKit in Wave 2. The
quality gate still scores the format, licence, host-tool and architecture gates
and the per-file compile budget over the framework sources that do build.
