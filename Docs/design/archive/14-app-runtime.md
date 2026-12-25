<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# 14 — The application runtime: from a window to Xcode-built apps

> Background document. [SYSTEM-DESIGN.md](SYSTEM-DESIGN.md) is the design of record;
> where this document disagrees with it, SYSTEM-DESIGN.md is right. Sourcing rules come
> from [08-frameworks.md](08-frameworks.md), scheduling from [ROADMAP.md](ROADMAP.md),
> and the current state of every row is in [STATUS.md](STATUS.md).

This document answers one question concretely: given the runtime that exists in the tree
today, what has to be built, in what order, for a Mac application — first an AppKit one,
then a SwiftUI one — to launch, draw and take input on GRAPHYX, and what makes that
possible without a single copyleft file. It is the application-runtime slice of the
W4–W7 waves; it does not renumber them.

## 1. Requirements and assumptions

Functional scope, in the order the tree can reach it:

1. A command-line Mac binary links and runs (Foundation present).
2. An AppKit application opens a window, draws and takes input (W4 exit).
3. A SwiftUI application does the same, built from Apple's SDK (W7 exit).
4. Xcode-built artifacts — `.app`, `.framework`, `.dylib`, `.xpc` — load unchanged.

Recorded assumptions, each one falsifiable:

- **Scale.** One window per process at first, software compositing into an RGBA8 buffer.
  The window server composites at 60 Hz at 1280×800; no GPU requirement for the first
  three phases.
- **Latency.** Event-to-paint under 16 ms at that size on the development machines; the
  rasteriser in `Frameworks/CoreGraphics` is scanline-based and single-threaded, which
  the performance gate in [11-quality.md](11-quality.md) checks rather than assumes.
- **Consistency.** None across processes for now: the runtime owns no persistent state.
  Preferences, when they arrive, are files, not a database.
- **Team and cost.** The work is done by agents and reviewed per area (STATUS.md policy);
  no Apple hardware is required to build, and the tree must build on Linux hosts.
- **Licensing.** Hard: no GPL, LGPL or other copyleft, at file granularity (ADR-17).
  Apple's APSL-2.0 releases, Apache-2.0, BSD, MIT and `Apache-2.0 WITH LLVM-exception`
  are admissible. Apple's *closed* frameworks may not be redistributed, and none of this
  design needs them.
- **Compliance.** Nothing here bypasses code signing, and nothing ships an Apple binary
  that a licence forbids shipping. The user supplies their own apps.

## 2. What exists today

Measured in the tree, not remembered:

| Component | Where | What it does | State |
|---|---|---|---|
| `forge` | `Tools/forge` | Manifest schema, layer fences, graph, licence and include audits, test runner | `cargo build --release --offline` green; `forge graph`, `forge test` green |
| libSystem seam | `Foundation/libSystem` | The only header frameworks may include (`System/surface.h`): memory, string, file bytes, no stdio | `state = "incomplete"`; enforced by `run-host.sh` |
| CoreGraphics | `Frameworks/CoreGraphics` | Geometry, colours, RGBA8 bitmaps, scanline rasteriser (fill, stroke, ellipse, clip, state stack), PNG writer with stored deflate | `state = "incomplete"` |
| CoreText | `Frameworks/CoreText` | 5×7 bitmap face, scaling, measurement, drawing | `state = "incomplete"` |
| AppKit | `Frameworks/AppKit` | `NSView` tree with hit testing, `NSWindow` with titlebar and traffic lights, button/checkbox/text field/slider/progress/label, `NSEvent`, `NSApplication` with delegate and run loop | `state = "incomplete"` |
| Proof app | `Tests/apps/ui-runtime` | A Storage preferences window driven by synthetic mouse and keyboard events | `ui-runtime: 25 checks passed` |
| Demand census | `Docs/spec/census/` | Undefined symbols per app, attributed to the provider its import ordinal names | Two apps measured, see §3 |
| Loader | `Boot/loader` | UEFI loader with x86_64 Mach-O and ELF paths, arm64 and riscv64 hand-off | arm64 Mach-O is WP1.2; `macho_phys` is x86-only (BUG-02) |

The seam matters more than the line count. `Tests/apps/ui-runtime/run-host.sh` compiles
every framework with `-nostdinc` and fails if any file includes a header outside the
allowlist (`Foundation/libSystem/include/System/surface.h`), so a framework cannot
quietly grow a libc dependency and the eventual libSystem ABI stays the single place
where the host boundary lives. All eight framework objects build under
`-std=c11 -Wall -Wextra -Werror`; the PNG writer hands back encoded bytes
(`CGImagePNGData`) so nothing in a framework touches stdio.

## 3. The demand the runtime must meet

The census enumerates real imported symbols, so it is the only honest sizing input.

Keynote (18 images, 21,540 distinct symbols, 107 providers, `blocked`, 31% covered by the
current tree) needs, in the top ranks: `AppKit` 648 symbols and 181 ObjC classes,
`CoreFoundation` 419, `libSystem.B` 397, `CoreGraphics` 343, `Foundation` 236,
`libc++.1` 169, `CoreText` 152.

Gemini — the closest thing to a representative SwiftUI app — needs `SwiftUI` 2,475
symbols, `libswiftCore` 1,890, `Foundation` 1,319, `libSystem.B` 611, `AppKit` 332,
`CoreGraphics` 322, `libswift_Concurrency` 286, `CoreFoundation` 232, `libc++.1` 220,
`MetricKit` 215. 100 of its 101 provider paths exist only in the dyld shared cache, which
is why the census lists them as unreadable rather than zero.

Three conclusions follow, and they set the phase order:

1. **The C layer is small and shared.** `libSystem`, CoreFoundation, CoreGraphics and
   CoreText together are under 1,600 symbols for a full office application. They are the
   cheapest wins and they unblock every other row.
2. **Swift is where SwiftUI cost lives.** `libswiftCore` plus Concurrency plus
   Foundation's Swift half is 3,300+ symbols in Gemini before a single `SwiftUI` symbol.
   The Swift runtime is vendorable (Apache-2.0), so this is integration work, not
   invention.
3. **AppKit breadth is the only long pole in the Objective-C path.** 181 classes for
   Keynote is the honest measure of "enough AppKit", which is why the milestone is an
   application, not a symbol count.

## 4. Options

**A. Load Apple's frameworks from a user's macOS installation.** A "runtime pack" the
user copies off their own Mac. Legally fragile (no redistribution, and the dyld shared
cache is a single blob with no per-library ABI contract), and it moves the hard problem
from implementing semantics to matching an undocumented private ABI forever. Rejected.

**B. Pure clean-room, every framework from spec.** No Apple source anywhere. Legally
cleanest, but it discards objc4, libdispatch, CoreFoundation, dyld, libc++ and the Swift
runtime, all of which Apple publishes under APSL-2.0/Apache-2.0 — years of work that the
licence already allows us to reuse. Rejected as the whole strategy.

**C. Tiered, as 08-frameworks.md already specifies: vendor every permissive Apple
release, write clean-room only what Apple keeps closed.** Chosen. It puts the demand from
§3 in the right places: dyld/objc4/libdispatch/CoreFoundation/libc++/Swift runtime are
vendored (Tier 1), while AppKit, CoreGraphics, CoreText, CoreAnimation, SwiftUI and Metal
— closed at Apple — are clean-room against public headers. The seed in the tree is the
first slice of the clean-room half.

Recorded as **ADR-42** in [DECISIONS.md](DECISIONS.md).

### 4.1 Amendment: the `darwin` branch already contains a permissive AppKit

The repository's `darwin` branch (fetched 2026-12-09, `FETCH_HEAD`) carries 24 framework
directories under `Frameworks/` — AppKit, Foundation, CoreGraphics, CoreText,
CoreFoundation, CFNetwork, QuartzCore, Security and others — 1,469 Objective-C `.m`
files in total. Licence census over the branch: **1,468 of the 1,469 files carry an MIT
header** (`Permission is hereby granted …`, Cocotron lineage with later Onyx
copyrights); every GPL/LGPL mention (306 files) lives in *bundled third-party*
subtrees — `Security/OSX`, `Security/libsecurity_smime`, `CoreText/fontconfig`,
`CoreText/gettext-tiny`, `CoreText/libxml2`, `Onyx2D/freetype` — not in first-party
framework code.

That changes the AppKit plan, not the architecture:

- **Useful as-is (MIT).** The AppKit class set (255 `.m` files: `NSApplication`,
  `NSWindow`, `NSMenu`, `NSButton`, text, images, cells) is a working AppKit written
  against CoreGraphics-style primitives. It satisfies ADR-17 and is a much larger
  starting point than the C seed — but only file by file, each with its header checked,
  because ADR-24 admits a directory only through the audit.
- **Not useful (GPL/LGPL-entangled).** `fontconfig`, `gettext-tiny`, `freetype` and the
  `Security` subtree stay out; CoreText's font backend must come from CoreText's own
  rasteriser plus vendored Apple sources, not fontconfig.
- **The seam still rules.** Any file adopted from `darwin` binds to `System/surface.h`
  and compiles under `run-host.sh`'s `-nostdinc` allowlist, which is the mechanism that
  keeps the C-layer promise of §3 while the class count grows.
- **Order.** AR-1 and AR-2 are unchanged (dyld, libSystem, Foundation are prerequisites
  either way). AR-4's work list becomes: audit the MIT AppKit files into the tree under
  the seam, then grow from the Keynote census — the 181-class surface is now mostly
  "adopt and adapt", not "write from scratch".

### 4.2 Amendment: the licence line is MIT plus APSL-2.0

Owner decision of 2026-12-09, recorded as **ADR-43**: MIT first-party files are adopted
file by file, and Apple's APSL-2.0 directories are admissible on the same terms ADR-42
applies to XNU and the vendored runtime. GPL/LGPL stays out entirely. Counts below are
from `origin/darwin` at `b11ffb453d`; `src` counts `.c`, `.h`, `.m` and `.mm`.

| Directory | src | ObjC | Licence | Decision |
|---|---:|---:|---|---|
| `AppKit` | 524 | 255 | MIT (497 files carry the grant) | **Adopt**, file by file — 331 classes, 16 protocols |
| `Foundation` | 733 | 356 | MIT (653 files) | **Adopt** — 329 classes, 12 protocols |
| `CoreGraphics` | 60 | 27 | MIT (47 files) | **Adopt** — the C drawing layer |
| `Onyx2D` | 684 | 92 | MIT (160 files) | **Adopt** the 85-class rasteriser; `freetype/` bundle excluded |
| `CoreData` | 49 | 21 | MIT | **Adopt** — 24 classes |
| `CoreServices` | 13 | 4 | MIT | **Adopt** |
| `Cocoa`, `PreferencePanes`, `ApplicationServices`, `Headers` | 6 | 2 | MIT | **Adopt** as umbrella headers and prefs base |
| `CoreText` | 285 | 2 | MIT code; bundled build trees copyleft | **Adopt `CTFont` only**; `fontconfig/`, `gettext-tiny/`, `libxml2/` excluded — the font engine is a separate decision |
| `QuartzCore` | 54 | 24 | no header on the `.m` files | **Hold** until each file's provenance is established |
| `CoreFoundation` | 160 | 1 | APSL-2.0 (Apple source, 77 files) | **Reference only** — `apple-oss-distributions/CF` stays the shipped pin |
| `CFNetwork` | 63 | 0 | APSL-2.0 | **Adopt headers** as the interface apps compile against; no implementation here |
| `DirectoryService` | 106 | 0 | APSL-2.0 | **Later**, when directory lookup is in scope |
| `OpenDirectory` | 61 | 8 | APSL-2.0 | **Later**, with `DirectoryService` |
| `Security` | 3787 | 643 | APSL-2.0 plus GPL in `libsecurity_smime` | **Refused** — GPL present |
| `CoreFoundation.old` | 78 | 38 | MIT | **Superseded** by `CoreFoundation`; not adopted |
| `CoreVideo`, `IOKit`, `OpenGL`, `SystemConfiguration`, `setup` | 164 | 1 | mixed | **Not adopted** — stubs, headers or host-only glue |

Two consequences worth stating. `CoreFoundation` from the branch is ABI evidence, not a
second implementation: shipping it beside the vendored CF would give one ABI two sources,
and only the vendored pin is one `forge vendors check` can verify. And because darwin's
`CFNetwork` has no `.c` at all, "CFNetwork support" means our own socket layer behind
those headers, not imported Apple networking.

## 5. Architecture

### 5.1 Context

```mermaid
flowchart LR
  dev[Developer on GRAPHYX] -->|builds with| tc[LLVM toolchain + SDK]
  tc -->|produces| art[".app / .framework / .dylib"]
  user[Person] -->|launches| art
  art --> rt[GRAPHYX application runtime]
  rt --> wsrv[WindowServer]
  wsrv --> fb[Framebuffer / GPU backend]
```

Trust boundaries: the app is untrusted code; the runtime loads it, the WindowServer
composites it, and neither trusts the other's buffers.

### 5.2 Containers

```mermaid
flowchart TB
  subgraph app[Application process]
    A[AppKit] --> CA[CoreAnimation client]
    A --> CG[CoreGraphics]
    A --> CT[CoreText]
    A --> FD[Foundation]
    FD --> CF[CoreFoundation]
    CG --> LS[libSystem]
    CT --> CG
    CF --> LS
    SW[Swift runtime + SwiftUI] --> A
    DY[dyld] --> LS
  end
  CA -->|commit| WS[WindowServer process]
  WS --> IS[IOSurface]
  WS --> MT[Metal / software backend]
  MT --> FB[Display]
  LS --> K[libsystem_kernel: syscalls]
  K --> X[XNUn kernel]
```

The only edge crossing into the kernel is `libsystem_kernel`'s syscall stubs, which the
`Docs/spec/syscall/` specifications pin. Everything above it is replaceable without the
kernel noticing, and everything below the seam is out of scope for an app.

### 5.3 Dependency rules the build enforces

`forge` already refuses a manifest that reaches across a layer fence
(`Tools/forge/src/graph.rs`, `E-LAYER`), and `forge graph` on this tree prints exactly the
edges the runtime has: `AppKit -> CoreGraphics, CoreText, libSystem`;
`CoreText -> CoreGraphics, libSystem`; `CoreGraphics -> libSystem`;
`ui-runtime -> AppKit, CoreGraphics, CoreText`. A new framework enters only with a
manifest, a header allowlist entry and a dependency edge — that is the mechanism that
keeps the C layer as small as §3 says it is.

### 5.4 The loading contract

An app's path into the runtime is `dyld` → `libSystem` → the framework dylibs the app
names in its load commands. Two rules make that contract testable before dyld exists:

- Every framework builds as a dylib with the install name Apple's `.tbd` stub carries:
  `forge` already writes it from the manifest and emits the `Versions/Current` symlink pair
  (`Tools/forge/src/ninja.rs:388-394`).
- The exported symbol set of each framework is compared with the census for its provider
  name. A framework is "enough" for a milestone when the milestone's probe resolves, not
  when its symbol table is large (08-frameworks.md, "How a framework knows it is done").

## 6. Failure modes

| Failure | Where it shows | Mitigation | Rollback |
|---|---|---|---|
| Missing symbol at launch | dyld error naming the symbol | census-driven breadth; every row lands with its probe | the component's manifest returns to `incomplete` |
| ObjC ABI mismatch (class layout, method cache) | crash inside `objc_msgSend`, not at the call site | objc4 is vendored, not reimplemented; ABI tests link an outside object | pin the previous objc4 tag |
| Swift metadata/version drift | `failed to demangle` or instantiation failure | Swift runtime pinned to the SDK generation and vendored as a unit | pin previous Swift tag |
| No WindowServer | app hangs in first commit | the runtime runs headless in tests (pixels into a buffer); the server is a separate edge | app runs with the offscreen context |
| Framework depends on stdio | build failure by construction | `-nostdinc` allowlist in `run-host.sh` | n/a — the build refuses |
| Layer violation | `forge` `E-LAYER` | manifest fences | remove the edge |

## 7. Phased delivery

Each phase ends with something runnable and is reversible on its own.

**AR-0 — Prove the seam (now).** Done when the frameworks build with no host headers and
a window can be driven end to end offline. *Acceptance:* `Tests/apps/ui-runtime` prints
25 passing checks and writes both frames; `run-host.sh` refuses a planted `#include
<stdio.h>`; `forge graph` shows the four edges above. **State: done this session, see §2.**

**AR-1 — dyld and the C layer (W2).** Pin objc4, libdispatch, libc++ and CoreFoundation
as `fetch = true` VENDORS entries with `_PROVENANCE`, together with their manifests;
add `dyld` (APSL-2.0). *Acceptance:* a stock command-line Mac binary built with Apple's
cctools loads, resolves its C-layer imports and prints its output. Rollback: the dyld
component returns to `state = "absent"` and the loader keeps the static path.

**AR-2 — Foundation breadth (W2/W4).** Grow `Foundation` from the seed against the
census providers; no new layer. *Acceptance:* the Keynote census's `Foundation` 236 and
`CoreFoundation` 419 rows are resolvable; the T1 probe app runs its main loop.

**AR-3 — Window server and CoreAnimation (W4).** IOSurface, the server's commit path,
and a software backend. *Acceptance:* the `ui-runtime` window is composited by the real
server instead of the test harness, and input arrives from the device path.

**AR-4 — AppKit breadth (W5).** Drive the 181-class surface from the Keynote census,
milestoned as Terminal, then a second application. *Acceptance:* Terminal runs as a
downloaded `.app`.

**AR-5 — Swift runtime and SwiftUI (W7).** Vendor the Swift runtime (Apache-2.0),
then implement SwiftUI clean-room as a thin layer over AppKit and CoreAnimation using
the Gemini census's 2,475-symbol list as the work list. *Acceptance:* the SwiftUI probe
app opens a window, lays out text, updates state and resizes, with every step recorded.

**AR-6 — Xcode-built artifacts (W7+).** Not Xcode the IDE. `.app`, `.framework`, `.dylib`
and `.xpc` produced by Xcode's toolchain load unchanged, code-signed per S12.
*Acceptance:* an app built on macOS with `xcodebuild` and copied over runs without
recompilation.

### Riskiest assumption, and the spike that tests it

The roadmap above assumes the permissive half can carry the runtime: that dyld, objc4,
CoreFoundation, libc++ and the Swift runtime, vendored from Apple's releases and built by
our toolchain, are enough that the clean-room half only has to implement what Apple keeps
closed. If that assumption fails — say the Swift runtime will not build against our
libSystem — AR-5 is wrong by a year, not a week.

The spike that settles it is AR-1's acceptance: build one stock command-line binary
against the vendored C layer. It is cheap, it needs no window server, and every later
phase consumes its result. Until it runs, no AR-4 or AR-5 date is worth stating.

## 8. Licensing ledger

Everything the plan needs is permissive; nothing in it requires a GPL or LGPL file.

| Piece | Source | Licence | Use |
|---|---|---|---|
| XNU | apple-oss-distributions/xnu | APSL-2.0 | kernel |
| objc4 | apple-oss-distributions/objc4 | APSL-2.0 | runtime |
| libdispatch | apple-oss-distributions/libdispatch | Apache-2.0 | runtime |
| CoreFoundation | apple-oss-distributions/CF | APSL-2.0 | runtime |
| dyld | apple-oss-distributions/dyld | APSL-2.0 | loader |
| libc++ / libc++abi | llvm-project (pinned in VENDORS) | Apache-2.0 WITH LLVM-exception | C++ runtime |
| Swift runtime | swiftlang/swift | Apache-2.0 | Swift apps |
| AppKit, CoreGraphics, CoreText, CoreAnimation, SwiftUI | this tree, clean-room | BSD-2-Clause | the closed half |
| `darwin` AppKit, Foundation, CoreGraphics, Onyx2D, CoreData, CoreServices | branch `darwin`, file by file (ADR-43) | MIT | the closed half, seeded |
| `darwin` CoreFoundation | branch `darwin`, reference only (ADR-43) | APSL-2.0 | ABI evidence, not shipped |
| `darwin` CFNetwork, DirectoryService, OpenDirectory | branch `darwin` (ADR-43) | APSL-2.0 | interface headers |
| Toolchain | llvm-project, ld64.lld | Apache-2.0 / LLVM | build |

Refused on licence grounds: GNUstep's AppKit (LGPL — admissible only file by file, after
audit, never as a directory import per 08-frameworks.md Tier 2), any GPL linker, and any
"convenience" copy of an Apple closed binary. The `forge` licence gate (`E-LICENSE`) already
enforces the ledger on every component that enters the tree.

Two pins are ready to use when AR-1 starts, read from the upstream repositories on
2026-12-09: `objc4` tag `objc4-951.7` at `ebfe77e64331034c867285a95d3ac205203291d5`,
`libdispatch` tag `libdispatch-913.60.2` at
`a2b7cb29e20128002bc5478ea0bf715357409e14`. They are not in VENDORS yet on purpose:
ADR-30 admits a directory only with its manifest, and a pin without a component is a
half-state the vendors check cannot verify.

## 9. Open questions

- Which Swift release matches the SDK generation, and who tracks the drift? (08-frameworks
  asks the same; it blocks AR-5, not AR-1.)
- Does `libswift_Concurrency` need its own component, or does it build with the runtime?
- How much of `MetricKit` (215 symbols, 185 weak in Gemini) must exist for a SwiftUI app
  to launch rather than degrade? Weak imports make this a probe question.
- Does the WindowServer composite in-process for single-window apps, or always out of
  process? AR-3 needs an answer; the test harness works either way.
- Is Xcode's *compiler* surface in scope, or only the artifacts it produces? This
  document assumes artifacts only (ADR-42).
