<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext performance baseline

This is the local measurement for quality-bar item 7 in
[LIBCC_KEXT.md](LIBCC_KEXT.md): "performance: within 2x of Apple's published
numbers for SHA-256 and AES-GCM on arm64 (measured, not assumed)".

It is a **baseline, not a pass**. Item 7 remains open: the comparison Apple's
numbers require is an arm64 run of this same harness, and no x86_64 host can
supply it.

## Running it

From the repository root:

```sh
BUILD_DIR=.scratch/libcc_kext_bench/run1 bash Tests/host/libcc_kext_bench/run.sh
```

`BUILD_DIR` is optional; without it the script builds in a fresh
`mktemp` directory. The script compiles every unit under
`Kernel/libcc_kext/src` plus `Tests/host/libcc_kext_bench/bench.c` with:

```sh
clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
    -IKernel/libcc_kext/include -O2
```

## Environment for the recorded run

- CPU: Intel(R) Xeon(R) Processor @ 2.90GHz (4 vCPU), x86_64, in a Linux VM
- Kernel: Linux 6.18.56, Ubuntu 26.04.1 LTS
- Compiler: Ubuntu clang 21.1.8
- CPU features present but not used by the library: `aes`, `pclmulqdq`,
  `sha_ni`, `avx2`, `avx512f`
- TSC: 2.900 GHz, calibrated against `CLOCK_MONOTONIC` by the harness

## Method

Each row is 64 KiB of data through the public entry point. The harness runs
one warm-up, then three timed repetitions, and reports the **fastest** of the
three (the VM's timer is noisy; a median would be steadier but the fastest run
is the closest estimate of the code's own cost). MiB/s comes from the wall
clock. cycles/byte comes from the TSC delta of the winning repetition, using a
TSC rate measured as the median of five 50 ms `CLOCK_MONOTONIC` samples.

`AES-CBC`, `AES-GCM` and `ChaCha20-Poly1305` include key setup and IV/nonce
setup in every repetition, then process the whole 64 KiB in one `update`;
that matches the one-shot shape the kernel uses and adds only a negligible
fixed cost per 64 KiB.

Before timing, every primitive is checked against one published vector:

| Primitive | Vector |
| --- | --- |
| SHA-256, SHA-512, SHA-1 | FIPS 180-4 `"abc"` |
| MD5 | RFC 1321 `"abc"` |
| AES-128-CBC | NIST SP 800-38A F.2.1, first block |
| AES-256-GCM | NIST GCM, zero key / zero 96-bit IV, one zero block (ciphertext and tag) |
| ChaCha20-Poly1305 | RFC 8439 §2.8.2 |
| HMAC-SHA256 | RFC 4231 case 2 |

## Recorded result

Run of 2026-12-07, `BUILD_DIR=.scratch/libcc_kext_bench/run3`:

```text
libcc_kext bench: 64 KiB per operation, best of 3 runs after one warm-up
TSC: 2.900 GHz (calibrated against CLOCK_MONOTONIC)

primitive                     MiB/s  cycles/byte
------------------------ ---------- ------------
SHA-256                      230.06       12.023
SHA-512                      356.01        7.770
SHA-1 (reference)            303.58        9.111
MD5 (reference)              362.31        7.635
AES-128-CBC encrypt           81.64       33.877
AES-256-GCM encrypt           29.85       92.658
ChaCha20-Poly1305            234.90       11.775
HMAC-SHA256                  229.06       12.075

libcc_kext_bench: 17 passed, 0 failed
```

The 17 checks are 9 known-answer comparisons (the GCM vector is compared as
ciphertext and as tag) and 8 sanity checks that each row's throughput and
cycles/byte are positive and finite.

Run-to-run variation on this VM: two other runs agreed with the table for
every row except ChaCha20-Poly1305, which reported 183.96 MiB/s (15.035
cycles/byte) in one of them. That outlier is scheduling noise, not a change in
the code; it is why no absolute threshold is asserted.

## What this does not cover

- **arm64.** The numbers above are x86_64. Item 7 is judged "within 2x of
  Apple's published numbers ... on arm64", so this run cannot close it. It
  needs the same harness built and run on an arm64 machine, next to whatever
  platform reference that machine can produce.
- **The platform reference itself.** No agent on this host can supply Apple's
  published SHA-256 and AES-GCM figures or reproduce them on Apple silicon.
  The harness prints cycles/byte precisely so an arm64 operator can line its
  rows up against that reference; that judgement is still to be made.
- **Hardware AES/SHA extensions.** Although the CPU advertises `aes` and
  `sha_ni`, `Kernel/libcc_kext/src` contains no SIMD or hardware-extension
  paths, so these are portable-C numbers. An arm64 run with the library's
  actual code is still the relevant one, but it will not exercise ARMv8
  crypto instructions either.
- **Kernel context.** This runs in userland Linux with a normal process, no
  kext load, no interrupts disabled, no kernel allocator, and no KASLR/kext
  layout effects. It measures the algorithms and mode code, not the cost of
  calling them from XNU.
- **Other primitives and sizes.** Item 7 names SHA-256 and AES-GCM; the other
  rows are context and reference. Only one 64 KiB size is measured.

To reopen or refresh the record, rerun the command above with a fresh
`BUILD_DIR` and replace the table. Do not delete the previous build
directory; use a new run path.

## AES block throughput (2026-12-07, added with the benchmark extension)

The same harness now runs AES-128 and AES-256 ECB over a 1 MiB buffer one
block at a time, and AES-128-CBC over 1 MiB through the ccmode API. Host:
x86_64 VM, clang, TSC 2.900 GHz. These are the **table-based baseline**; the
bitsliced constant-time core that replaces the table will be measured with
the same rows, so the cost of the constant-time change is visible.

| Row | KiB | MiB/s | cycles/byte |
| --- | --- | --- | --- |
| AES-128 ECB blockwise | 1024 | 84.18 | 32.854 |
| AES-256 ECB blockwise | 1024 | 59.77 | 46.269 |
| AES-128 CBC 1 MiB | 1024 | 81.37 | 33.990 |
| AES-128 CBC 64 KiB | 64 | 81.53 | 33.923 |
| AES-256 GCM 64 KiB | 64 | 29.80 | 92.821 |

A bitsliced core is expected to cost roughly 2-4x against these numbers on
x86_64 without AES-NI; that trade is the price of removing the cache-timing
channel and is recorded here so it is a decision, not a surprise.

### After the bitsliced rewrite (2026-12-07)

| Row | KiB | MiB/s | cycles/byte |
| --- | --- | --- | --- |
| AES-128 ECB blockwise | 1024 | 12.96 | 213.3 |
| AES-256 ECB blockwise | 1024 | 9.58 | 288.6 |
| AES-128 CBC 1 MiB | 1024 | 12.87 | 214.9 |
| AES-128 CBC 64 KiB | 64 | 12.88 | 214.7 |
| AES-256 GCM 64 KiB | 64 | 8.19 | 337.5 |

The measured cost of constant time is 6.5x on AES-128 ECB (84.18 to 12.96
MiB/s) and 6.2x on GCM. That is the bitsliced C path alone; an AES-NI/ARMv8
crypto-extension path is the next optimization and would keep the bitsliced
code as the portable constant-time fallback.
