<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcc_kext — the kernel's corecrypto replacement

Status: design accepted for W1 (amends ADR-12); implementation in progress. Nothing
here is merged until the quality bar in §9 is met.

## 1. What it replaces and why

XNU's kernel calls Apple's `corecrypto` through two doors:

1. the functions and objects declared in `Kernel/libcc_kext/include/corecrypto/*.h`
   (`ccsha256_di()`, `ccdigest_*`, `cchmac_*`, `ccaes_cbc_encrypt`, …) — our headers
   are the only declaration of that interface in the tree, because Apple's 42 headers
   and 44 sources are pruned (`VENDORS`);
2. one table, `crypto_functions_t g_crypto_funcs`, declared at
   `Kernel/xnu/libkern/libkern/crypto/register_crypto.h:201` and read all over `bsd/`
   as `g_crypto_funcs->ccsha256_di` (`bsd/netinet6/ah_core.c:388`).

Apple's implementation cannot be shipped: every file under `osfmk/corecrypto/` carries
the Internal Use License Agreement, which limits use to Apple-internal purposes and
forbids redistribution (`Docs/design/DECISIONS.md`, ADR-12 as amended). The
NeoDarwinOS fork is MPL-2.0 — refused by ADR-24/27/33 — and its README asks that no
AI-generated code be contributed to it.

So this library is ours: the same API, written from XNU's own call sites and from
published standards. **No line from Apple's corecrypto or from NeoDarwinOS/corecrypto is
copied**; neither repository is a source of code, only of questions to answer (which
entry points exist, what the calling convention is).

## 2. Goals, non-goals

Goals:
- link-compatible with `g_crypto_funcs` and every `corecrypto/*.h` name the kernel uses;
- constant time on every path that touches a secret (no data-dependent branches or
  memory indices);
- no dynamic allocation, no floating point, no locks, no global mutable state;
- bounded, small stack use (≤ 2 KB per call at the kernel's request sizes);
- each module independent: including and linking one primitive pulls in nothing else;
- BSD-2-Clause throughout, one file per algorithm, each with its own KAT.

Non-goals (for W1): public key generation, TLS, any userspace API; FIPS certification;
hardware acceleration (AES/PMULL paths may come later behind the same API).

## 3. The contract, entry by entry

`register_crypto.h:201` is the authority. From it and from the call sites, the surface
is:

| Group | Entries | State |
|---|---|---|
| digest | `ccdigest_init/update/final`, `ccdigest`, `ccmd5_di`, `ccsha1_di`, `ccsha256_di`, `ccsha384_di`, `ccsha512_di`, `ccsha3_*_di` | done - KATs in `libcc_kext`, SHA-3 and the generic engine's sponge in `libcc_kext_sha3` |
| RIPEMD-160 | `ccripemd160_di` | done - the specification's examples in `libcc_kext_ripemd` (no kernel caller; parity with Apple's `ccripemd`) |
| curve25519 DH | `ccdh_gp_curve25519`, `ccdh_compute_shared_secret` | done - RFC 7748's exchange in `libcc_kext_dh`, with the small-order point refused |
| NIST P-256 | `ccec_p256_*`, `ccp256_keygen`, `ccp256_ecdh`, `ccp256_ecdsa_{sign,verify}` | done - `src/ecc/p256.c` in `libcc_kext_p256`: ECDH, ECDSA with the RFC 6979 nonce, and key derivation; no kernel caller yet |
| KDFs | `ccnistkdf_ctr_hmac`, `ccansikdf_x963` | done - SP 800-108 counter mode and ANSI X9.63 in `libcc_kext_kdf` |
| scrypt | `ccscrypt`, `ccscrypt_workspace_nbytes` | done - RFC 7914 in `libcc_kext_scrypt`, memory from the caller |
| cSHAKE, KMAC | `cccshake128/256`, `cckmac128/256` | done - SP 800-185 in `libcc_kext_kmac`, KMAC pinned to OpenSSL's values |
| HMAC | `cchmac_init/update/final`, `cchmac` | done - RFC 4231 in `libcc_kext` |
| AES modes | `ccaes_ecb_{encrypt,decrypt}`, `ccaes_cbc_{encrypt,decrypt}`, `ccaes_ctr_crypt`, `ccaes_xts_{encrypt,decrypt}`, `ccaes_gcm_{encrypt,decrypt}` | done - SP 800-38A in `libcc_kext`, XTS in `libcc_kext_xts`, GCM in `libcc_kext_gcm` |
| GCM helpers | `ccgcm_init_with_iv_fn`, `ccgcm_inc_iv_fn` | done - `libcc_kext_table` |
| ChaCha20-Poly1305 | `ccchacha20poly1305_fns` | done - RFC 8439 in `libcc_kext_chacha` |
| ML-KEM | `ccmlkem_{keygen,encaps,decaps}` | done - FIPS 203's three sets in `libcc_kext_mlkem` |
| ML-DSA | `ccmldsa_{keygen,sign,verify}` | done - FIPS 204's three sets in `libcc_kext_mldsa`, byte-identical to an independent implementation |
| X-Wing | `ccxwing_{keygen,encaps,decaps}` | done - draft-connolly-cfrg-xwing-kem-11's Appendix C vectors in `libcc_kext_xwing` |
| HPKE | `cchpke_{seal,open}{,_psk}`, `cchpke_dhkem_{encap,decap}`, `cchpke_key_schedule{,_context}` | done - RFC 9180 A.1.1 and A.1.2 for DHKEM(X25519)/HKDF-SHA256/AES-128-GCM in `libcc_kext_hpke` |
| SRP-6a | `ccsrp_{k,x,verifier,client_public,server_public,u,client_secret,server_secret,session_key}` | done - RFC 5054 Appendix B end to end in `libcc_kext_srp`; the group arrives as a parameter and the 1024-bit constant ships with it (2048-bit widths compile but are not vector-tested) |
| VRF | `ccvrf_derive_public_key`, `ccvrf_prove`, `ccvrf_verify`, `ccvrf_proof_to_hash` | done - ECVRF-EDWARDS25519-SHA512-TAI (RFC 9381 Appendix B.3, Examples 16-18) in `libcc_kext_vrf`; the ELL2 suite is not implemented (needs RFC 9380's Elligator2 map and a field square root) |
| SPAKE2+ | `ccspake_p256_{register,transcript_init,prover_start,prover_finish,verifier_start,verifier_finish,confirm_p,confirm_v,check_confirm}` | done - RFC 9383 Appendix C's P-256/SHA-256 vector end to end (L, both shares, Z, V, K_main, both confirmation keys, K_shared and both tags) in `libcc_kext_spake`; P-384 and P-521 suites are not implemented, and the transcript caps the context at 128 bytes and each identity at 64 |
| SAE | `ccsae_p256_{pwe,commit,finish,confirm,verify_confirm,check_confirm}` | done - RFC 7664's hunting and pecking, commit and confirm exchanges over P-256 in `libcc_kext_sae`; the RFC carries no test vectors, so the suite pins the properties (element on the curve, order-independent of the identities, two peers agreeing on kck/mk/confirm) rather than a table |
| collaborative keygen | `ccckg_{contributor_commit,owner_share,contributor_finish,owner_finish,owner_private_key}` | done - the commit/share/open protocol in `ccckg.h`, with the commitment formula checked against an independently computed SHA-256 and both sides reaching the same P and sk in `libcc_kext_ckg` |
| signed key exchange | `ccsigma_{init,import_auth_key,export_key_share,import_peer_key_share,derive_session_keys,transcript,sign,verify,seal,open,clear_key,clear}` | done - ephemeral P-256 exchange, HKDF-SHA256 session keys, HMAC tags and ChaCha20-Poly1305 sealing in `libcc_kext_sigma`; authentication is a 32-byte pre-shared key, and asymmetric signing is left to the caller over the exposed transcript hash |
| hash to curve | `cch2c_p256_hash_to_field`, `cch2c_p256_map_to_curve`, `cch2c_p256_hash_to_curve`, `cch2c_p256_encode_to_curve` | done for P-256 - RFC 9380 section 8.2's `P256_XMD:SHA-256_SSWU_RO_` and `_NU_` against Appendix J.1.1 and J.1.2 in `libcc_kext_h2c`; it lives in `src/ecc/p256.c` beside the field arithmetic it uses, and the P-384/P-521 maps are not implemented |
| Luby-Rackoff | `cclr_aes_init`, `cclr_block_nbytes`, `cclr_encrypt_block`, `cclr_decrypt_block` | done - vectors from an independent construction of the same round function in `libcc_kext_cclr`; the wide-block cipher XNU does not call, for parity with Apple's `cclr` |
| DES/3DES | `ccdes_{ecb,cbc}_{encrypt,decrypt}`, `cctdes_{ecb,cbc}_{encrypt,decrypt}`, `ccdes_key_is_weak`, `ccdes_key_set_odd_parity` | done - `libcc_kext_des` |
| CTS3 | `ccpad_cts3_encrypt_fn`, `ccpad_cts3_decrypt_fn` | done - `libcc_kext_cts3` |
| RNG | `ccrng_fn` (the kernel's PRNG entry), `random_generate/uniform`, `random_kmem_*` | done - `libcc_kext_dispatch`, HMAC-DRBG in `libcc_kext_drbg` |
| HE | `cche_ctx_init`, `cche_make_pub`, `cche_encrypt`, `cche_decrypt`, `cche_add`, `cche_mul` | done for one level - BFV over `ccpolyzp_po2cyc` in `libcc_kext_he`: round trip, ct+ct, ct*plaintext and a depth-3 chain. Ciphertext-by-ciphertext multiply is open (not implemented): a tensor + relinearisation attempt failed the suite's product check and was withdrawn |
| FIPS self-tests | `ccfips_post`, `ccfips_post_*`, `ccfips_pct_*`, `ccfips_crngt_compare`, `ccfips_crngt_drbg` | done - `src/fips/cc_fips.c` in `libcc_kext_fips`: every known-answer test, pairwise consistency for P-256 ECDSA, Ed25519, ML-KEM-768 and ML-DSA-65 (tampered input must be refused), and the SP 800-90A 11.3.2 continuous RNG test over the CTR-DRBG; self-tests alone, not a certification |
| RSA | `ccrsa_make_pub`, `ccrsa_verify_pkcs1v15` | done - verify in `libcc_kext_rsa`, import success in `libcc_kext_table2`, and every documented rejection (NULL context, empty, trailing byte, missing exponent, negative modulus, empty exp/mod) in `libcc_kext_errors` |
| table | `g_crypto_funcs` | done - `src/table/g_crypto_funcs.c`, all 56 fields non-NULL, checked against XNU's `register_crypto.h` in `libcc_kext_registry` |

Two conventions matter for drop-in compatibility and are fixed here:

- `ccsha256_di()` is a **function** returning `const struct ccdigest_info *`; XNU
  writes it with parentheses, and `g_crypto_funcs->ccsha256_di` stores the same pointer.
- A caller sizes its context with the header's macros (`ccdigest_di_decl`,
  `cchmac_ctx_decl(di->state_size, di->block_size, name)`), so those macros must agree with the
  implementation. Ours are constant-sized and always at least as large as needed.

## 3.1 Acceleration

AES has two backends behind one seam, `ccaes_impl()` in
`src/modes/ghash.c`: the specification's fold, and PCLMULQDQ when the CPU has it;
`src/digest/sha2_shani.c`: SHA-256's rounds on the SHA extensions, with the
scalar schedule. Both are held to the portable definitions by their suites.

`src/modes/aes_dispatch.c`: the bitsliced portable path, and AES-NI when the CPU
reports it. Both are constant-time, they share one key schedule, and the modes
call `encrypt_blocks`/`decrypt_blocks`/`cbc_encrypt` through the structure, so a
mode never knows which one runs. `libcc_kext` compares the two block for block
on every key size, and the differential harness runs whatever the CPU picks.
Measured on x86_64 for AES-256: ECB 8.5 -> 1897 MB/s, CBC decrypt 8.7 -> 642,
CTR 8.5 -> 1793, CBC encrypt 9.9 -> 1014.

Since ADR-46 every accelerated kernel lives in `src/arch/<arch>/` as its own
translation unit and asks `src/cpu/cc_cpu.h` whether the CPU has the
instructions (`cc_cpu_has()`), so no algorithm file carries an architecture
conditional of its own:

| primitive | x86_64 | arm64 | riscv64 |
|---|---|---|---|
| AES | `aes_ni.c` | `arch/arm64/aes_armv8.c` | scalar |
| GHASH | `ghash.c` (PCLMUL) | `arch/arm64/ghash_pmull.c` | scalar |
| SHA-256 | `sha2_shani.c` | `arch/arm64/sha256_ce.c` | `arch/riscv64/sha256_zknh.c` |

`libcc_kext_arch` compiles every unit for all three targets;
`libcc_kext_arm64` and `libcc_kext_riscv64` run the accelerated units against
the portable oracles under qemu. riscv64 still has no AES or GHASH
accelerator: those primitives run the scalar oracle there.

## 4. File structure

```
Kernel/libcc_kext/
  manifest.toml              component: layer kernel, static-lib, headers exported
  LICENSE
  include/corecrypto/
    cc.h                     cc_clear, cc_cmp_safe, cc_abort, CC_ALIGNED
    cc_error.h               error codes and cc_abort's reasons
    ccdigest.h               struct ccdigest_info, engine prototypes, decl macros
    ccsha.h                  ccsha{1,256,384,512}_di()
    cchmac.h                 cchmac_ctx, cchmac_*, decl macros
    ccmode.h                 struct ccmode_{ecb,cbc,ctr,xts}, ctx decl macros
    ccgcm.h                  ccmode_gcm, ccgcm_init_with_iv, ccgcm_inc_iv
    ccaes.h  ccdes.h  ccchacha20poly1305.h  cccmac.h  ccpad.h
    ccrng.h  ccdrbg.h        PRNG entry points and the HMAC DRBG
    ccder.h  ccrsa.h         DER walking and PKCS#1 v1.5 verification
  src/
    misc/cc_misc.c           cc_clear, cc_cmp_safe, cc_abort
    digest/ccdigest.c        the shared buffering engine
    digest/sha1.c sha2.c md5.c
    mac/hmac.c  mac/cmac.c
    modes/ecb.c  cbc.c  ctr.c  gcm.c  ghash.c  xts.c  pad_cts3.c
    des/des.c  des3.c  des_tables.c
    aead/chacha20.c  poly1305.c  chacha20poly1305.c
    drbg/nisthmac.c  drbg/rng.c
    rsa/rsa_pub.c  rsa_verify.c  der.c
    table/g_crypto_funcs.c   fills crypto_functions_t, one field per entry above
  ```
  Note: `src/` is grouped by family while the plan is executed; files move only with
  the test that covers them.

## 5. Data structures and ABI rules

- `struct ccdigest_info` carries `output_size`, `state_size`, `block_size`, three
  function pointers (`compress`, `init`, `final`) and a name. It is the only vtable-oid
  structure the kernel inspects; its fields are part of the ABI.
- Contexts are fixed-size, byte-aligned (8) and contain no pointers into globals, so a
  context may be memcpy'd while running (XNU does copy digest state).
- The `ccmode_*` structures follow Apple's published shape (block size, key size,
  customisation, `setkey`, `crypt`/`encrypt`/`decrypt`), because `g_crypto_funcs` stores
  pointers to `const struct ccmode_*` that callers dereference themselves.
- Sizes: `ccdigest_di_size`, `cchmac_di_size`, `ccmode_cbc_ctx_size` etc. are the same
  expression the implementation uses, so a caller never under-allocates.

## 6. Implementation rules

1. Constant time on secret paths: no branch or table index may depend on key, plaintext
   or MAC bytes. Verification reads compare with `cc_cmp_safe`.
2. Zeroisation: `cc_clear` every buffer holding key material before returning; `final`
   clears its own context.
3. Bounds: every public function checks lengths against its own limits and fails with
   `cc_abort` (kernel: a wrong-size call is a bug, not a user error).
4. No allocation, no `malloc`, no VLAs, no floating point, no `printf` outside a host
   test. Tables are `static const`.
5. Integer safety: fixed-width types only; shifts are masked; no signed overflow;
   `-fsanitize=undefined` must stay silent in the test run.
6. Every file states its standard (FIPS 180-4, FIPS 197, SP 800-38A/B/C/D, RFC 2104,
   RFC 4231, RFC 8439, SP 800-90A) and the vectors it is pinned to.

## 7. Testing

Per module, all on the host, all in `Tests/host/libcc_kext_<family>/`:

| Layer | What it proves |
|---|---|
| KATs | each algorithm against its standard's own examples (FIPS, RFC, SP 800-*), including boundary lengths (0, 1, block−1, block, block+1, > 2 blocks) |
| streaming | one-shot vs piecewise at 1/3/17/64/129-byte steps must agree |
| differential | on host only: compare against `openssl` for AES/3DES/GCM/ChaCha20-Poly1305 over random inputs |
| misuse | null/zero-length/short-output calls fail closed (abort) rather than silently truncating |
| sanitizers | the same binaries built with `-fsanitize=address,undefined` and run |
| fuzz | `libFuzzer` targets for DER walking, GCM, and the mode state machines; 24 h clean before merge |
| timing | dudect-style check on HMAC verify and AES-CTR over 10^6 samples: no t > 10 |

Coverage floor for merge: every public function exercised, every error path taken at
least once (line coverage 100 %, branch coverage ≥ 95 % on `src/`).

## 8. Build and integration

- The component is its own manifest (`Kernel/libcc_kext/manifest.toml`), so
  `forge build` plans it as a static library for both arches.
- Header order: `Kernel/libcc_kext/include` precedes `Kernel/xnu/EXTERNAL_HEADERS`, so
  `<corecrypto/ccsha.h>` resolves to ours. Apple's directory stays until the last entry
  is implemented, then the include order is flipped and Apple's headers are pruned.
- `g_crypto_funcs` is the table `src/table/g_crypto_funcs.c` hands to
  `register_crypto_functions()`; every field is real, and the registry suite checks them.
- Names XNU includes are shipped under Apple's own file names once their content is ours:
  `ccmode.h` and `ccmode_impl.h` (the mode structures, so both names describe one type),
  `ccrng.h`, `cckext.h`. A translation unit including the pairs builds; the registry's
  `flip.c` is that translation unit.
- `<corecrypto/cc.h>` is what XNU's crypto code calls into, so it carries the helpers the
  call sites use (`cc_clz*`, `cc_ctz*`, `cc_ffs*`, `cc_popcount*` and their fallbacks,
  `cc_load32_be`/`cc_store*_be`, `cc_load_le`/`cc_store_le`, `cc_mul_overflow`,
  `cc_byte`, `cc_ceiling`, `cc_ctx_sizeof`, `cc_require*`, `cc_mem*`), each guarded so a
  build with Apple's `cc_config.h` keeps Apple's definition. The kernel and firmware
  facilities XNU also uses - `cc_rdrand`, `cc_rand_generate`, `cc_current_arch`,
  `cc_is_vmm_present`, `cc_dit_*`, `cc_key_schedule_create`, `cc_malloc_clear`,
  `cc_print*` - belong to kernel glue, not to a portable library header, and are not
  here; the kernel link is where they get supplied.

## 9. Quality bar: 9.5/10, defined

A release candidate scores 9.5 only when all of these hold, each with evidence in the
commit or CI run:

1. every entry in §3 implemented and KAT-tested;
2. sanitizer and fuzz results attached (zero findings);
3. constant-time audit written per module, with the dudect measurements;
4. coverage: 100 % of public functions, ≥ 95 % branches;
5. no TODO, no unimplemented path, no assertion that is compiled out;
6. symbols resolved: the kernel links with `g_crypto_funcs` and no `_cc*` undefined;
7. performance: within 2× of Apple's published numbers for SHA-256 and AES-GCM on
   arm64 (measured, not assumed);
8. documentation: every public header function says what it does, its limits, and its
   error behaviour;
9. review: one independent read-through against §6, recorded in the commit message.

Until then the library stays on its branch and `darwin-clean` keeps the current
(stub-free but incomplete) state.

### 9.1 Measured on x86_64, 2026-12-10

One core of a 16-vCPU host (AES-NI, PCLMULQDQ, **SHA-NI**, AVX2, AVX-512F/BW/VL, VAES,
VPCLMULQDQ), 64 KiB per primitive in all three columns, gcc 12.2 `-O2`, best of three
reps of 64 calls. Apple is their portable C from the evaluation tree, built with the
same compiler; that build exposes only the two SHA-2 entry points, so their column is
blank elsewhere. Command, one binary per column, identical buffers and timing:

    mapfile -t u < <(find Kernel/libcc_kext/src -name '*.c' | sort)
    gcc -std=gnu11 -O2 -I Kernel/libcc_kext/include -o cmp "${u[@]}" cmp.c && ./cmp

| primitive | ours (before) | ours | Apple C | OpenSSL |
|---|---|---|---|---|
| SHA-256 | 854 | 1770 | 272 | 1746 |
| SHA-512 | 495 | 496 | 448 | 851 |
| SHA-1 | 1843 | 1843 | — | 1875 |
| MD5 | 620 | 620 | — | 741 |
| HMAC-SHA256 | 1219 | 1743 | — | 1706 |
| AES-128-ECB | 13968 | 14217 | — | 9953 |
| AES-256-ECB | 9517 | 10030 | — | 7366 |
| AES-128-CBC | 1367 | 1366 | — | 1379 |
| AES-128-CTR | 8543 | 8258 | — | 8643 |
| AES-256-GCM | 2426 | 2411 | — | 4243 |
| ChaCha20-Poly1305 | 1042 | 2158 | — | 3522 |

"before" is the same tree with the two kernels below reverted, built and measured in the
same session on the same idle machine, so the columns are like for like.

The geometric mean of ours/OpenSSL is **0.90**, against 0.76 before these two changes
and 0.54 on the 2026-12-09 machine. We are ahead of OpenSSL on SHA-256 (1.01x),
HMAC-SHA256 (1.02x), AES-128-ECB (1.43x) and AES-256-ECB (1.36x), level on SHA-1, CBC
and CTR, and behind on SHA-512 (0.58x), MD5 (0.84x), AES-256-GCM (0.57x) and
ChaCha20-Poly1305 (0.61x). Against Apple's portable C the geometric mean is 2.7x and no
entry is below parity.

Two kernels changed, and both were the same class of defect -- a vector state kept in
an array whose address something took, which puts every round into stack traffic:

- `modes/chacha20.c` -- the eight-block AVX2 pass held its sixteen state words in
  `__m256i x[16]` and called `cc_clear` on it. Named registers instead, and the
  sixteen-block AVX-512 pass (same treatment) is now the default on a CPU with
  AVX-512 rather than a build option: 1367 -> 4111 MiB/s for ChaCha20 alone, and
  1042 -> 2158 for the whole AEAD.
- `digest/sha2_shani.c` -- the SHA-NI pass indexed `mv[4]` by `g & 3`, so the message
  vector was reloaded every group. The four-vector rotation is unrolled into a macro
  that names them, which is the schedule Intel's example does: 1222 -> 1758 MiB/s
  (measured at 64 KiB in the digest harness).

GCM and SHA-512 have no answer of this kind yet: the fused VAES/VPCLMULQDQ kernel is
port-bound (AES keystream alone runs at 4053 MiB/s inside its own loop, GHASH alone at
5650, and the two together at 2411 -- they do not overlap), and SHA-512 is scalar C at
0.58x of OpenSSL's hand-written assembly.

**Evidence as of 2026-12-07.** Item 1 has the registry:
`Tests/host/libcc_kext_registry` compiles `src/table/g_crypto_funcs.c` against
XNU's own `register_crypto.h`, 68 checks, every one of the 56 fields non-NULL
and SHA-256 driven through the one-shot, the split and the dispatch entries;
`register_crypto.h` builds on the host because this library's include directory
precedes the vendored corecrypto one. Item 2 has a harness:
`Tests/host/libcc_kext_sanitize` builds all units with gcc
`-fsanitize=address,undefined` and runs 2,960 randomized cases (10,846
assertions, zero findings); three harness bugs were fixed, none in the library.
Item 1 also has the failure paths: `Tests/host/libcc_kext_errors` calls every
documented rejection of the DER decoder, the three AEAD modes, RSA key import
and the unseeded generator (113 checks). Item 4 has a measurement:
`Tests/host/libcc_kext_coverage` reports 1794 branch outcomes with 20 uncovered
(98%) and 4005 lines with 115 unexecuted (97%). The branch floor of item 4 is
met; the 20 outcomes still unexercised are the ones no input can reach: the
2^32-block ChaCha counter overflow, size arithmetic that would need a `SIZE_MAX`
object, the `der.c` OID total that would need one too, and the DRBG instantiate
failure after a successful entropy read.

Items 3, 7, 8 and 9 now have evidence, each measured or written in this tree:

- **Item 3** — `Docs/design/LIBCC_KEXT-CONSTANT-TIME.md` audits all 30 modules
  by file and line, and `Tests/host/libcc_kext_ct` implements the dudect-style
  measurement: 198,000 samples per entry point, Welch's t-test, LEAK at |t| > 10.
  On this x86_64 host five of eight entry points signal, four of them for reasons
  the audit already states (table-based AES, CMAC and CTS3 on top of it, the
  rejection loop in `ccrng_uniform`, tag branching in the DER decoder). The
  signal is real and the item stays open until the bitsliced AES path lands and
  the run is repeated.
- **Item 7** — `Docs/design/LIBCC_KEXT-PERF.md` records the SHA-256 and AES-GCM
  throughput of `Tests/host/libcc_kext_bench` (17 checks, TSC at 2.900 GHz).
  This is a baseline, not a pass: the 2x comparison needs an arm64 run.
- **Item 8** — every public header carries a doc block naming the function, its
  limits and its error returns; `Tests/host/libcc_kext_cc` checks the helper
  surface XNU's call sites actually use.
- **Item 9** — the read-through against §6 is recorded in the commit history
  (the review rounds that produced `_errors`, `_registry` and the mode-header
  consolidation); a fresh independent pass is still owed at merge time.

All 28 `Tests/host/libcc_kext*` suites and `Tests/host/libcorecrypto_smoke`
pass on the developer host (2026-12-07, clang 21.1.8, x86_64). The sanitizer,
timing and benchmark harnesses need gcc or a wall clock and therefore run on a
developer host, not in the gcc-free gate image.

**Merge gate (decided 2026-12-06).** The gate is the whole library: all eight milestones
and every item in the list above hold before any part of `libcc_kext` merges. There are
no per-milestone slices to `darwin-clean`. The bar is scoped to this library alone —
it does not apply to other subsystems, whose own completion rules stay as they are.

## 10. Milestones

| # | Content | Acceptance | State |
|---|---|---|---|
| M1 | digest + HMAC | FIPS 180-4, RFC 4231 KATs | done — `libcc_kext` 38 checks |
| M2 | AES core: ECB, CBC, CTR, XTS + CTS3 | FIPS 197, SP 800-38A, NIST XTS vectors | done — `_xts` 47, `_cts3` 166 |
| M3 | GCM + GHASH | SP 800-38D vectors, both 96-bit and other IV lengths | done — `_gcm` 40 |
| M4 | ChaCha20-Poly1305 | RFC 8439 vectors and its AAD cases | done — `_chacha` 33 |
| M5 | DES/3DES + CMAC | NIST vectors, weak-key and odd-parity cases | done — `_des` 306, `_cmac` 55 |
| M6 | DRBG (HMAC), `ccrng`, random uniforms | SP 800-90A vectors, reseed and prediction-resistance paths | done — `_drbg` 69 |
| M7 | MD5, DER, RSA PKCS#1 v1.5 verify | RFC 1321, DER round trips, an openssl-made signature | done — `_der` 376, `_rsa` 30 |
| M8 | `g_crypto_funcs` + include flip + link | kernel links, `_cc*` list empty, boot reaches the banner | in progress — the table is written (`src/table/g_crypto_funcs.c`) and checked against XNU's `register_crypto.h` (`libcc_kext_registry`, 68 checks, all 56 fields non-NULL); the user-space counterpart `Foundation/libcorecrypto` exists with a smoke suite (4 checks); the kernel link and the boot are unproven |

## 11. Risks
- **ABI drift** if XNU's headers change the `ccmode_*` shape: the table is rebuilt from
  the header, and a `_Static_assert` on every struct size catches it at compile time.
- **Side channels** in table-based AES: acceptable only as a first step; the S-box path
  is replaced with bitsliced AES before 9.5.
- **RSA verify** is the only asymmetric entry and must reject malformed padding
  strictly; its fuzz target runs from M7 onward.

## 12. Beyond the kernel

Decided 2026-12-07 (ADR-12, second amendment): GRAPHYX ships no third-party crypto —
not Apple's, not NeoDarwinOS's, not BoringSSL. This library is the one implementation.

- **Parity, not transcription.** "Apple-level parity" means the same algorithms, the
  same API and comparable speed; the code, the table layouts and the file structure are
  ours. A reviewer who knows Apple's tree should not be able to line up files.
- **User space** reaches it through `Foundation/libcorecrypto`, a thin wrapper over the
  same sources: CommonCrypto and the Security framework call that, and TLS builds on
  those primitives.
- **What parity commits us to**: SHA-1/2/3, MD5, HMAC, CMAC, AES (ECB/CBC/CTR/XTS/GCM),
  3DES, ChaCha20-Poly1305, the NIST HMAC DRBG, RSA verify, and — for TLS later —
  AES-GCM and ChaCha20-Poly1305 at records speed within 2× of Apple's published
  numbers on arm64.
- **Not in scope for 9.5/10**: TLS itself, X.509, key generation. Those sit above this
  library and get their own designs.
- **The bar does not move**: the whole library still needs the §9 checklist before any
  of it merges, and that now includes the user-space wrapper's tests.
