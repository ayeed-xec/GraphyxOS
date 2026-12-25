<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# GRAPHYX

GRAPHYX is an open-source operating system that aims to run software built for macOS
26.5. The idea is the one ReactOS applies to Windows: provide the same interfaces and
the same behaviour from open code, so that existing programs run unmodified.

It is built from three kinds of code:

- **Apple's open-source releases** for macOS 26.5: the XNU kernel, dyld, libdispatch,
  the Objective-C runtime and others, pinned to the published tags in `VENDORS`.
- **Other open-source projects**, such as LLVM and FreeBSD's `msun`.
- **Our own code** where Apple publishes nothing or publishes it on terms that do not
  allow redistribution: the boot loader, corecrypto, XPC, the APFS reader and the build
  tool among them.

GRAPHYX contains no macOS binaries and no Apple internal-use code.

## Where it stands

XNU boots on x86_64 under QEMU and starts a small static program as its first process.
No dynamically linked program runs yet, and there is no shell or desktop.
[STATUS.md](STATUS.md) has the details.

## Finding your way

| Document | What it covers |
|---|---|
| [BUILDING.md](BUILDING.md) | Setting up a host and building |
| [DESIGN.md](DESIGN.md) | Architecture, source layout and wave plan |
| [DECISIONS.md](DECISIONS.md) | Why things are the way they are |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Rules for changes, including where code may come from |
| [BootArgs.md](BootArgs.md) | The loader hand-off and kernel boot arguments |

## Licence

Code written for GRAPHYX is under the BSD 2-Clause licence in [LICENSE](../LICENSE).
Third-party code keeps its own licence and copyright notices; `VENDORS` and the
`PROVENANCE` file of each component say what came from where.

macOS and Apple are trademarks of Apple Inc. GRAPHYX is not affiliated with or
endorsed by Apple.
