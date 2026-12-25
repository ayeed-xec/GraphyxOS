<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# GRAPHYX system design (4.0 index, archived)

This was the entry page of the 4.0 design set. It is kept because it records what
each chapter covered. For the current design read [DESIGN.md](../../DESIGN.md).

## 4.0 start here

| Document | Read it for |
|---|---|
| [SYSTEM-DESIGN.md](SYSTEM-DESIGN.md) | The 4.0 design of record: rules, architecture, and every subsystem with how it works, how to build it and when it is done |
| [ROADMAP.md](ROADMAP.md) | Waves, parallel lanes and work packages of the 4.0 line |
| [PUREDARWIN-SEEDS.md](PUREDARWIN-SEEDS.md) | What may be taken from PureDarwin, studied, or avoided |
| [LIBCC_KEXT.md](LIBCC_KEXT.md) | The kernel's corecrypto replacement: contract, file structure, per-module spec, the 9.5/10 bar and milestones |
| [../../spec/TEMPLATE.md](../../spec/TEMPLATE.md) | The template for specifying closed behavior |

## 4.0 background chapters

| # | Document | What it covers |
|---|----------|----------------|
| 1 | [01-principles.md](01-principles.md) | Mission, the three pillars, the no-stubs doctrine, licensing, host/arch matrix |
| 2 | [02-architecture.md](02-architecture.md) | The full stack, project structure and dependency rules, runtime process architecture |
| 3 | [03-kernel.md](03-kernel.md) | Vendored XNU, building on Linux, per-architecture ports, driver model, compute and memory |
| 4 | [04-boot.md](04-boot.md) | Our UEFI bootloader: features, per-architecture boot paths, the hand-off contract |
| 5 | [05-build-system.md](05-build-system.md) | The `forge` harness: manifests, hermetic cross-builds, license gate and tooling boundary |
| 6 | [06-filesystem.md](06-filesystem.md) | APFS as the root filesystem and our clean-room implementation plan |
| 7 | [07-graphics.md](07-graphics.md) | WindowServer design, the Metal implementation plan, GPU backends |
| 8 | [08-frameworks.md](08-frameworks.md) | Framework strategy by sourcing tier, coverage inventory, the Xcode/toolchain story |
| 9 | [09-compat.md](09-compat.md) | Native Linux and FreeBSD compatibility for binaries and kernel drivers |
| 10 | [10-mobility.md](10-mobility.md) | The iOS-alternative face: phone stack, SoC bring-up playbook, scope honesty |
| 11 | [11-quality.md](11-quality.md) | Implementation guidelines, tests, performance budgets, review checklist |
| 12 | [12-roadmap.md](12-roadmap.md) | Earlier wave plan, superseded by ROADMAP.md |
| 13 | [13-toolchain-sdk.md](13-toolchain-sdk.md) | Native toolchain bootstrap, the SDK as a build output, the legal boundary |
| 14 | [14-app-runtime.md](14-app-runtime.md) | The application runtime as built: the libSystem seam and the AR-0-AR-6 phases |
| 15 | [15-foundation.md](15-foundation.md) | Lane B: the adopted Foundation, measured demand and supply, the fill list |

Diagrams live in [diagrams/](diagrams/). The earlier project-wide plan is
[DESIGN-4.0.md](DESIGN-4.0.md).
