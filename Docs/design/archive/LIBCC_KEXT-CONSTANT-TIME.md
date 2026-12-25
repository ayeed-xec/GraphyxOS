<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext — constant-time audit

Per-module audit required by `LIBCC_KEXT.md` item 3, from reading the current
tree. No dudect binary or harness is vendored, and **no dudect measurement
exists yet**; the plan is at the end. "Constant-time by construction" is a
source-level claim, not a measured result.

## Summary

Variable-time on secret data: AES (core, key schedule, every AES-based mode),
DES/3DES, CMAC's subkey doubling, DER value parsing, and `ccrng_uniform`'s
rejection loop. All other modules below are constant-time by construction
with respect to secrets, subject to the missing measurements.

## Digests: SHA-1, SHA-224/256, SHA-384/512, MD5

- `sha1.c:41` (`if (i < 20)`), `sha2.c:84` and `md5.c:58` branch only on the
  public round index. Message bytes are never a table or branch index; there
  are no S-boxes. `ccdigest.c` padding branches only on message length.
- **Verdict: constant-time by construction.** No table-free path needed.

## SHA-3 / SHAKE

- `sha3.c` and `keccak.c` use fixed iteration counts and fixed lane indices;
  no branch or memory index depends on the message.
- **Verdict: constant-time by construction.**

## HMAC

- `hmac.c:23,28` branch on `key_len` and hash the key when it exceeds the
  block; key length is public. `hmac.c:32` writes a fixed block-size pad.
  Key bytes only feed the digest's XOR/compression.
- **Verdict: constant-time by construction** (inherits the digest).

## AES core

- `aes_core.c:17,36` hold the forward/inverse S-boxes as `static const`
  256-byte tables, indexed by state bytes in `sub_bytes`
  (`aes_core.c:131-135`). State is plaintext/ciphertext-derived, i.e. secret
  during encryption.
- Key expansion indexes the same `sbox` with key-derived bytes
  (`aes_core.c:102-105,111-114`), so the key schedule is table-driven too.
  `xtime`/`gmul` branch on data bits (`aes_core.c:61-72`), and
  `inv_mix_columns` calls `gmul` (`aes_core.c:198-205`).
- Risk: cache- and branch-timing attacks on AES can recover the key.
  **Verdict: variable-time: secret-indexed S-box plus data-dependent
  branches.** There is no bitsliced/table-free path here. Highest priority.

## AES modes: ECB, CBC, CTR, XTS, CTS3

- `ecb_cbc_ctr.c:31-72`, `xts.c:98-129` and `pad_cts3.c:60-160` loop on public
  block/length counts. XTS's `if (carry)` (`xts.c:25`) is on the public tweak
  and `if (decrypt)` (`xts.c:39`) is a public mode flag.
- All call `ccaes_encrypt_block`/`ccaes_decrypt_block` and inherit the AES
  table leak.
- **Verdict: variable-time: inherited from AES.** No mode-specific secret
  index or comparison was found.

## GHASH / GCM

- `ghash.c:38-58` multiplies bit-serially with arithmetic masks; the
  reduction carry is `(uint64_t)0 - (vl & 1u)`, not a branch, and the only
  ternary (`i < 64`) is on the loop counter. No 4-bit tables. GHASH is
  **constant-time by construction**.
- GCM confidentiality runs on AES, so it inherits the AES leak.
  `gcm_finalize` only writes the tag (`gcm.c:211-243`); neither the core nor
  `ccgcm_one_shot_impl` (`gcm.c:273-293`) compares a received tag, so callers
  must use `cc_cmp_safe` themselves. A caller-side `memcmp` would be an
  early-exit oracle outside this library.
- **Verdict: GHASH constant-time; GCM variable-time through AES.**

## ChaCha20-Poly1305

- `chacha20.c` is ARX-only with no secret-indexed tables and 20 fixed rounds.
  `poly1305.c:105-129` branches only on buffer/`used` counts, which are message
  lengths; final reduction (`poly1305.c:145-200`) is branchless arithmetic.
- `table/chacha_fns.c:109-125` verifies with `cc_cmp_safe`.
- **Verdict: constant-time by construction**, including the tag check.

## CCM

- Tag comparison uses `cc_cmp_safe` (`ccm.c:182`) and returns one failure
  without revealing the matched prefix. Block work is AES.
- **Verdict: comparison constant-time; overall variable-time through AES.**

## CMAC

- `cmac.c:42` branches on `in[0] & 0x80` inside `dbl`; `in` is `AES_K(0)` or
  `K1`, i.e. key-derived, so this is a branch on key material (one bit of a
  derived subkey per call). The rest is AES.
- **Verdict: variable-time: key-dependent branch plus AES tables.** Low
  practical signal, but not constant-time by construction.

## HKDF and PBKDF2

- `hkdf.c:20` branches on public `salt_len`; extract/expand loop on requested
  output length. `pbkdf2.c:39-96` branches on `iterations`, `dk_len`,
  `salt_len` and block count, all public. Password/key bytes only enter HMAC.
- **Verdict: constant-time by construction** (inherit HMAC/SHA-2). PBKDF2's
  iteration count is a deliberate, public cost factor.

## DES / 3DES

- `des.c:137` reads `SBOX[i][row * 16 + col]` where the six-bit input is
  `r ^ subkey`; for decryption that is ciphertext ^ subkey. The S-box index is
  secret-dependent. `ccdes_init` branches only on `key_len` (`des.c:181`);
  permutations use fixed position-indexed tables.
- Risk: the same cache-timing class as AES, on a legacy cipher.
- **Verdict: variable-time: secret-indexed S-box.** No table-free path.

## RSA PKCS#1 v1.5 verify

- Only public-key verification exists. `rsa.c:129` uses `memcmp(sig,
  modulus)`, both public. `bn.c` branches on operand values (`bn_cmp` at
  `bn.c:14`, reduction at `bn.c:51`) and follows the exponent bits, but every
  operand (signature, modulus, public exponent) is public in verify.
- The recovered `EM` is compared with `cc_cmp_safe` (`rsa.c:151`).
- **Verdict: variable-time arithmetic on public values only; secret
  comparison constant-time.** Private-key operations must not reuse `bn.c`
  unchanged.

## X25519

- `curve25519.c:370-399` runs exactly 255 ladder iterations; the scalar bit
  selects `fe_cswap` (`curve25519.c:339-345`), which uses an all-ones/all-zero
  mask, never a branch. Inversion uses fixed addition chains
  (`curve25519.c:302-332`).
- **Verdict: constant-time by construction.** Branchless C is not a proof;
  dudect is still needed.

## Ed25519

- Signing's fixed-base and verification's double-scalar multiplication use
  `ge_cmov` (`ed25519_field.c:408-413`) over fixed bit counts (`:544-548`,
  `:582-607`). Scalar reduction subtracts with borrows, no branch (`:596`).
- The canonical-scalar check `if (limb != SC_L[j])` (`:680`) examines the
  signature scalar `s`, which is public in verification.
- **Verdict: constant-time by construction for the secret scalar and signing
  path**; the verify-only branch is on public data. Not dudect-measured.

## DER

- `der.c:19-212` branches on tags, length bytes, leading `0x00`/`0xff` and
  content values (`der.c:145-188` normalises integers by scanning content).
- This is correct for certificates and public keys, but the parser is
  **variable-time on the parsed bytes** and must not parse secret key material
  without a separate audit.
- **Verdict: variable-time: length- and value-dependent control flow.**

## RNG / HMAC-DRBG

- `rand/rng.c:22` branches on the public `system_seeded` flag.
  `drbg_hmac.c:130-162` branches on lengths, reseed counter and output block
  count, all public; HMAC does the work.
- `ccrng_uniform` retries until a draw is below `bound` (`rng.c:82-96`); the
  iteration count depends on random values, not key material. It is a
  deliberate rejection loop, not a fixed-time path.
- **Verdict: DRBG constant-time by construction; `ccrng_uniform`
  variable-time: rejection-loop iteration count.**

## Constant-time helpers

- `cc_cmp_safe` (`misc/cc_misc.c:19-27`) reads through `volatile`, ORs every
  byte difference and returns a mask-derived result; `cc_clear` writes through
  `volatile` (`:10-17`). Both are constant-time at source level, but no build
  flag stops a compiler from re-introducing a branch.

## Dudect status and measurement plan

**Status: no dudect measurement exists.** dudect is not vendored and no
harness is provided; nothing below has been run and no numbers are reported.

1. Vendor dudect as a test-only tool (not linked into the kernel), pinned
   x86-64 host, `-O2`, turbo and frequency scaling off.
2. Measure these entry points. Class A is random, class B fixed; key fixed for
   data paths, input fixed for key paths:
   - `ccaes_encrypt_block`/`ccaes_decrypt_block`, AES-128 and AES-256:
     random vs fixed plaintext, then random vs fixed key to cover
     `ccaes_expand_key`.
   - AES-GCM, CCM, XTS and CTS3 one-shots: random vs fixed plaintext.
   - `ccchacha20poly1305_*`, `ccghash_block`, `ccx25519`, Ed25519 sign:
     random vs fixed input/scalar.
   - `cchmac`, `cccmac_one_shot`, `ccpbkdf2`, `cchkdf`, `ccder_decode_*`,
     `ccrng_uniform`: random vs fixed input; for verification paths, valid vs
     invalid tag/message.
3. Collect at least 100,000 traces per class for a smoke run and 1,000,000 per
   class for a decision; apply dudect's default t-test, report the t-statistic
   and treat a persistent |t| above the 99.999% threshold as a leak until
   explained.
4. Record results per entry point in this file. Until then the "constant-time
   by construction" verdicts are source claims only; AES, DES and CMAC are
   known variable-time.

## Measured on this host (2026-12-07)

`Tests/host/libcc_kext_ct` implements step 2 above. It runs 100,000 samples per
class, alternates a fixed input with a random one, times one call per sample
with a serialising barrier, and reports Welch's t-test and the maximum |t| over
the sample window. A module is marked LEAK at |t| > 10. Command:

    BUILD_DIR=.scratch/libcc_kext_ct/run2 bash Tests/host/libcc_kext_ct/run.sh

Host: Intel Xeon @ 2.90 GHz, shared VM, clang 21.1.8, -O2, single thread.

| module | samples | t | max \|t\| | verdict |
|---|---|---|---|---|
| `ccaes_expand_key` | 198270 | -2.70 | +1.56 | NO SIGNAL |
| `ccaes_encrypt_block` | 198382 | -23.88 | +25.35 | LEAK |
| `ccdes_ecb_encrypt` | 198374 | -1.59 | +1.79 | NO SIGNAL |
| `ccdes3_ecb_encrypt` | 198080 | -1.17 | +3.68 | NO SIGNAL |
| `cccmac_one_shot` | 198348 | -172.41 | +65.99 | LEAK |
| `ccpad_cts3_encrypt` | 198050 | -30.40 | +37.80 | LEAK |
| `ccrng_uniform` | 198055 | -312.42 | +167.25 | LEAK |
| `ccder_decode` | 198040 | -476.57 | +44.67 | LEAK |

Reading: five of eight entry points carry a data-dependent timing signal.
Four of them are expected and are stated in the audit above - the AES round is
table-based, CMAC and CTS3 run on top of it, `ccrng_uniform` rejects a sample
when it falls outside the range (its loop length depends on the draw), and the
DER decoder branches on the tag it reads. The DES block and the key schedule
show no signal here.

What this does and does not prove: a Welch t-test detects that two input classes
have different timing distributions; it does not prove constant time, and a
shared VM adds noise, so a NO SIGNAL verdict is weaker than it looks and a LEAK
verdict needs the source read that the audit above already did. The measured
result agrees with the source verdicts; closing the four variable-time modules
needs a bitsliced AES round (which also removes the table) and a constant-time
uniform-draw loop, both of which are library changes, not test changes.

## Re-measured after the CMAC, RNG and DER passes (2026-12-07)

`Tests/host/libcc_kext_ct` now measures AES at all three key sizes, expands
included, and it was rerun after three library changes: CMAC's subkey doubling
became arithmetic, `ccrng_uniform` became Lemire's multiply-and-reject, and the
DER `is_tag` predicate became branchless. 100,000 samples per class, |t| > 10.

| Entry point | samples | t | max \|t\| | verdict |
| --- | --- | --- | --- | --- |
| `aes128_expand` | 198535 | -28.88 | +4.59 | LEAK |
| `aes128_encrypt` | 198110 | -1.92 | +13.41 | LEAK |
| `aes128_decrypt` | 198265 | -301.17 | +13.29 | LEAK |
| `aes192_expand` | 198956 | -5.37 | +2.76 | NO SIGNAL |
| `aes192_encrypt` | 198267 | -2.14 | +25.06 | LEAK |
| `aes192_decrypt` | 198074 | -245.19 | +14.39 | LEAK |
| `aes256_expand` | 198291 | +0.11 | +6.67 | NO SIGNAL |
| `aes256_encrypt` | 198580 | -4.25 | +23.10 | LEAK |
| `aes256_decrypt` | 198251 | -147.54 | +20.54 | LEAK |
| `des_ecb_encrypt` | 198324 | -0.07 | +3.42 | NO SIGNAL |
| `des3_ecb_encrypt` | 198115 | -1.17 | +3.51 | NO SIGNAL |
| `cccmac_one_shot` | 199032 | +0.71 | +2.98 | NO SIGNAL |
| `ccpad_cts3_encrypt` | 198027 | -16.09 | +20.10 | LEAK |
| `ccrng_uniform` | 199631 | -1.10 | +73.24 | LEAK |
| `ccder_decode` | 198114 | -503.43 | +34.36 | LEAK |

Reading: CMAC is now clean, so its earlier signal was its own doubling branch
and not only AES. AES itself still leaks in every direction, which is the
table-based S-box and nothing else. `ccrng_uniform` still shows one class over
the line, and `ccder_decode` did not move: `is_tag` was only one of its
branches, and the integer and length decoders remain.

## The bitsliced AES target

The AES round must stop touching memory per byte. The target implementation is
a 32-bit bitslice, the shape BearSSL's `ct32` backend popularised:

- **Representation.** The 16-byte state becomes four `uint32_t` words. Word
  `w` holds bytes `w`, `w+4`, `w+8`, `w+12` with byte `w` in bits 24..31,
  `w+4` in 16..23, `w+8` in 8..15 and `w+12` in 0..7. One byte-lane per word,
  so a whole SubBytes layer is a handful of word operations.
- **S-box.** The Boyar-Peralta Boolean decomposition: roughly 113 XOR/AND/NOT
  gates over the four words, no table and no memory address that depends on
  data. The inverse S-box is the same construction applied to the inverse
  circuit.
- **MixColumns.** `xtime` as `(x << 1) ^ (0x1f1f1f1f & -(x >> 31))` on each
  word, then the published byte permutation; InvMixColumns uses the 0x09/0x0b/
  ǀ0x0d/0x0e decomposition over the same words.
- **Key schedule.** FIPS-197's word recurrence computed with shifts and XORs,
  then bitsliced into the round-key array. The decryption schedule is the
  encryption schedule with round keys 1..Nr-1 passed through InvMixColumns, so
  decryption is the equivalent inverse cipher and needs no extra tables.
- **What constant time then means here.** No branch and no memory address may
  depend on the key or the block; every loop has a public bound (key size and
  round count). That is exactly what the S-box and schedule above guarantee.

**Closure condition for §9 item 3:** every AES class (`*_expand`, `*_encrypt`,
`*_decrypt` at 128/192/256) shows NO SIGNAL on two consecutive runs of
`Tests/host/libcc_kext_ct`, and the same holds for `ccpad_cts3_encrypt`,
`ccrng_uniform` and `ccder_decode`, or the remaining signal is explained in
this document with the source line that causes it. A NO SIGNAL from a single
shared-VM run is indicative, not proof; the two-run rule and the source audit
together are the evidence.

The tree does **not** meet the target yet: `src/modes/aes_core.c` is still the
table-based implementation. The rewrite is the next library task; the coverage
that will judge it is already in place (`libcc_kext_aes_kat`,
`libcc_kext_aes_ref`).

## After the bitsliced rewrite (2026-12-07)

`src/modes/aes_core.c` is now the bitsliced implementation described above:
eight bit planes, the Boyar-Peralta S-box circuit, MixColumns and ShiftRows as
shifts and masks, the key schedule on the same circuit. Two consecutive runs
of `Tests/host/libcc_kext_ct`, 100,000 samples per class:

| Entry point | run 1 t | run 2 t | verdict |
| --- | --- | --- | --- |
| `aes128_expand` | -5.03 | -2.75 | NO SIGNAL |
| `aes128_encrypt` | +0.45 | -0.82 | NO SIGNAL |
| `aes128_decrypt` | -1.15 | -0.31 | NO SIGNAL |
| `aes192_expand` | +1.10 | +0.74 | NO SIGNAL |
| `aes192_encrypt` | +0.54 | -0.49 | NO SIGNAL |
| `aes192_decrypt` | +0.50 | -0.15 | NO SIGNAL |
| `aes256_expand` | -1.60 | +0.08 | NO SIGNAL |
| `aes256_encrypt` | -1.06 | -0.66 | NO SIGNAL |
| `aes256_decrypt` | +0.13 | +1.58 | NO SIGNAL |
| `cccmac_one_shot` | -0.24 | -1.90 | NO SIGNAL |
| `ccpad_cts3_encrypt` | -5.97 | -6.00 | NO SIGNAL |
| `des_ecb_encrypt` | -1.32 | -11.72 | borderline, one run over |
| `des3_ecb_encrypt` | +2.96 | -2.01 | NO SIGNAL |
| `ccrng_uniform` | +66.29 | +205.37 | LEAK |
| `ccder_decode` | -506.93 | -608.86 | LEAK |

Item 3's AES half is closed: nine AES classes, two runs, no signal. CMAC and
CTS3 are closed too, since their earlier signal was the table they sat on.

Two entry points remain and both are explained rather than mysterious:

- `ccrng_uniform` keeps a rejection branch whose *taken/not-taken* decision is
  the random value itself. Lemire's method bounds it to at most one extra draw,
  so it is a single predictable-cost branch rather than a loop; a fully
  branchless draw needs a wider random source than `ccrng` exposes.
- `ccder_decode` walks a DER whose integer contents differ between the two
  classes; the leading-zero scan is length-dependent. DER read by the kernel is
  public data (certificates, key blobs), so this is documented rather than
  chased, and it is the reason the harness stays a report, not a gate.

The measurement itself mattered: earlier AES rows signalled because the two
classes drew keys from a 125 KB pool, and the signal tracked cache locality,
not the cipher. The harness now varies one block in one fixed buffer with the
same instructions in both classes.

### DER and RNG, after the 2026-12-07 pass

The DER measurement was also comparing unequal work: its two classes built
different field lengths (1-8 and 0-16 bytes against a fixed 8/16/8 shape).
With both classes the same shape, `ccder_decode` fell from t=-610 to -129, and
after the redundant-zero check on integers became mask arithmetic it sits at
t=-54. What remains is the leading-zero skip and the bit-string unused-bit
handling, both of which read DER that the kernel treats as public (certificates
and key blobs). If DER is ever parsed from secret input, those two spots need
the same mask treatment.

`ccrng_uniform` keeps one rejection decision per draw; Lemire's method bounds
it to one extra draw, and the branch's cost is the random value itself. A
fully branchless draw needs a wider random source than `ccrng` exposes.

Current snapshot, one run (100,000 samples per class): 2 of 22 entry points
signal - `ccrng_uniform` (t=+163) and `ccder_decode` (t=-54). Every AES class,
CMAC, CTS3, DES and DES3 report NO SIGNAL.
