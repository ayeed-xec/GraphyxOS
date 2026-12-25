<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# 08 — Frameworks

> Background document. [SYSTEM-DESIGN.md](SYSTEM-DESIGN.md) is the design of record; where this document disagrees with it, SYSTEM-DESIGN.md is right. Status lives only in [STATUS.md](STATUS.md).

This document specifies the framework strategy: three sourcing tiers with
their rules, a coverage map of the framework families against those tiers, a
concrete inventory with first milestones, the ML story built on MLX, and what
"we must run Xcode" actually means. It is for anyone implementing or porting
a framework, and for anyone deciding whether a given piece of code may enter
the tree. The graphics stack these frameworks sit on is
[07-graphics.md](07-graphics.md); the license rules cited throughout are the
hard rule from [01-principles.md](01-principles.md).

## Three tiers, three sets of rules

Every framework component is sourced through exactly one of three tiers. The
rule for choosing among them is short: prefer Tier 1; where Apple's code is
closed or incomplete, take Tier 2 if a qualifying implementation exists;
otherwise Tier 3. A single framework can mix tiers across its subcomponents —
CoreAnimation's client library and its server behavior have different
provenance, for example — so the tiers apply per component, not per name.

### Tier 1 — Apple's own open-source releases

Where Apple publishes a component, we vendor Apple's release. This covers
CoreFoundation, libdispatch, libpthread, libclosure, objc4, pieces of
Security, libxpc where published, and kernel-adjacent families like hfs and
IOHIDFamily. The authoritative list of what is published is the release index
at [opensource.apple.com/releases](https://opensource.apple.com/releases/)
(components are also listed per release at
[opensource.apple.com/projects](https://opensource.apple.com/projects/), and
the sources live under [github.com/apple](https://github.com/apple)). We do
not maintain our own notion of which versions exist: the index is the list,
and inventing a version number is a documentation bug.

The rules for this tier are the ones the kernel already follows
([03-kernel.md](03-kernel.md)):

- Vendored source sits unmodified in the tree; our changes are a quilt patch
  series applied by the build, each patch carrying a `why:`/`fate:` header.
- Every imported file keeps its upstream license header (these releases are
  APSL-licensed, which the license policy accepts).
- The per-directory license audit is a build gate, not a convention.

### Tier 2 — permissively licensed seeds

Where Apple's code is closed or incomplete, we may adopt an established
implementation, and the license test is strict: BSD, MIT, Apache-2.0, Zlib or
ISC only. No LGPL, no GPL-derived code, no "mostly permissive with one
problematic file" — the audit either passes the whole directory or the
adoption does not happen.

The most important Tier 2 case is AppKit itself, and there are two candidate
seeds. The first sat in the old tree: GRAPHYX's own framework sources there
under `old:Frameworks/` (AppKit, Foundation, CoreGraphics, CoreText and more),
which the earlier desktop tree states were clean-room originals released under BSD or
MIT terms. They are read only in history now, and DESIGN.md §6.3 makes them the
first choice, each framework passing a license check, a quality gate (no
unresolved symbols) and spec coverage before it is built in, and being
reimplemented from spec if it fails. The
second is the mySTEP-lineage AppKit PureDarwin maintains under
`src/Frameworks`
([github.com/PureDarwin/PureDarwin](https://github.com/PureDarwin/PureDarwin)),
described as BSD-licensed; mySTEP's history touches GNUstep, which is LGPL,
so that seed is admissible only file by file after the audit, never as a
directory import. Either seed carries the caveat that shapes the work: its
AppKit binds to a window server protocol that is not ours. We re-bind to
ours. The binding layer — how a view's layer tree reaches the server,
how events arrive — is rewritten against the window server designed in
[07-graphics.md](07-graphics.md); what we keep from the seed is the API-shape
and behavioral work that is binding-independent. The same logic applies to
the rest of their `src/Frameworks` set (Foundation, CoreGraphics, CoreText,
QuartzCore, OpenGL), each taken under its own license check.

Tier 2 adoption is a beginning, not a completion. A seed enters the tree with
its gap list written into this document's inventory, and the gap list only
shrinks by work, not by optimism.

### Tier 3 — clean-room implementations

For what neither tier covers, we write clean-room implementations: study
Apple's public headers, documentation and observed binary behavior; specify;
then implement from the specification, never from anything derived from
Apple's compiled code. The
protocol is in [01-principles.md](01-principles.md), including the two-person
split between specification and implementation where practical.

Tier 3 currently owns the hardest items in the project:

- **Metal API internals, shader pipeline, backends** — the full design is in
  [07-graphics.md](07-graphics.md); the headers are Apple's metal-cpp
  (Apache-2.0), the implementation is ours.
- **CoreAnimation server behavior** — the client library surface is public;
  the render-tree semantics the server must honor are observable behavior
  only.
- **CoreText internals** — the public API is documented; font shaping and
  measurement internals are closed.
- **The media stack** — audio and video frameworks, codecs as far as
  licensing permits.
- **The CoreML serving layer** — see the MLX section below for what sits
  above it.

## Coverage

The chart maps framework families to their sourcing tier and marks honestly
which are settled by vendoring and which are major new work. Green means done
by vendoring or adoption; amber means a seed exists and the remaining work is
substantial; red means we write it clean-room from nothing.

![Framework families by sourcing tier: Tier 1 vendored, Tier 2 permissive seed, Tier 3 clean-room](diagrams/frameworks-coverage.svg)

Figure: each framework family against its sourcing tier. Most of the hard
work concentrates in the graphics and media families — nothing about this
chart is an accident.

## Order of attack

The chart says where code comes from; the order below says what gets built
when, and each step exists because the next one leans on it.

1. **CoreFoundation, objc4, libdispatch, libpthread, libclosure** — Tier 1,
   vendored, cross-built on Linux hosts. Nothing else in the tree builds
   without them, and they are the layer most other people have already
   exercised on non-Apple hosts, which makes them the cheapest real
   compatibility wins on the board.
2. **dyld, libc++, the linker lineage** — a "hello world" Mach-O loads and
   runs. This is the point where stock command-line Mac binaries become the
   test suite: they either load or they name the missing symbol.
3. **CoreGraphics and CoreText** against a headless software target — no
   window server yet, pixels into a buffer a test can read. Context and text
   semantics are worked out here, where failures are cheap to reproduce.
4. **IOSurface, then the window server, then CoreAnimation** — the triangle
   from [07-graphics.md](07-graphics.md): the server needs surfaces to
   composite, CoreAnimation needs the server to commit to, and none of it is
   demoable until all three exist. Still all software rendering.
5. **AppKit**, re-bound to the stack from step 4, driven toward the Terminal
   milestone from the inventory. Terminal is chosen deliberately: it is a
   real shipping-quality Mac application whose AppKit surface — windows,
   views, menus, alerts, text — is large enough to be honest and small
   enough to be reachable.

The order is bottom-up on dependencies and top-down on risk at the same
time: the riskiest items (the window server triangle, Metal's shader
pipeline) start as soon as their dependencies exist rather than last, so the
schedule's surprises surface early.

## How a framework knows it is done

[02-architecture.md](02-architecture.md) sets the definition: a framework is
done when real Mac binaries link and behave, not when the symbols exist. The
mechanism that makes that checkable lives in the build harness
([05-build-system.md](05-build-system.md)):

- **ABI tests.** Every framework ships a suite that links against the public
  headers as an outside application would and asserts observed behavior —
  return values, mutation semantics, notification ordering. A suite that
  only checks "the symbol exists" does not count and will not pass review.
- **Stock-binary probes.** Small, freely redistributable Mac applications
  and command-line tools are run against the tree in CI. Each framework row
  in the inventory names the probe that currently proves its milestone.
- **No-stubs enforcement.** The states, the failure rules and the audit are
  the ones defined in [01-principles.md](01-principles.md): absent,
  unimplemented-selector errors or honest error paths — never a body that
  pretends.

The inventory's "first milestone" column is written in application terms so
that this machinery has something concrete to assert. When a row's milestone
passes its probe on CI, the row moves; nothing in this document is a
milestone because someone believes it.

Two readings of the chart are worth making explicit. First, the Tier 1 column
is full but shallow: CoreFoundation, objc4, libdispatch and friends are
settled by vendoring, and that settles a large fraction of what every binary
loads — which is why they come first. Second, the Tier 3 column is where
compatibility is actually won or lost. A stock Mac application does not care
whether CoreFoundation was vendored; it cares whether CoreAnimation commits
behave. The tiers describe where code comes from, not where risk lives.

## Inventory

Concrete sourcing and first milestones. A first milestone is a working
scenario an application exercises, not a completeness percentage — "AppKit
complete" is not a milestone, "enough AppKit for Terminal" is.

| Framework | Current best source | License | Gap notes | First milestone |
| --- | --- | --- | --- | --- |
| CoreFoundation | Apple release, Tier 1 | APSL-2.0 | Cross-build on Linux hosts via the harness | launchd runs on it |
| objc4 | Apple release, Tier 1 | APSL-2.0 | Cross-build; class and selector ABI pinned to target | A two-class program with categories and protocols runs |
| libdispatch | Apple release, Tier 1 | Apache-2.0 | Same cross-build discipline as objc4 | GCD queues serve launchd and Foundation |
| libpthread / libclosure | Apple releases, Tier 1 | APSL-2.0 | Same cross-build discipline as objc4 | Blocks and threads in the T1 test app |
| dyld | Apple release, Tier 1 | APSL-2.0 | Agrees with the SDK's `.tbd` stubs and the linker ([13-toolchain-sdk.md](13-toolchain-sdk.md)) | A two-dylib `.app` loads and runs |
| libc++ / libc++abi | LLVM releases | Apache-2.0 WITH LLVM-exception | Pinned with the stage-1 toolchain | C++ exceptions cross a dylib boundary |
| Foundation | Tier 2 seed (in-tree GRAPHYX Foundation, audited) + our fills | BSD/MIT (seed) | Closed at Apple; seed re-bound to our stack | Our own daemons and tools link it |
| AppKit | Tier 2 seed (in-tree GRAPHYX AppKit, audited; PureDarwin's file by file) | BSD/MIT (seed) | Re-bind to our window server; behavior gaps against stock apps | NSWindow + NSView + NSAlert enough for the T3 test app, then Terminal |
| CoreGraphics | Tier 3 (headers public in the SDK) | — | Closed at Apple; context and path semantics are the work | CGContext draws the text and rects Terminal needs |
| CoreText | Tier 3 (headers public) | — | Closed internals; font parsing and shaping | Measure and draw Latin text without fallback surprises |
| CoreAnimation (QuartzCore) | Tier 3 (headers public) | — | Client library plus server render-tree semantics | A committed layer tree composites in the window server |
| Metal | Tier 3; headers are metal-cpp | Apache-2.0 (headers) | See [07-graphics.md](07-graphics.md) — shader pipeline is the hard part | Clear a framebuffer through the software backend |
| CoreAudio | Tier 3 (headers public) | — | Closed at Apple; HAL and format handling | Play a sine wave through the HD-audio path |
| Security | Tier 1 pieces + Tier 3 fills | APSL (pieces) | Which pieces build standalone is unverified per release | Verify a code signature at launch |
| CoreML / MLX | MLX: Apple release, Tier 1 (MIT); serving layer: Tier 3 | MIT (MLX) | Serving layer on our Metal; see below | An MLX example model runs end to end |

Three rows deserve a note. **dyld** sits awkwardly between framework and
toolchain — [02-architecture.md](02-architecture.md) flags the same edge —
and it is listed here because applications load it at runtime, whatever the
build graph says. **Security** is the row most likely to move: Apple's
published pieces depend on corecrypto, whose source is available under its
own APSL-style license ([github.com/apple/corecrypto](https://github.com/apple/corecrypto))
but needs a per-file license check before any import. **Foundation** is
listed as Tier 2 even though CoreFoundation — its C layer — is Tier 1; the
two ship together and are tested together.

## MLX and the ML story

Running, training and fine-tuning LLMs on this system is a first-class
workload, not a demo we record someone else doing. The plan rests on one
fact: MLX, Apple's open-source array framework for unified memory, is
MIT-licensed and published at
[opensource.apple.com/projects/mlx](https://opensource.apple.com/projects/mlx)
— with C++, C, Python and Swift bindings, and PyTorch backend integration on
the Mac. It is the realistic path for models on our system.

The stack is short: PyTorch and MLX APIs on top; MLX in the middle; our Metal
implementation underneath; the kernel's memory work holding it up. Each layer
has a named dependency:

- **Metal** ([07-graphics.md](07-graphics.md)) must deliver the compute
  surface — buffers, command encoding — before any model runs. The software
  backend makes the path testable on GPU-less machines, slowly.
- **Kernel memory** ([03-kernel.md](03-kernel.md)) owns the parts model
  workloads stress: unified-memory allocation, large pages to keep TLB
  pressure down on gigabyte weights, and GPU shared memory as a
  managed-memory client with its own pager.
- **MLX itself** is vendored Tier 1 and builds against our Metal surface;
  where MLX assumes Apple silicon behaviors our hardware does not have, the
  gap is a portability bug to fix in our tree, not a reason to fork.
- **The PyTorch compatibility route** is MLX's PyTorch backend integration,
  which exists on the Mac; running it on our system means our Metal must be
  good enough for MLX, not that we reimplement PyTorch.

The compute side of running third-party workloads — what CUDA-native
software sees on this system — is owned by [09-compat.md](09-compat.md);
this document owns the native ML stack above our Metal.

## The Xcode story

Be precise about the claim, because the imprecise version is a promise we
cannot keep.

Running Apple's Xcode binary on our OS is not a day-one claim. Xcode is an
enormous AppKit application tied to closed services, and it runs when the
framework inventory above — AppKit, CoreAnimation, the window server, Metal —
is close to complete. We will not pretend otherwise.

What "we must run Xcode" really means, and what we actually commit to, is the
toolchain expectation Mac developers carry: the pieces that Xcode-built
products assume at runtime, and the ability to build the artifacts those
products take for granted. Concretely:

- **Runtime pieces we ship:** dyld from Apple's releases, libc++ and
  libc++abi, the Objective-C runtime (objc4, Tier 1), and the Swift runtime
  — Swift is Apache-2.0 with its runtime components included
  ([github.com/swiftlang/swift](https://github.com/swiftlang/swift)), so the
  runtime is vendorable where the compiler story allows.
- **Formats we produce:** the same `.app`, `.framework` and `.dylib` bundle
  and binary formats macOS tooling emits. An artifact built for our system
  is shaped like a Mac artifact, because the whole compatibility argument
  depends on it.
- **Linker lineage:** ld64, cctools and dyld come from Apple's releases, so
  the object-file and load-command dialects match what Mac binaries expect
  rather than approximating them.
- **Our own Xcode-equivalent surface** — project model, build graph UI, the
  debugger experience — is a later, separate project. We name it here so the
  gap is a decision on the record, not a surprise.

A developer on GRAPHYX builds with our toolchain (LLVM/clang per
[03-kernel.md](03-kernel.md), driven by the harness in
[05-build-system.md](05-build-system.md)) and produces artifacts that are
indistinguishable in format from Mac-built ones. That is the commitment. The
IDE comes much later, if the platform earns it.

## Golden Gate parity — the 27.2.1 target

Owner's decision (2026-12-10): the API **ceiling** for the framework lane is
macOS 27.2.1 "Golden Gate". This supersedes
[15-foundation.md](15-foundation.md) §10's recommendation to hold the ceiling
at a measured curve, and it does not move the **ABI floor**, which stays 10.15
([13-toolchain-sdk.md](13-toolchain-sdk.md:59)): a 10.15 app must keep running,
and 27.2.1 is the newest API a developer may compile against and expect to work.

### Where the number comes from

Two sources, two jobs. The **public documentation index** is the committed
number: it is generated from the shipping release and is publicly published
reference material, not a redistributable asset, so names and counts may stay
in the tree. An **installed SDK** is the exact pinned surface of one release,
measured on the developer's own machine and never committed.

It is measured against Apple's **public documentation index**, which is
generated from the shipping release and is publicly published reference
material, not a redistributable asset:
`https://developer.apple.com/tutorials/data/index/<framework>` returns every
documented symbol with its path and type. The parity command walks it and
stores **names and counts only** in `Docs/spec/parity/` — no Apple prose, no
Apple headers, nothing that needs Apple's permission to keep in the tree.

Measured 2026-12-10 against what this tree supplies today:

| Framework | classes | protocols | methods | properties | all symbols | ours (classes/protocols) |
|---|---:|---:|---:|---:|---:|---|
| Foundation | 637 | 142 | 8,533 | 20,590 | 51,494 | 331 / 12 |
| AppKit | 694 | 347 | 9,463 | 10,309 | 39,733 | 0 / 0 (C façade) |
| CoreData | 138 | 6 | 595 | 862 | 3,430 | — |
| QuartzCore | 68 | 14 | 238 | 764 | 2,054 | — |
| CoreGraphics | 33 | 1 | 323 | 610 | 6,070 | C functions only |
| CoreText | 14 | 2 | 2 | 950 | 5,059 | C functions only |

The index tracks the current documentation generation, so a run is only
comparable with a run of the same generation; the snapshot records which one it
was.

**The SDK source pins one release.** `forge parity --framework all --sdk <path>`
walks `<sdk>/System/Library/Frameworks/<Name>.framework` and diffs those names
against ours, printing counts and the missing classes; it writes nothing.
`Tools/ci/check-parity.sh` runs it automatically when `xcrun --sdk macosx
--show-sdk-path` answers, honours `MACOS_SDK` when that is set (and fails if the
path is not an SDK), and prints `parity-sdk: no macOS SDK found` rather than
passing quietly when neither is available.

On 2026-12-10 this machine ran macOS 26.3 with CLT SDKs up to
`MacOSX26.2.sdk`, which gives a working calibration but not the target: against
that SDK the diff is `total missing class 576, protocol 201` across the six
frameworks, led by `quartzcore` (no implementation at all) and `foundation`
(152 of the SDK's 276 classes absent). The 27.2.1 run is the same command once
the machine is updated, and its list — not the index's counts — is the work
queue for G-4 and G-7.

### The finding that sets the plan: the Objective-C surface is frozen

Sampled `introducedAt` from the index — every 15th Foundation class (43 pages)
and every 11th AppKit class (64 pages):

| | 10.x or earlier | 11–15 | 16+ (26/27) | no macOS version recorded |
|---|---:|---:|---:|---:|
| Foundation | 43 | 0 | 0 | 0 |
| AppKit | 30 | 3 | 2 | 29 |

The two modern AppKit classes in the sample are `NSBackgroundExtensionView`
(26.0) and `NSTextSelectionManager` (27.0). So Foundation's 340-class gap
against our tree is **API from 2001–2019 that we never had**, not API from
2026–2027 that arrived; and the genuinely new Objective-C tail is a handful of
classes. 27-era growth is Swift: structs, enums, protocols and generics.

Three consequences, and they are the plan:

1. Fill the Objective-C surface to the **27.2 set**, not to a 10.15 floor.
   Owner's decision (2026-12-10): every framework targets 27.2, so a class
   Apple documents for 27.2 is in scope whether it arrived in 10.4 or 26.0.
   The 10.15 number keeps its other meaning only — the ABI floor a prebuilt
   app may rely on — and never caps what we implement.
2. Ship the Swift overlay **from permissive source**, so 27 parity is parity by
   construction rather than by imitation. This is the single largest lever in
   the whole roadmap and it is entirely MIT/Apache.
3. Hand-write a short, enumerable modern tail: the 16+/27-era Objective-C
   classes, plus the newest Swift-only Foundation API.

### The permissive ledger

Licence read from GitHub's licence API on 2026-12-10. A row is a candidate, not
an adoption: each still has to clear ADR-33's per-file audit and gain a
`VENDORS` pin before a byte enters the tree.

| Source | Licence | What it buys | Status |
|---|---|---|---|
| `swiftlang/swift` (stdlib) | Apache-2.0 WITH LLVM-exception | The Swift runtime itself (`swiftCore`); nothing in column 3 works without it | **Required** |
| `swiftlang/swift-foundation` | Apache-2.0 | The 27-era Foundation in Swift — the same sources Apple ships as FoundationEssentials and FoundationInternationalization | **Candidate, highest value** |
| `swiftlang/swift-corelibs-foundation` | Apache-2.0 | `FoundationNetworking` (URLSession), `FoundationXML` (XMLParser) | Candidate |
| `swiftlang/swift-corelibs-libdispatch` | Apache-2.0 | GCD, at a better licence than the APSL-2.0 alternative | Candidate |
| `swiftlang/swift-corelibs-xctest` | Apache-2.0 | XCTest: what `swift test` and Xcode's test action need | Candidate |
| `gnustep/libobjc2` | MIT | ObjC 2.0 runtime with ARC and blocks, if objc4's APSL-2.0 ever becomes a problem | **Fallback, not adopted** |
| `OpenSwiftUIProject/OpenSwiftUI` | MIT | SwiftUI's attribute graph and view tree, reverse-engineered and MIT | Study now, seed decision at M-5 |
| `TokamakUI/Tokamak` | Apache-2.0 | A SwiftUI-compatible renderer with AppKit and DOM targets | Alternative seed |
| Cocotron-derived trees | MIT | The AppKit and Foundation that are already vendored | In tree |
| `stackotter/swift-cross-ui` | none declared | — | **Excluded** until the repository states a licence |
| GNUstep `libs-base` | GPL-3.0 / LGPL-2.1 | — | **Rejected**, copyleft |
| Darling `libxpc` | GPL-3.0 | — | **Rejected**, copyleft (already pruned by ADR-37) |
| Cairo | LGPL-2.1 / MPL-1.1 | — | MPL files only, as today |

### The Apple-shaped structure

Two shapes, and both are needed.

**In the tree, one component per directory, in Apple's own open-source
convention.** `Sources/`, `Tests/`, `include/`, an umbrella header and a module
map — the shape a developer already knows from `swift-foundation` and from
`objc4`. A component directory holds first-party material only; the seed it
adopts from is pristine third-party code and lives outside it, under
`Vendor/<vendor>/<component>/`, pinned in `VENDORS`:

```
Frameworks/AppKit/
  manifest.toml            # tier, licence, dependencies, pin
  include/AppKit/          # public headers
    AppKit.h               # umbrella: the only header an app includes
    module.modulemap       # framework module, umbrella header
    NSWindow.h
  src/                     # implementation
  patches/                 # deltas to the adopted seed, applied by patchseries
  Tests/                   # behaviour tests

Vendor/cocotron/foundation/        # the MIT seed Foundation adopts from
Vendor/apple-oss/corefoundation/   # the APSL-2.0 seed CoreFoundation adopts from
Vendor/apple-oss/objc4/            # the APSL-2.0 seed our libobjc adopts from
```

A component that adopts from a seed names it in `[vendored] path` in its own
manifest, so the parity engine and the gates find the seed from the manifest
rather than from a folder name.

**Built, an SDK that looks like Apple's**, because that is what makes a
developer's unchanged build work:

```
build/sdk/graphyx-27.2.sdk/
  SDKSettings.json
  SDKSettings.plist
  System/Library/Frameworks/AppKit.framework/
    AppKit                       # the Mach-O
    AppKit.tbd                   # text-based stub for linking without the binary
    Headers/                     # -> Versions/A/Headers
    Modules/module.modulemap
    Resources/ -> Versions/A/Resources
    Versions/A/{AppKit,Headers,PrivateHeaders,Resources}
  System/Library/Frameworks/{Foundation,CoreData,QuartzCore,...}.framework/
  System/Library/PrivateFrameworks/
  usr/include/
  usr/lib/{libSystem.B.tbd,libobjc.A.tbd,libdispatch.tbd,...}
```

Two rules fix the identity: `CanonicalName` is `graphyx-27.2` and never
`macosx*` (ADR-45, `13-toolchain-sdk.md` G4), and availability is expressed
through clang's `availability` attribute under our own macro, so one header
compiles here and on a Mac:

```c
#define API_AVAILABLE(_ver) __attribute__((availability(graphyx, introduced=_ver)))
```

Which flag, if any, silences clang's unknown-platform warning for the
`graphyx` platform name is established in G-2 by building it, not assumed here.

### The cuts

Seven disjoint cuts. A cut owns its directories and edits no other cut's
headers — the same ownership rule as §"How the work is cut" in
[15-foundation.md](15-foundation.md) §6. G-4 absorbs that document's P-2..P-6,
which stay valid as its internal work list.

| Cut | Owns | Depends on | Gate |
|---|---|---|---|
| G-1 parity engine | `Tools/forge/src/parity.rs`, `Tools/ci/check-parity.sh`, `Docs/spec/parity/` | — | `forge parity --framework foundation` reproduces the table above; adding a declared symbol raises the count and losing one fails the gate |
| G-2 SDK shape | `Tools/forge/src/sdk.rs`, `Tools/forge/src/sdkfw.rs`, each component's `include/*/module.modulemap`, `Tools/ci/check-sdk.sh` | G-1 | a sample outside the tree compiles with `-isysroot build/sdk/graphyx-27.2.sdk -framework AppKit`; every framework has a versioned bundle and a `.tbd` |
| G-3 Swift runtime spike | `Tools/swift/`, additions to `Foundation/libSystem/` | — | a Swift file with a struct, a class, a protocol and a Foundation call compiles and **runs** on the host against our seam, not the system one; timeboxed, go/no-go |
| G-4 Foundation to the 27.2 surface | `Frameworks/Foundation/` | G-1, G-2 | 356 of 356 adopted `.m` compile; the link wall is green; every class in Apple's 27.2 Foundation index is present with a behaviour test (owner decision 2026-12-10: 27.2, not the 10.15 floor) |
| G-5 AppKit object model | `Frameworks/AppKit/` | G-2, G-4 | `NSApplication`, `NSResponder`, `NSWindow`, `NSView`, `NSControl` are real ObjC classes; a window opens on the window-server seam; a nib loads |
| G-6 Swift overlay | `Foundation/swift-foundation/` | G-3 | `import Foundation` in Swift resolves the sampled 27.2 names; G-1's count rises without a new Objective-C class |
| G-7 The modern tail | `Frameworks/AppKit/src/modern/`, `Frameworks/CoreData/`, `Frameworks/QuartzCore/` | G-5, G-6 | each 16+/27-era class has a behaviour test; a CoreData fetch and a Core Animation fade pass |

### Milestones

| # | Ships | Cut | Agent-weeks |
|---|---|---|---:|
| M-1 | Parity is a number, and a gate | G-1 | 2–3 |
| M-2 | An SDK a compiler accepts | G-2 | 3–4 |
| M-3 | Swift runs on our seam — go/no-go for 27 by construction | G-3 | 3–5 |
| M-4 | Foundation at the 27.2 surface, linking and tested | G-4 | 10–14 |
| M-5 | A window, a control, a nib | G-5 | 10–16 |
| M-6 | `import Foundation` at 27.2 names | G-6 | 6–10 |
| M-7 | The 27-era tail, CoreData, QuartzCore | G-7 | 12–20 |

### Cut status (measured 2026-12-10, on this tree)

| Cut | State | Evidence |
|---|---|---|
| G-1 | **Done.** | `check-parity.sh` exit 0 (foundation: 331 classes, 12 protocols supplied); a deleted `@interface NSArray` line moved supply to 330 and the gate exited 1; restored, it passed again. |
| G-2 | **Done for headers and bundles; the executable link waits on a real libSystem.** | `forge sdk` emits `build/sdk/graphyx-27.2.sdk` (symlinked sysroot), `SDKSettings.json` clang parses without the "could not be parsed" warning, and versioned `Foundation.framework` bundles whose binary symlink resolves. A sample outside the tree compiles and links as a dylib against the SDK with `-framework Foundation -framework CoreGraphics`. Linking an **executable** still fails: ld rejects platform `graphyx` in `.tbd` targets and x86_64 wants `dyld_stub_binder`. `libSystem.tbd` is emitted from the seam header (15 symbols) so stub and seam cannot drift; the linker-side work is S13's, not a regression. |
| G-3 | **Spike measured, no-go for now — go stays open.** | `libswiftCore.dylib` (host CLT, 5.0) demands 261 undefined symbols: objc4 64, libm 48, libc 26, pthread 25, stdio 20, ICU 20, CoreFoundation/Foundation 20, libc++ 19, compiler-rt 5, dyld 3, BlocksRuntime 2, unclassified 9. Our seam (`surface.h`) declares 15 functions and supplies 10 of the demand. The 20 ICU and 19 libc++ symbols are the two largest gaps and both have permissive-licence answers (icu4c, libc++). No-go is the *build* risk (R-1), not the symbol count. |

Critical path is M-1 → M-2 → M-3 → M-6, with M-4 → M-5 running beside it.
Full documented 27.2 coverage lands at **9–14 months** of parallel agents at the
rate this lane has run. M-3 moves that by quarters in either direction, which is
why it is a timeboxed spike and not a milestone anyone plans around.

### Risk register

| # | Risk | Likelihood | Impact | Retired by |
|---|---|---|---|---|
| R-1 | `swiftCore` will not build against a non-Darwin libSystem: the runtime makes intrusive assumptions about `_swift_stdlib_*`, the concurrency runtime and `dyld` | High | Fatal to parity by construction | G-3, first week: build the smallest thing first and stop the moment it needs a Darwin-private symbol |
| R-2 | Prebuilt SwiftUI apps call SwiftUI's internal C++ attribute-graph symbols, not its public API, so ABI compatibility is a far larger job than source compatibility | High | "Runs SwiftUI apps" degrades to "recompiles them" | Dump what `fixtures/swiftui-probe.app` imports, read OpenSwiftUI's coverage against that list, decide at M-5 |
| R-3 | The public index is not a pinned 27.2.1 specification; it follows the current beta | Medium | Parity numbers drift between runs and read as regressions | Snapshot per release and record the generation in the file (G-1); take the pinned name list from `forge parity --sdk` against an installed 27.2.1 SDK |
| R-4 | CoreData has no permissive seed anywhere, in any project | High | 138 classes of clean-room work, or no CoreData | Owner decision, below |
| R-5 | A transitive Swift package (`swift-collections`, `swift-syntax`, `swift-atomics`) drags a copyleft file in | Low | A copyleft file enters the tree | Every pin goes through `Tools/fetch/` and `check-vendored-licenses.sh`, exactly as today |
| R-6 | The Swift layer has no riscv64 backend for our ABI, weakening the three-architecture claim (ADR-44, ADR-46) | Medium | riscv64 coverage becomes partial | Gate arm64 and x86_64 for Swift, and state riscv64 as unavailable for that layer until a backend lands — do not claim it |

### Owner decisions

1. **CoreData.** Clean-room the 27.2 subset, or declare it out of scope for
   27.2 parity? *Recommended: 10.15 subset, deferred to M-7.*
2. **SwiftUI.** Source compatibility — an app recompiled against our SDK
   works — or ABI compatibility, where a prebuilt app runs? *Recommended:
   source first, and treat ABI as its own investigation after M-5, on R-2's
   evidence rather than hope.*
3. **Xcode.** Is Xcode itself a 27.2.1 milestone, or does it follow parity?
   *Recommended: it follows; Xcode is a consumer of M-2 through M-6, not a
   prerequisite for them.*
4. **The SDK's name.** `graphyx-27.2.sdk` states the API generation it targets
   without claiming to be Apple's. *Recommended: keep it, and keep
   `CanonicalName` ours.*

## Open questions

- Which Security components actually build standalone on Linux hosts, and
  what does the corecrypto per-file license audit permit? This gates the
  code-signing milestone and nothing else in the inventory moves until it is
  answered.
- Which in-tree GRAPHYX frameworks pass the DESIGN.md §6.3 audit? Nobody has
  run it yet, and the inventory's seed column is a hypothesis until someone
  does.
- Where does Foundation cross from Tier 2 seed to Tier 3 rewrite — or does
  it never cross? The seed's API coverage versus the behavior stock
  applications expect needs a measured comparison, not a preference.
- OpenGL: PureDarwin ships it under `src/Frameworks`, and Mesa (MIT) has a
  mature implementation. Do we need an OpenGL layer at all, and if so, does
  it run on our Metal or on the backends directly? Unwritten either way.
- Swift runtime version pinning: which Swift release matches the ABI target
  of the 27.2.1 generation, and who tracks the drift? Open below G-3: the
  Swift release is chosen by the spike that makes its runtime link against
  our seam, and pinned with the rest of the toolchain in `Tools/toolchain/`.
- SwiftUI now has a row and an owner in the Golden Gate section above: G-6
  for the Swift overlay and G-7 for the view layer, with OpenSwiftUI (MIT) as
  study material. What is still open is R-2's question — whether the target
  is source compatibility or ABI compatibility — and that is an owner decision
  taken on evidence after M-5, not a preference.
- The media stack has no document and no owner. It is the largest row in the
  inventory without a design; it needs one before anyone promises video.
- Should the inventory gain a "verified against stock binary" column — an
  application that exercises each milestone — so "done" is always a tested
  statement? [02-architecture.md](02-architecture.md) defines done as "real
  Mac binaries link and behave"; the inventory does not yet track it per row.
