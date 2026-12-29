<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcommonCrypto corecrypto compatibility

Status: 2026-12-29. Scope: `Libraries/libcommonCrypto/lib` against our own
corecrypto (`Kernel/libcc_kext`). No Apple corecrypto source or header was
consulted; names and signatures below come only from the published
CommonCrypto callers in this tree and from public standards.

The 2026-12-22 owner request in `Docs/STATUS.md` is still the starting list,
but a fresh scan of the callers found three things it does not say:

1. `corecrypto/cc_priv.h` now exists (`5875c1d4`), but it has none of the
   CommonCrypto declarations (`CCERR_*`, `CC_LOAD32_BE`).
2. `CommonCMAC.c` uses Apple's `ccc_*` shape (`cccmac_ctx_t`,
   four-argument `cccmac_init(cbc, ...)`, `cccmac_final_generate`,
   `cccmac_cbc`), not our three-argument kernel shape in `cccmac.h`. A name
   alone cannot satisfy both, so building the real dylib needs a bridge patch
   or an Apple-shaped compatibility header beside the kernel API.
3. `corecryptoSymmetricBridge.c` expects Apple's mode-struct layout for CBC,
   CTR, XTS, CFB, CFB8, OFB and CCM (for example `mode->cbc(ctx, iv, ...)` and
   `mode->set_tweak(ctx, tweak, iv)`), while `ccaes.h`/`ccxts.h` define our
   own `crypt`/`set_tweak` fields. This affects every cipher/mode in
   `ccmodeList`, not only the missing factory header.

## Missing headers and declarations

| Header | Primary caller | Public source | Buildable now? |
|---|---|---|---|
| `cc_absolute_time.h` | `CommonKeyDerivation.c:77-78` (`__ANDROID__` branch only) | Android monotonic clock contract; no result is defined for Darwin (Darwin uses `mach_absolute_time`) | Not needed for x86_64/arm64 Darwin; add a monotonic-clock source when the Android target starts |
| `cc_priv.h` (exists) | `CommonBigNum.c:33,290`; keywrap and EC error checks | internal error enum and big-endian load helper | Yes: add `CCERR_*` and `CC_LOAD32_BE` without changing the fork hooks already there |
| `ccchacha20poly1305_priv.h` | `CommonCryptorChaCha20Poly1305.c:31,47-80` | RFC 8439 §2.8; existing `ccchacha20poly1305.h` | Yes: thin compatibility names over the existing one-shot AEAD |
| `ccckg2.h` | `CommonCollabKeyGen.c:14` | **None public**; Apple's collaborative key generation v2 protocol is unpublished | **No: do not invent.** Blocks `CommonCollabKeyGen.c` entirely |
| `ccdh_gp.h` | `CommonDH.c:32,42,50,108` | RFC 3526 §8 group 5 prime; existing `ccdh.h` | Partly: group 5 constants and bit length are public, but key generation/shared-secret API must match our `ccdh.h`; needs a small adapter |
| `ccec_priv.h` | `CommonECCryptor.c` (`ccec_generate_key` `:171`, `ccec_sign` `:433`, `ccec_verify` `:451`, `ccecdh_compute_shared_secret` `:492`, diversify `:528-548`) | FIPS 186-4/SP 800-56A for keygen/sign/ECDH; existing `ccec.h`. **Key diversification has no public specification** | Keygen/sign/verify/ECDH can be adapted to our `ccec` API. Diversify functions cannot be invented; list them as blocked |
| `ccmode_factory.h` | `corecryptoSymmetricBridge.h:36`; `corecryptoSymmetricBridge.c:71` `ccmodeList` | NIST SP 800-38A (ECB/CBC/CFB/CFB8/OFB/CTR), SP 800-38C (CCM), IEEE 1619 (XTS), RFC 8439 (ChaCha20-Poly1305) | Structure and accessors are buildable; requires the mode-layout adapter noted above plus CFB/CFB8/OFB/CCM streaming implementations not yet in `src/modes` |
| `ccrsa_priv.h` | `CommonRSACryptor.c` (`ccrsa_generate_fips186_key`, sign/verify/encrypt/decrypt, import/export) | FIPS 186-4, PKCS #1 v2.2 (RFC 8017), existing `ccrsa.h` | Mostly wrappers over existing `ccrsa`; provider/context shapes need checking per call |
| `ccwrap_priv.h` | `CommonSymmetricKeywrap.c:57,70,104,128` | RFC 3394 §2.2 (AES key wrap) | Yes: size helpers and `_withiv` wrap/unwrap on the existing AES-ECB mode |
| `ccz.h` | `CommonBigNum.c` and RSA/EC/DH callers | Big integer arithmetic (no standard dictates an opaque API); existing `ccn` backend | Large API; implementable as an allocating adapter over `ccn`, not in this first PR |

## Missing functions found at the call sites

- `cc_absolute_time()` — Android-only timing in `CommonKeyDerivation.c:125,127`.
- `CC_LOAD32_BE`, `CCERR_OK`, `CCERR_PARAMETER`, `CCERR_INTEGRITY` — used in
  `CommonBigNum.c`, `CommonSymmetricKeywrap.c`, `CommonECCryptor.c`.
- `ccchacha20poly1305_info()`, `ccchacha20poly1305_encrypt_oneshot()`,
  `ccchacha20poly1305_decrypt_oneshot()`, `CCCHACHA20_NONCE_NBYTES`,
  `CCPOLY1305_TAG_NBYTES` — `CommonCryptorChaCha20Poly1305.c`.
- `ccpbkdf2_hmac()` — `CommonKeyDerivation.c:57`;
  `CommonKeyDerivationSPI.c:249` (alias of RFC 8018 §5.2 `ccpbkdf2`).
- `ccnistkdf_ctr_hmac_fixed()` — `CommonKeyDerivationSPI.c:264`. NIST
  SP 800-108 §5.1 counter mode with fixed input data; the caller supplies
  the complete fixed input (`label | 0x00 | context`, per the SPI header).
  Each block is `HMAC(K, be32(i) || fixed)` with no trailing `[L]` field:
  all 50 published answers in Apple's `CCRegression/CommonCrypto/CommonNISTKDF.c`
  match this form and none match with the length appended.
- `cccmac_one_shot_generate()` — `CommonCMAC.c:40`; also the Apple-shaped
  `cccmac_ctx_t`, `cccmac_init(cbc,...)`, `cccmac_update`,
  `cccmac_final_generate`, `cccmac_cbc` noted above.
- `ccwrap_wrapped_size()`, `ccwrap_unwrapped_size()`,
  `ccwrap_auth_encrypt_withiv()`, `ccwrap_auth_decrypt_withiv()` —
  `CommonSymmetricKeywrap.c`.
- `ccpad_xts_encrypt()`, `ccpad_xts_decrypt()` — `corecryptoSymmetricBridge.c:361,370`.
- `ccpad_pkcs7_encrypt()`, `ccpad_pkcs7_decrypt()`,
  `ccpad_pkcs7_ecb_encrypt()`, `ccpad_pkcs7_ecb_decrypt()` —
  `corecryptoSymmetricBridge.c:469,475` and its ECB padding callbacks.
  The kernel's CBC callback writes the updated chaining value back through
  its `iv` argument; the padding helpers hand it a local copy so the
  caller's `const void *iv` is unchanged (RFC 5652 §6.3 padding).
- `ccrc4_eay` — `corecryptoSymmetricBridge.c:37,40`; adapter over existing
  `ccrc4()` with the caller's three-argument `init`. `ccrc4_ctx` is declared
  as an incomplete struct in `ccrc4.h` so the bridge header compiles.
- `CCAES_KEY_SIZE_128/192/256` — `CommonCMAC.c:41` and other callers; added
  to `ccaes.h` though the 2026-12-22 request did not list them.
- `ccgcm_set_iv_legacy()` — `corecryptoSymmetricBridge.c:406`. **Do not edit
  GCM here**: another session owns `src/modes/gcm.c` and the GCM header. The
  wrapper is one call to the existing `ccgcm_set_iv` and belongs to that work.
- `ccdh_gp_rfc3526group05()`, `ccdh_gp_prime_bitlen()`, `ccdh_generate_key()`,
  `ccdh_compute_shared_secret()` — `CommonDH.c`.
- `ccec_generate_key()`, `ccec_sign()`, `ccec_verify()`,
  `ccecdh_compute_shared_secret()`, `ccec_keysize_is_supported()`,
  `ccec_diversify_min_entropy_len()` and the diversify key functions —
  `CommonECCryptor.c`.
- `cch2c_p256_sha256_sswu_ro_info()`, `cch2c_p384_sha512_sswu_ro_info()`,
  `cch2c_p521_sha512_sswu_ro_info()` — `CommonECCryptor.c:560-568`
  (RFC 9380 hash-to-curve, existing `cch2c.h`/`cch2c` code).
- `ccrsa_*` family listed in `CommonRSACryptor.c` and `ccz_*` family in
  `CommonBigNum.c`.

## Undefined by public material (not invented)

1. **`ccckg2` / `CommonCollabKeyGen.c`** — the commitment/share protocol has
   no RFC, FIPS or NIST publication. It blocks `CommonCollabKeyGen.c` and the
   `CCKDF`/collab key-gen public API.
2. **EC key diversification** (`CCECCryptorTwinDiversifyEntropySize`,
   `CCECCryptorTwinDiversifyKey`, `ccec_diversify_key_*`) — the transform
   that maps entropy to a diversified scalar has no public specification.
   It blocks the TwinDiversify entry points; key generation, ECDH, ECDSA and
   hash-to-curve are specified elsewhere and do not depend on it.
3. **`cc_absolute_time` on non-Android platforms** — no target-value is
   defined; Darwin callers use `mach_absolute_time` directly.

## Phased delivery

- Group A (this PR): `cc_priv.h` error/load additions, ChaCha20-Poly1305
  private aliases, PBKDF2 and SP 800-108 fixed-input wrappers, CMAC one-shot
  alias, key-wrap private API, PKCS#7 and XTS padding helpers, RC4-EAY
  descriptor. All with host tests and official/RFC vectors.
- Group B: CBC/CTR/XTS mode-layout adapter and CFB/CFB8/OFB mode engine for
  every block cipher, plus the `ccmode_factory.h` matrix and CCM streaming.
- Group C: `ccz` allocating big-number class over `ccn`, then DH, EC, RSA
  and hash-to-curve adapters; then build the dylib with install name
  `libcommonCrypto.dylib` for x86_64 and arm64, reexported by libSystem, and
  boot `smoke-userland.sh` on both targets.
- Blocked until a public specification exists: `ccckg2`,
  `CCECCryptorTwinDiversify*`.
