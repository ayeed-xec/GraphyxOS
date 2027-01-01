<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Building

`Tools/forge` is the build tool. It reads the manifests under `Manifests/`, builds the
pinned toolchain, and drives Ninja for each component.

## What you need

- Linux on x86_64; the CI image (`Tools/ci/Containerfile`) is the reference host
- Rust, at the version `rust-toolchain.toml` names
- clang, lld, CMake and Ninja, to build the first-stage LLVM
- For boot tests: QEMU, OVMF, mtools and dosfstools (for arm64, QEMU 8.2.7 or later:
  Ubuntu 24.04 has 8.2.2, which computes wrongly, see ADR-199)

## Steps

Build the tool and put it on `PATH`:

```sh
cargo build --release --locked --manifest-path Tools/forge/Cargo.toml --target-dir .scratch/forge/1
export PATH="$PWD/.scratch/forge/1/release:$PATH"
```

Build the pinned LLVM and build tools. LLVM takes hours the first time and is cached in
`build/toolchain/` after that:

```sh
forge bootstrap
```

Build a component, or everything for a target:

```sh
forge build -t x86_64-graphyx libdispatch
forge build -t x86_64-graphyx
```

Set `BUILD_DIR` to put the output somewhere other than `build/`.

## Optimisation

A component is compiled for size (`-Os`) unless its manifest says `optimize = "speed"`
(`-O2`) or `"fastest"` (`-O3`); a `[[file_flags]]` entry may say it for single files
(ADR-760, `Docs/design/BUILD-SETTINGS.md`). forge refuses a `-O` flag in a manifest.
`forge flags -t <target> <component>` prints how a component's files are compiled.

## The gates

`Tools/ci/gates.sh <stage-1 LLVM directory> <commit-range>` runs every CI gate but the boot tests,
inside the CI image. A third argument runs one part of them, as the parallel jobs of CI do:
`checks`, `tree`, `kernel-x86_64`, `kernel-arm64` or `tests:I/N` (shard I of N of `forge test`).
The boot tests are listed in `Tests/boot/ci-groups.txt`; `Tools/ci/boot-group.sh <group>` runs one
group. A QEMU that runs from its build tree needs `QEMU_DATA_DIR` set to the folder of its ROMs.

## The kernel (xnu)

xnu is built by its own Makefiles (ADR-60, ADR-69). On top of the stage-1 LLVM
and build tools (`forge bootstrap`), the host needs two programs, used for this and
nothing else, never vendored or shipped:

* GNU make (Ubuntu/Debian `make`; macOS ships GNU Make 3.81 with Xcode)
* a csh at `/bin/csh` (tcsh, BSD-3-Clause)

`sed` and `awk` come from the build tools (`libexec/bsdutils`, FreeBSD sed and the
one true awk), not from the host. Then:

* Run: `FORGE=<forge> PATH=$(Tools/toolchain/buildtools.sh --print-bin):$PATH Kernel/make.sh x86_64 .scratch/xnu-make/<run>`
