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
- A lane is built with its flags or not at all. The suites ask the compiler
  whether it takes them, by compiling nothing with them; its name proves
  nothing, since gcc run under the name clang answers with that name. gcc has
  no `-mno-implicit-float`, so under gcc the kernel lane is left out and the
  suite says so. Other flags in its place would time another library.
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

All on 2027-01-01. Machine: 4-core Intel Xeon at 2.3 GHz in the cloud (no AMD
and no Apple machine was at hand). Compiler: the stage-1 clang 21.1.6
(`forge bootstrap llvm`), which is the one the system is built with. Speed is
measured on ELF builds for Linux with the flags `forge flags` prints; sizes are
of the Mach-O archives forge builds. arm64 has no machine here: it is built for
aarch64-linux and run by `qemu-aarch64`, which counts instructions, not time.

### The crypto library, before and after

Command, for each lane and each record of flags:

```
BENCH_LANE=<user|kernel> BENCH_SHIPPED_FLAGS=<record> BUILD_DIR=<new dir> \
    bash Tests/host/libcc_kext_bench/run.sh
```

then each program 5 times in turns on one pinned core; the median of a row
counts. "Before" is the record with `-Os`, "after" is
`Tests/host/libcc_kext_bench/shipped-flags.txt`.

| Row | User lane before | after | | Kernel lane before | after | |
|---|---:|---:|---:|---:|---:|---:|
| AES-256-GCM encrypt, MiB/s | 4988 | 13313 | 2.67x | 6.1 | 9.9 | 1.62x |
| AES-128-CBC encrypt, MiB/s | 1869 | 1871 | 1.00x | 8.4 | 14.3 | 1.70x |
| AES-128-ECB blockwise, MiB/s | 2284 | 2760 | 1.21x | 8.4 | 14.5 | 1.73x |
| ChaCha20, MiB/s | 6256 | 6190 | 0.99x | 482 | 561 | 1.16x |
| SHA-256, MiB/s | 1833 | 1882 | 1.03x | 332 | 334 | 1.01x |
| P-256 sign, /s | 21270 | 36132 | 1.70x | 16087 | 25689 | 1.60x |
| P-256 verify, /s | 5697 | 11739 | 2.06x | 6014 | 11670 | 1.94x |
| P-384 sign, /s | 7818 | 10956 | 1.40x | 6956 | 9342 | 1.34x |
| P-521 sign, /s | 6035 | 7084 | 1.17x | 5362 | 6403 | 1.19x |
| P-224 sign, /s | 3580 | 4416 | 1.23x | 3721 | 4033 | 1.08x |
| RSA-2048 sign, /s | 1374 | 1798 | 1.31x | 1080 | 1308 | 1.21x |
| RSA-4096 sign, /s | 247 | 291 | 1.18x | 152 | 177 | 1.16x |

- Of the 45 rows of each lane none is slower than 98% of before (user:
  ChaCha20 98.9%; kernel: SHA-1 98.2%), which is inside the noise of 5 runs.
- The alignment alone (`-O2` with and without `-falign-functions=64`, same
  runs) moves single rows between -6% and +9% and the median of the rows not at
  all. It is there for a steady result, not for speed.
- The kernel's AES is the table code at 10 to 14 MiB/s, because the kernel
  library may not use vector registers (ADR-680). That is slow and
  is not a matter of the level; it is an open item of ADR-680.
- With clang 18.1.3 (Ubuntu) the same comparison gave the same picture:
  AES-256-GCM 2.78x, P-256 1.67 to 2.02x, RSA signing 1.10 to 1.27x.

Size, `__text` of `libcc_kext.a` as forge builds it
(`forge build -t <target> libcc_kext`, `llvm-objdump -h`):

| Target | `-Os` | `-O2` | `-O2`, functions on 64 bytes |
|---|---:|---:|---:|
| x86_64 | 346062 | 599376 (+73%) | 627040 (+81%) |
| arm64 | 341316 | 481272 (+41%) | not used |

The archive is 250 to 280 KiB larger. The kernel links what it calls, and
`libcorecrypto.dylib` is built from the same objects.

Not verified: the size of the linked `libcorecrypto.dylib` and of the kernel
(Apple's linker is not built on this machine), and any speed on arm64 hardware.

### Behaviour

- `Tests/toolchain/libcc-kext-vectors/run.sh` on the new archive:
  `6 checks passed, 0 failed`. No unit uses a vector register that did not ask
  for it (ADR-680).
- `Tests/host/libcc_kext_ct/run.sh`, three runs each, both lanes: 56 passed,
  0 failed. The suite is now compiled with the shipped flags too. With `-Os`
  four tests with a secret scalar showed a timing signal in every run, in both
  lanes (`ecdh_p256`, `ecdh_p384`, `ec_der_import`, `rfc6637_unwrap`, |t| 10
  to 23); with the new flags none of them does. The signals that remain
  (`aes*_expand`, `ccpad_cts3_encrypt`, `ccrng_uniform`, `cck_der_decode`) are
  there with both sets of flags. The suite prints a signal and does not fail
  on it; that is a fault of the suite and a task of its own.
- `Tests/toolchain/shipped-flags/run.sh`: failed before the fix (4 of 14
  checks: the bench had `-O2`, forge `-ffreestanding -fno-builtin -Os`), now
  `18 checks passed, 0 failed`.

### The other candidates (ADR-763)

Command: `FORGE=<forge> CLANG=clang RUNS=5 bash Tests/host/optimize_levels/run.sh`.
It compiles the sources of a component with forge's flags at each level and
runs a bench of what the component is for. Lower is better; the figure is
`speed` as a share of `size`. Size here is text and read-only data of the ELF
objects.

| Component | Bench | x86_64 time | arm64 instructions | Size x86_64 | Size arm64 | Decision |
|---|---|---:|---:|---:|---:|---|
| APFS core (`libapfs`, `libapfs_static`) | random 4 KiB reads | 44% | 31% (whole run) | +36% | +22% | **speed** |
| | second read, compressed file | 20% | 43% (whole run) | | | |
| | first read | 77 to 82% | | | | |
| zlib | inflate | 83% | 107% | +26% | +21% | size |
| | deflate | 95% | 103% | | | |
| libplatform strings | `strlen`, `strcpy`, `strlcpy`, 4096 bytes | 79 to 86% | 88 to 92% | +12% | +9% | size |
| | the seven byte-loop routines | 100 to 105% | 89 to 102% | | | |
| Compositor (`WindowServer` region code) | five scenes | 96 to 171% | not run | +29% | +23% | none to set |
| objc4, CoreFoundation, libmalloc, libdispatch | | not measured | not measured | | | size |

- APFS core: the Mach-O archive grows from 125912 to 193588 bytes of `__text`
  on x86_64 and from 120496 to 164920 on arm64 (66 and 43 KiB). `apfs.kext`
  was already built with `-O2` (`Kernel/kext.sh`); now `fsck_apfs` and the
  tools read with the same code.
- zlib: faster on x86_64, more instructions on arm64, a fifth more code.
  Not enough for a change on both targets.
- libplatform: the gain is in three routines and only on long strings
  (`strlen` of 16 bytes was 4% slower at `-O2`, measured with clang 18.1.3). These are C loops where
  Apple has vector code. The answer is to write those routines, not to raise
  the level.
- Compositor: the code is built for the host only so far, where forge sets
  no level.
- objc4, CoreFoundation, libmalloc, libdispatch: their benches run in the
  booted system (`Tests/boot/bench-objc.sh`, `Tests/boot/bench-collections.sh`),
  which this machine cannot build. Not measured, so not changed. Apple's
  settings for libmalloc and objc4 are `-Os` with LTO.

A limit of these numbers: forge compiles every Mach-O component with
`-ffreestanding -fno-builtin`, user space too, so the compiler may not inline
or fold a C library call. The candidates were measured with those flags,
because that is what ships. If user space is built hosted later, zlib and the
libplatform strings are to be measured again; the level of a component does
not answer that question.

### What changed in the build plan

`forge build --ninja-only` for the whole tree, with forge before this work and
after it, every compile edge compared by its flags and its level.

| Target | Compile edges | Identical | Different |
|---|---:|---:|---:|
| x86_64 | 4055 | 3759 | 296 |
| arm64 | 3948 | 3652 | 296 |

The 296 are `libcc_kext` (125), `libcorecrypto` (125), `libapfs` (23) and
`libapfs_static` (23): `-Os` became `-O2`, and on x86_64 the two crypto
components also have `-falign-functions=64`. No other edge differs.

### LTO, dead-stripping, order file (ADR-764)

One example each, on the crypto bench program (library and harness, ELF,
linked by lld).

| What | Compiler | Text | Speed |
|---|---|---:|---|
| as shipped | clang 21.1.6 | 646 KiB | base |
| `-flto` | clang 21.1.6 | 287 KiB | mean -0.2% over 45 rows; P-192 verify -9%, P-521 verify +15% |
| `-ffunction-sections`, `--gc-sections` | clang 21.1.6 | 246 KiB | same objects |
| order file from a trace of the P-256 rows | clang 18.1.3 | same | pages touched: 78 to 56 of 4 KiB, 36 to 17 of 16 KiB |

- LTO: no speed in it for this code, whose hot loops are already in one
  file each. Nearly all of the smaller size is unused code going away, which
  dead-stripping does without it.
- Dead-stripping: the program keeps 38% of its text. For a dylib the
  exports keep everything alive, so the gain is in programs that link an
  archive: the kernel, dyld, `fsck_apfs`. Apple sets it project by project
  (libmalloc has `DEAD_CODE_STRIPPING = NO`), and two manifests pass
  `-dead_strip` already.
- Order file: fewer pages touched at start. It needs a trace of the real
  system starting, which only a booted system gives. forge has `order_files`
  already; libdispatch uses Apple's.
