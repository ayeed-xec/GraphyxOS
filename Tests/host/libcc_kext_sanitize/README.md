<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext_sanitize

Randomized-differential and sanitizer evidence for the from-scratch corecrypto
in `Kernel/libcc_kext` (quality-bar items 2 of `Docs/design/LIBCC_KEXT.md` §9).

## What runs

`run.sh` compiles every `Kernel/libcc_kext/src/**/*.c` together with `fuzz.c`
using **gcc 15.2.0**:

```
gcc -std=gnu11 -O1 -g -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all
```

gcc is used for the instrumented build because this host has no clang
compiler-rt (`libclang_rt.asan`); gcc's AddressSanitizer andUndefinedBehaviorSanitizer runtimes are installed. ASan runs with
`detect_leaks=1` and aborts on error; UBSan halts on the first finding.
After the binary passes, `run.sh` recompiles the library with
`clang -std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion` (`-fsyntax-only`)
so a fix cannot regress the project's warning bar.

The build directory defaults to a fresh `.scratch/libcc_kext_sanitize/run.$$`;
set `BUILD_DIR` to place it elsewhere.

## The driver

`fuzz.c` is deterministic: a fixed-seed xorshift64 (`0x2479a5c3d1e8f06b`)
drives every length, alignment and key-size choice, so any failure reproduces
exactly. It checks invariants, not known answers:

- **digests** (MD5, SHA-1, SHA-256/384/512): one-shot equals streaming with
  random chunk sizes and 1-byte chunks; a prefix digest is unaffected by bytes
  after it; SHA-3 uses its sponge API for all four sizes, plus SHAKE stability.
- **HMAC** (same digests, keys 0..200 bytes) and **AES-CMAC** (keys 16/24/32):
  one-shot equals 1-byte chunked.
- **HKDF / PBKDF2**: one-shot equals extract+expand, repeated calls agree,
  zero-iteration and zero-output misuse fails closed.
- **AES-ECB/CBC/CTR, XTS, CTS3, DES/3DES**: encrypt/decrypt round trips over
  0..640 bytes, 1..64-byte cases, non-multiples of 16, and in-place CTS3.
- **GCM, CCM (tag 4..16), ChaCha20-Poly1305, ChaCha20, AES-KW/KWP**: round
  trips; a flipped ciphertext or tag byte must make the computed tag stop
  matching; KWP tamper and non-multiple KW input fail closed.
- **DER**: random bytes never crash any decoder; every successful OCTET STRING
  and INTEGER decode re-encodes to the exact bytes consumed; sequence/octet
  round trips over lengths 0..32; huge/truncated length encodings rejected.
- **RSA-PKCS#1 v1.5 and Ed25519**: random signatures are rejected and never
  crash; a real Ed25519 signature verifies, and a tampered one does not.
- **alignment lane**: data pointers offset by 1..7 bytes through digest, HMAC,
  ECB, GCM, CCM, ChaCha20-Poly1305, ChaCha20 and KW, so UBSan flags any word
  load through a misaligned cast.

## Scale

About 2,960 randomized cases and **10,846 invariant checks** per run; one run
takes roughly 4.7 seconds. Every run ends with:

```
libcc_kext_sanitize: N passed, 0 failed
```

## Findings

No ASan or UBSan finding was raised by the library; the run is clean. Three
stack-buffer overflows found during bring-up were in the harness itself and
were fixed there before the run was accepted: the SHAKE output buffer was
smaller than the generated output length, the AES key-size picker could return
48 bytes into a 32-byte buffer, and the KWP unwrap scratch buffer omitted the
8-byte internal header. None of these implicated library code, and the library
was not modified.

Not covered here: answer-correctness KATs (owned by the per-family suites),
DRBG/random output quality, and side-channel behaviour.

## Where it runs

This is a developer-host check, not a `forge test` spec. It needs gcc, and the
gate image is gcc-free by policy (stage-1 clang ships no compiler-rt), so
`Tools/ci/check-host-tools.sh` names this script as an exemption. Run it
before merging a change to `Kernel/libcc_kext`.
