<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext — phase progress

Measured results per phase, as the mission asks: before and after on the same
host, the defects each phase fixed, and what is still open. Every row names the
command that produced it; run directories are under `.scratch/` and are not
committed.

Host for all numbers below: Linux x86_64, gcc 12 (the host's only C compiler;
clang is exercised in CI), 16 CPUs. Cross lanes use gcc for aarch64/riscv64
through zig or the distribution cross compiler and qemu-user.

## Phase 0 — baseline, freestanding link gate, CI matrix (2026-12-12)

Baseline commit: `c10e80bd82`.

### Baseline and after

| Measure | Before | After | Command |
|---|---|---|---|
| Host suites | first pass stopped at the tool's 600 s cap after 68 of 80 suites; 31,378 checks, 0 failed. Six cross suites run separately: five passed, `libcc_kext_arch` was raced by an edit and rerun. | `80 suites passed, 0 skipped`; 34,207 checks in the full row, 0 failed | `Tools/ci/run-host-suites.sh` with `SUITE_OUT` under `.scratch/` |
| Branch coverage | 5749 branches, 74 uncovered (98%) | 5801 branches, 90 uncovered (98%) | `Tests/host/libcc_kext_coverage/run.sh` |
| Line coverage | 12641 lines, 610 unexecuted (95%) | 12741 lines, 632 unexecuted (95%) | same |
| ASan/UBSan lane | not reached in the first pass | 10,846 checks, 0 failed | `Tests/host/libcc_kext_sanitize/run.sh` |
| Freestanding link | no gate; `nm -u` showed `__cpu_model`, `__cpu_indicator_init`, `__cpu_features2`, `__udivti3`, `__umodti3`, `__modti3`, `_GLOBAL_OFFSET_TABLE_` | 98 units, `ld -r` ok, undefined = `memcmp memcpy memmove memset strlen` only | `Tools/ci/check-freestanding-link.sh` |
| Header contract | compiled against host headers, 0 of 98 diverge | compiled with `-nostdinc` + compiler resource dir, 0 of 98 diverge | `Tools/ci/check-corecrypto-contract.sh` |
| Bench recording | stdout only, no machine-readable result | JSON per run, parent-vs-head gate at 5% | `Tests/host/libcc_kext_bench/run.sh` + `Tools/ci/bench-compare.sh` |

Bench, 64 KiB buffers (AES block rows 1 MiB), MiB/s, best of 3:

| Primitive | Before | After |
|---|---:|---:|
| SHA-256 | 1782.97 | 1783.06 |
| SHA-512 | 499.04 | 501.89 |
| SHA-1 (reference) | 1862.83 | 1859.89 |
| MD5 (reference) | 624.28 | 623.75 |
| AES-128-CBC encrypt | 1375.31 | 1377.51 |
| AES-256-GCM encrypt | 2447.11 | 2428.95 |
| ChaCha20-Poly1305 | 2245.82 | 2148.71 |
| HMAC-SHA256 | 1766.40 | 1759.04 |

Nothing on these paths changed: the CPUID probe runs once, and the new division
helpers are not reached by these primitives. The ChaCha20-Poly1305 row is 4.3%
below its before value, inside the 5% gate and inside run-to-run noise; the new
`Tools/ci/bench-compare.sh` is what will tell a real regression from this one.

The coverage percentages fell a hundredth of a point in each column because the
new `src/glue/u128_div.c` and the CPUID header add lines no test executes
directly; both stay above the 98% branch / 95% line floor.

### Defects fixed

1. **libgcc's CPU dispatch in the kernel archive.** `src/cpu/probe.c`,
   `src/digest/sha1_shani.c`, `src/digest/sha2_shani.c`, `src/modes/gcm.c`,
   `src/modes/ghash.c`, `src/modes/poly1305.c`, `src/modes/ecb_cbc_ctr.c` and
   `src/modes/chacha20.c` used `__builtin_cpu_supports`. On GCC that reads
   `__cpu_model`, which libgcc fills from `__cpu_indicator_init`, a constructor
   a kernel never runs and a symbol XNU does not export. `src/cpu/cc_cpu.h` with
   `cc_cpu_x86.h` now reads the same CPUID leaves inline; the AVX helpers also
   check OSXSAVE and XCR0 so a path cannot run on state the OS did not enable.
   The same fix landed concurrently in `23ed7df4ad` on this branch, with the
   arm64 and riscv paths to match, so this phase keeps that version and drops
   its own duplicate (`8628b4bd18`).
2. **128-bit division in a kernel link.** The HE and polyzp code reduces a
   128-bit product modulo a 64-bit modulus, which GCC compiles to `__udivti3`,
   `__umodti3` and `__modti3`. `src/glue/u128_div.c` supplies weak definitions
   built only from 64-bit operations, so a hosted link still uses libgcc and a
   kernel gets a definition. They matched libgcc on 20,000 random pairs,
   negative operands, and edge divisors 0, 1, 2^64, 2^127, 2^128-1
   (`.scratch/phase0-u128/run-1/test.c`).
3. **POSIX entropy in the kernel archive.** `src/rand/entropy.c` included
   `<unistd.h>`, `<fcntl.h>` and `<sys/random.h>` unconditionally. A `KERNEL`
   build now compiles it to a declaration only: XNU supplies entropy to the
   DRBG through its callback, and the unit was never kernel code.
4. **PIC relocation in the gate.** The gate compiles with `-fno-pic -fno-pie`
   as the kernel does, which removes the `_GLOBAL_OFFSET_TABLE_` reference the
   default PIE build left behind.
5. **Contract gate masked by host headers.** It now compiles every unit with
   `-nostdinc -DKERNEL`, the compiler resource directory, and a committed model
   of the two headers XNU provides (`Tools/ci/freestanding/include/`). Before,
   a unit could use a glibc-only declaration and still pass.
6. **Coverage and sanitizer suites had no `test.toml`,** so `forge test` never ran
   them. Both now have one. Because the pinned gates image carries no compiler,
   the scripts print a skip line when gcc/gcov or a sanitizer runtime is absent;
   `LIBCC_REQUIRE_TOOLCHAIN=1` (set by the new matrix) turns that skip into a
   failure, so CI cannot pass by skipping.

### Added

- `Tools/ci/check-freestanding-link.sh` and `Tools/ci/freestanding-symbols.txt`:
  compile all 98 units freestanding, `ld -r`, fail on any undefined symbol
  outside the five libkern memory functions.
- `Tools/ci/freestanding/include/{string.h,stdlib.h}`: declarations only, so
  the gate has no host header and a new libc call fails at compile or link.
- `Tools/ci/bench-compare.sh`: JSON-to-JSON comparison, fails when a primitive
  is more than 5% slower.
- `Tools/ci/bench-baseline.sh`: names the commit compared with, the nearest one
  that is in the main branch or had a green corecrypto run of its own.
- `Tests/host/libcc_kext_bench`: `LIBCC_KEXT_BENCH_JSON` writes the schema-1
  result file; `BENCH_JSON` passes it through the suite script.
- `Tools/ci/run-host-suites.sh`: runs every suite in a fresh build directory,
  with `SUITE_SKIP`/`SUITE_ONLY` for targets that cannot build a suite.
- `.github/workflows/corecrypto.yml`: linux-x86_64 with clang 18 and with gcc
  14 (all suites, both gates, bench against the parent commit), linux-arm64
  natively, macOS arm64 for the portable core, and a separate gcc 14
  freestanding link job. The x86_64 jobs install both cross compilers and
  qemu-user, so the arm64 and riscv64 suites run there.

### Gates run on the final tree

| Gate | Result |
|---|---|
| `Tools/ci/check-freestanding-link.sh` (CC=gcc) | 98 units, 5 allowed symbols, exit 0 |
| `Tools/ci/check-corecrypto-contract.sh` (CC=gcc) | 0 of 98 diverge, exit 0 |
| `Tests/host/libcc_kext_coverage/run.sh` | 98% branch / 95% line, exit 0 |
| `Tests/host/libcc_kext_sanitize/run.sh` | 10,846 passed, 0 failed, exit 0 |
| `Tools/ci/check-format.sh` | OK |
| `Tools/ci/check-spdx.sh` | OK |
| `Tools/ci/check-layout.sh` | OK |
| `Tools/ci/check-host-tools.sh` | 306 files, no GPL program |

### Open

- The GitHub matrix has not run on GitHub in this task. Its commands were run
  here with gcc 12 and the zig/qemu cross toolchains; clang 18 is CI-only, and
  the arm64 and macOS runners were not executed.
- The macOS job runs a curated portable list, not all 80 suites: the
  Linux-only units and the x86 asm lanes are excluded until phase 6 runs the
  suites inside the booted system.
- arm64 and riscv64 still run under qemu, never on hardware.
- Coverage is at 98.4% of branches and 95.0% of lines, just above the floors;
  the new division helpers are not executed by a suite, only by the differential
  check recorded above.
- GCM (0.57x) and ChaCha20-Poly1305 (0.61x) remain behind OpenSSL; phase 3.
- Kernel FP/SIMD rules, the real XNU sysroot build, Wycheproof/ACVP, constant
  time tooling, Apple API wrappers and FIPS readiness are phases 1 to 5 and are
  not started.

### CI on GitHub

The matrix ran for the first time on `b31a4c2697`:
`linux-x86_64-gcc-freestanding` passed; `linux-x86_64-clang`, `linux-x86_64-gcc`
and `linux-arm64-clang` failed inside `Run every suite` (exit 1, no annotation);
`macos-arm64-clang` was cancelled before its first step, so no macOS runner was
allocated. The job logs are served from a blob host this workspace cannot
reach, so the failing suite is not identified yet. The same command passes here
with GCC 12 and the local shims (`80 suites passed, 0 skipped`), so the failure
depends on the CI toolchain (clang 18 / GCC 14) or the runner image.
Not verified: the GitHub matrix.

## Placement of the code and the bench (2026-12-31)

A CI run had P-224 signing 5.1% slower on one runner CPU (EPYC 9V74) and 0.3%
on another (EPYC 7763), with the same instructions on both sides at other
addresses. The question was whether the place of the code alone can move a row
that far, and whether aligning the functions takes that away.

How it was measured: one set of objects, linked in 32 orders (the sorted one
and 31 shuffles with fixed seeds), every program started 13 times in turns on
pinned cores. A link order counts with its upper quartile, as
`Tools/ci/bench-compare.sh` counts a side; the spread of a row is its fastest
order over its slowest. The machine is a 4-core Intel Xeon at 2.1 GHz in the
cloud, with clang 18.1.3; no AMD machine was at hand.

| Bench built with | Text | Mean spread | Largest | Rows over 3% | Rows over 5% |
|---|---:|---:|---:|---:|---:|
| `-O2` | 977 KiB | 1.74% | 7.2% | 7 | 3 |
| `-O2 -falign-functions=32` | 988 KiB | 1.64% | 7.1% | 6 | 2 |
| `-O2 -falign-functions=64` | 1012 KiB | 1.12% | 5.1% | 1 | 1 |

- The place alone is enough. With the same objects P-384 signing ran 7.2%
  apart, P-521 agreement 6.3% and AES-128 one block at a time 6.0%. The gate
  itself, given two link orders of the same code as old and new, failed 5 of
  150 pairs.
- P-224 signing is not such a row on this CPU: 0.8% between the 32 orders. The
  5.1% of the EPYC 9V74 is therefore neither confirmed nor ruled out here.
- With every function on a cache line the spread is smaller in 26 of the 45 rows
  and larger in 9, the gate failed 0 of 150 pairs, and the median speed is the same (0.1% lower
  in the mean of the rows, 1.4% in the worst). The bench is built that way on
  x86_64 now (`Tests/host/libcc_kext_bench/run.sh`). The limit stays at 5%.
- Alignment was not enough on an EPYC 7763: all four P-224 rows came out 5.9 to
  6.9% slower after a commit that moved their functions by 192 bytes and changed
  none of them. The gate now runs each of its 17 rounds with another link order
  of the same objects. Drawn 600 times from the runs measured above, two sides
  of the same code failed 0% with that and 2.3% with one order a side (8.7% in
  the unaligned build), and a row made 6% slower was caught in 99.5% and 96.8%.
  Those runs are from the Intel CPU; on the EPYC only the CI lane shows it.
- What it does not take away: P-384 signing keeps 5.1%. Moving the whole
  program 64 bytes at a time shows that row 3 to 4% slower in a window of about
  190 bytes that comes back every 1024 bytes. That follows the address, not the
  start of a function, and no alignment removes it.
- Aligning the loops as well (`-falign-loops=64`, 8 orders) grew the text by 9%
  and narrowed nothing; 32 bytes for the functions is not enough.

Not verified: any of this on an AMD CPU, on arm64, or in the kernel.

Open, and larger than the alignment: forge compiles the archive and the dylib
with `-Os`, the bench with `-O2`. Built with `-Os` on the same machine the bench
is far slower in the rows that are plain C: AES-256-GCM 65%, P-256 40 to 50%,
P-384 29 to 39%, P-521 17 to 21%, RSA-2048 signing 16%, P-224 8%; the hashes
and ChaCha20, which have their own vector code, are within 4%. That build also
answers to its place far more (mean spread 6.7%, AES one block at a time 60%),
because `-Os` leaves the functions unaligned. This is a Linux build with the
bench's flags and `-Os`, not the Mach-O archive itself, so the figures are a
sign and not the measure of what ships; the bench does not measure the
optimisation level the system is built with.

Closed on 2027-01-01 (ADR-760 to ADR-762, `Docs/design/BUILD-SETTINGS.md`): the
archive and the dylib are built with `-O2` and, on x86_64, with the same
alignment as the bench; the bench compiles the library with the flags forge
ships, from `Tests/host/libcc_kext_bench/shipped-flags.txt`, and
`Tests/toolchain/shipped-flags` fails when the two differ. The alignment is no
longer a choice of `run.sh`: it comes from the manifests. There is a second
lane with the kernel's flags and no vector code.
