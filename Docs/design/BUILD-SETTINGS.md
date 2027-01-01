<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Build settings: optimisation by component

What level each component is compiled at, who decides it, and how the speed gate
of the crypto library is kept on the settings that ship. Decisions: ADR-760 to
ADR-764. Every number names its machine, compiler and command; run directories
are under `.scratch/` and are not committed.

## The fault

`Tools/forge/src/flags.rs` starts every compile for a Darwin target with
`-ffreestanding -fno-builtin -Os` (ADR-273). The speed gate of the crypto
library (`Tests/host/libcc_kext_bench/run.sh`, `.github/workflows/corecrypto.yml`)
builds the same sources hosted, with `-O2`. Two settings differ, and the gate
measures neither of the ones that ship:

| Bench built with | Is |
|---|---|
| `-O2` | what the gate measures |
| `-ffreestanding -fno-builtin -Os -fblocks` | what forge ships |
| `-ffreestanding -fno-builtin -O2 -fblocks` | the shipped flags with the level of the gate |

First measurement, 2027-01-01. Machine: 4-core Intel Xeon at 2.3 GHz in the
cloud. Compiler: Ubuntu clang 18.1.3. The library units are compiled for Linux
with the flags of the row, the harness always with `-O2`; each program runs 5
times in turns on one pinned core, the median of a row counts. This is an ELF
build with forge's flags, a stand-in for the Mach-O objects; the stage-1
compiler (clang 21.1.6) and the Mach-O objects are measured in "Measurements"
below.

| Row | Gate `-O2` | Shipped `-Os` | Shipped flags, `-O2` |
|---|---:|---:|---:|
| AES-256-GCM encrypt | 12981 MiB/s | 36% | 103% |
| P-256 sign | 34089 /s | 60% | 100% |
| P-256 verify | 10761 /s | 52% | 100% |
| P-384 sign | 10507 /s | 70% | 99% |
| P-384 verify | 3496 /s | 64% | 100% |
| RSA-2048 sign | 1708 /s | 82% | 102% |
| RSA-3072 sign | 548 /s | 91% | 113% |
| P-224 sign | 3751 /s | 96% | 112% |
| P-192 sign | 5540 /s | 102% | 119% |
| SHA-256 | 1794 MiB/s | 97% | 102% |

- The shipped library is far slower than the gate says in the rows that are
  plain C.
- The level is not the only difference. `-ffreestanding -fno-builtin` alone
  moves P-192, P-224 and RSA-3072 signing by 12 to 19%, upwards. A gate that
  copies only the level would still measure another library.

## Design

### The level is a setting of the component (ADR-760)

Xcode has one build setting for it, `GCC_OPTIMIZATION_LEVEL`, with a value for
each target; a file that needs another level gets it in its own compiler flags.
The manifest has the same:

```toml
optimize = "speed"

[[file_flags]]
files    = ["src/table.c"]
optimize = "size"
```

| `optimize` | Flag | For |
|---|---|---|
| `size` (default) | `-Os` | everything that is not proved hot; what Xcode's release configuration has |
| `speed` | `-O2` | code whose time is spent in its own loops; what xnu is built with |
| `fastest` | `-O3` | single files where a measurement shows `-O2` leaves speed behind |

- `Tools/forge/optimize-levels` is the table, one line a level. forge includes
  it, as it does `deployment-version`.
- The flag is no longer part of what every compile starts with. Each compile
  edge names it once (`$optimize`), after the flags of the target and before
  the component's own.
- A `-O` flag in `cflags`, in `file_flags` or in a variant is refused
  (`E-SCHEMA`). There is one way to say it, so a reader of a manifest sees the
  level without knowing which of two flags wins. The 44 manifests that repeat
  `-Os` lose it.
- `optimize` is for Darwin targets. The UEFI loader, the test kernels and host
  tools keep what they have: no level from forge.

### The crypto library is built for speed (ADR-761)

- xnu compiles the kernel with `-O2` (`Kernel/xnu/makedefs/MakeInc.def`,
  `CFLAGS_RELEASEX86_64`, `CFLAGS_RELEASEARM64`). `libcc_kext` is linked into
  that kernel and was the only part of it built for size.
- `libcc_kext` and `libcorecrypto` get `optimize = "speed"`.
- On x86_64 both get `-falign-functions=64`, which the bench already has
  (`LIBCC_KEXT-PROGRESS.md`, "Placement"): the same code ran up to 7% apart
  with the link order alone. What holds for the bench holds for the library in
  the system, and the gate may not have a flag the product lacks.
- `libcorecrypto_static`, the archive inside dyld, stays at `size` until a
  measurement of dyld says otherwise.

### The gate builds with the flags that ship (ADR-762)

- `forge flags -t <target> <component>` prints the code-generation flags of a
  component: what forge passes to clang, without the words that name the target,
  the sysroot, header directories and macros, which belong to the platform the
  code is built for and not to how it is compiled. A file with flags of its own
  has its own line.
- `Tests/host/libcc_kext_bench/shipped-flags.txt` is the recorded copy for
  `libcorecrypto` and `libcc_kext` on x86_64 and arm64. `run.sh` compiles the
  library with the line of the host's architecture and nothing else that
  changes code. The jobs of `corecrypto.yml` use distribution compilers on
  machines without forge, which is why there is a copy.
- `Tests/toolchain/shipped-flags` asks forge again and fails on any difference
  from the copy, and fails when `run.sh`, asked what it compiles with, names a
  flag that is not in it. A changed manifest or flag table that is not followed
  by the bench cannot pass.
- Two lanes. `user`: the flags of `libcorecrypto`, vector code on, compared
  with OpenSSL and held to the floors. `kernel`: the flags of `libcc_kext`
  (`-mno-red-zone -mno-implicit-float`) with `CC_NO_ACCEL=1`, so the scalar code
  the kernel runs (ADR-680) is what is timed; it is compared with the last
  accepted commit and has no floors yet.
- Still different, and said so: the compiler (the distribution's, not stage 1),
  the container (ELF, not Mach-O) and the macros of the platform.

### Which other components change (ADR-763)

Not by reputation. A component changes level only with: its size and its speed
at both levels, for x86_64 and arm64, from a benchmark of what it is for. The
candidates and the results are in "Measurements"; a candidate without a
benchmark stays as it is and is listed as not measured.

What Apple's published projects say, as a prior and not as a measurement:

| Project | Setting | Where |
|---|---|---|
| xnu | `-O2` | `makedefs/MakeInc.def` |
| libplatform, Libc, libpthread, dyld | `GCC_OPTIMIZATION_LEVEL = s` | their `.xcconfig` |
| ld (in dyld's tree) | level 2, LTO | `configs/ld.xcconfig` |
| libmalloc, objc4, dyld's framework | `-Os` and `LLVM_LTO = YES` | `.xcconfig`, `objc.xcodeproj` |

The hot paths of libplatform (`memcpy`, `memset`) and of libobjc
(`objc_msgSend`) are assembly, which no level changes.

### LTO, dead-stripping, order file (ADR-764)

One measured example each, then a decision. Only what is clearly right is built
now.

## Measurements

Filled in as they are made.
