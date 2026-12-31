<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcommonCrypto corecrypto compatibility

Status: 2026-12-31. Scope: `Libraries/libcommonCrypto/lib` against our own
corecrypto (`Kernel/libcc_kext`). No Apple corecrypto source or header was
consulted; names and signatures below come only from the published
CommonCrypto callers in this tree and from public standards. The design
record is ADR-340, amended for the symmetric modes by ADR-341 and for the public-key
part and the library by ADR-350 to ADR-357, in
[Docs/DECISIONS.md](../DECISIONS.md); its summary and trade-offs are in
[Design](#design) below. Groups A, B and C are done.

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
   CTR, XTS, CFB, CFB8, OFB and CCM. Our structures now have it (ADR-341): see
   [Symmetric modes](#symmetric-modes).

## Missing headers and declarations

| Header | Primary caller | Public source | Buildable now? |
|---|---|---|---|
| `cc_absolute_time.h` | `CommonKeyDerivation.c:77-78` (`__ANDROID__` branch only) | Android monotonic clock contract; no result is defined for Darwin (Darwin uses `mach_absolute_time`) | Not needed for x86_64/arm64 Darwin; add a monotonic-clock source when the Android target starts |
| `cc_priv.h` (exists) | `CommonBigNum.c:33,290`; keywrap and EC error checks | internal error enum and big-endian load helper | Yes: add `CCERR_*` and `CC_LOAD32_BE` without changing the fork hooks already there |
| `ccchacha20poly1305_priv.h` | `CommonCryptorChaCha20Poly1305.c:31,47-80` | RFC 8439 §2.8; existing `ccchacha20poly1305.h` | Yes: thin compatibility names over the existing one-shot AEAD |
| `ccckg2.h` | `CommonCollabKeyGen.c:14` | **None public**; Apple's collaborative key generation v2 protocol is unpublished | **No: do not invent.** Blocks `CommonCollabKeyGen.c` entirely |
| `ccdh_gp.h` | `CommonDH.c:32,42,50,108` | RFC 3526 §8 group 5 prime; existing `ccdh.h` | Partly: group 5 constants and bit length are public, but key generation/shared-secret API must match our `ccdh.h`; needs a small adapter |
| `ccec_priv.h` | `CommonECCryptor.c` (`ccec_generate_key` `:171`, `ccec_sign` `:433`, `ccec_verify` `:451`, `ccecdh_compute_shared_secret` `:492`, diversify `:528-548`) | FIPS 186-4/SP 800-56A for keygen/sign/ECDH; existing `ccec.h`. **Key diversification has no public specification** | Keygen/sign/verify/ECDH can be adapted to our `ccec` API. Diversify functions cannot be invented; list them as blocked |
| `ccmode_factory.h` | `corecryptoSymmetricBridge.h:36`; `corecryptoSymmetricBridge.c:71` `ccmodeList` | NIST SP 800-38A (ECB/CBC/CFB/CFB8/OFB/CTR), SP 800-38C (CCM), IEEE 1619 (XTS) | Done (Group B) |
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
  RFC 5652 §6.3: the encrypt entry points ADD the padding. The
  `ccpkcs7_encrypt_pad` callback passes the unpadded remainder, 0 to
  `block_size - 1` bytes, and expects one full block out, so the functions
  encrypt every complete block and then a padded final block (`pad` bytes of
  value `pad`, 1..`block_size`; a whole-block multiple adds a full pad block).
  The final-block copy is wiped after use. The decrypt entry points take whole
  ciphertext blocks and return `nbytes - pad`, the plaintext length of the
  whole input (0 when the padding is malformed, with the output wiped). The
  kernel's CBC callback writes the updated chaining value back through its
  `iv` argument; the padding helpers hand it a local copy so the caller's
  `const void *iv` is unchanged.
- `ccrc4_eay` — `corecryptoSymmetricBridge.c:37,40`; adapter over existing
  `ccrc4()` with the caller's three-argument `init`. `ccrc4_ctx` is declared
  as an incomplete struct in `ccrc4.h` so the bridge header compiles.
- `CCAES_KEY_SIZE_128/192/256` — `CommonCMAC.c:41` and other callers; added
  to `ccaes.h` though the 2026-12-22 request did not list them.
- `ccgcm_set_iv_legacy()` — `corecryptoSymmetricBridge.c:406`. Done (Group B): as
  `ccgcm_set_iv`, and an empty IV is accepted, which SP 800-38D does not allow
  and `CCRegression/CommonCrypto/CommonCryptoSymGCM.c` has a vector for.
- Group C, done: `ccdh_gp.h` for `CommonDH.c`; `ccec_priv.h` and `cch2c.h` for
  `CommonECCryptor.c`, without the `ccec_diversify_*` calls; `ccrsa_priv.h` for
  `CommonRSACryptor.c`; `ccz.h` for `CommonBigNum.c`; `ccrng_system.h`; the checksum
  `ccdes_cbc_cksum()`, `ccchacha20()` and an `oid` in every digest's descriptor, without
  which a PKCS #1 v1.5 signature names no digest. Every published source except
  `CommonCollabKeyGen.c` compiles and links, and `Tests/host/libcommonCrypto` runs Apple's
  own tests and ours over all of it.

## Symmetric modes

`ccmodeList` names, for each direction, nine modes of AES, six each of DES, 3DES,
CAST, RC2 and Blowfish, and RC4 behind the OFB entry. What each does where the
standards or the callers leave a choice, and what settled it:

| Subject | Behaviour | Settled by |
|---|---|---|
| Block size reported | The cipher's for ECB, CBC and XTS; 1 for the rest, which then take any length in any pieces | `CommonCryptor.c`, `ccIsStreaming` |
| CFB | Full-block feedback, 16 or 8 bytes; a short last block is the head of a whole one | SP 800-38A section 6.3; CCRegression |
| CTR counter | Big-endian, the last 64 bits of the block, wraps without a carry | `CommonCryptoSymCTR.c` vector for AES; for 8-byte blocks it is the whole block (`commoncrypto/modes:ctr-wrap-des`, macOS 26.3) |
| CTR options | `kCCModeOptionCTR_BE` changes nothing | `CommonCryptor.h`; `commoncrypto/modes:ctr-no-option-aes`, macOS 26.3 |
| CCM | Nonce 7 to 13 bytes, tag 4 to 16 and even, associated data below 2^64 with all three length forms; declared lengths have to be kept or there is no tag | SP 800-38C appendix A |
| GCM IV | Any length from 1 byte; empty through the legacy call | SP 800-38D; `CommonCryptoSymGCM.c` |
| GCM IVs made here (`ccgcm_inc_iv`) | One more than the last, 4 fixed bytes and a 64-bit counter; refused without `ccgcm_init_with_iv` and once the counter is used up | xnu `esp_rijndael.c`; RFC 4106; SP 800-38D section 8.2.1 |
| GCM tag | Compared in constant time; `CCERR_INTEGRITY` when it does not match. `CCCryptorGCMFinal` hides that and reports every other failure (R154 asks macOS) | `CommonCryptorGCM.c`, `CCCryptorGCMFinal` |
| XTS | Ciphertext stealing from 17 bytes up; shorter than a block is not touched | IEEE 1619 section 5.3 |
| XTS, equal keys | Reported, and the context works | `CommonCryptor.c`, `ccInitCryptor` |
| CBC with stealing | CS3, always swapped; one block alone is plain CBC | RFC 3962 section 5; `CommonCryptoCTSPadding.c` |
| RC2 | Effective key bits are eight times the key's length | `CommonCryptoSymRC2.c` |
| RC4 | Keys of 1 byte up; the schedule reads 256 bytes of a longer one | the algorithm; `CommonCryptor.h` allows 512; `commoncrypto/modes:key-512-rc4`, macOS 26.3 |
| DES weak keys, 3DES equal keys | Accepted | `CommonCryptor.c` ignores the error either way; `commoncrypto/modes:equal-keys-3des`, macOS 26.3 |
| Wrong key length | An error from setup; -4310 (`kCCKeySizeError`) for AES | SP 800-38A; RFC 2144; RFC 2268; `commoncrypto/modes:key-17-aes`, macOS 26.3 |
| A message that ends inside a block, no padding | CFB, CFB8, OFB and CTR give every byte; CBC ends with -4303 (`kCCAlignmentError`) after the whole blocks | `commoncrypto/modes:cbc-partial-aes`, `cfb-pieces-aes`, macOS 26.3 |

AES has no secret-dependent branch or index. CAST, RC2, Blowfish and RC4 are
defined by tables indexed with secret bytes, and are written that way.

A decryption that fails its tag through the one-shot calls leaves no plaintext.
Through the streaming calls the caller already holds it, which is the published
interface.

`Tests/host/libcc_kext_symmetric` proves the table: published vectors, 7009
messages whose answers PyCryptodome computed and OpenSSL confirmed where it has
the mode (`answers.py`; it has no CTR over the 8-byte ciphers and no CFB8 over
CAST, RC2 and Blowfish), and Apple's own CCRegression programs.

### Answers only a Mac has

Request R16 in `Tests/probes/REQUESTS.md` ran on macOS 26.3 (25D125), arm64 and x86_64
under Rosetta, which agree. Our library prints the same 43 lines, and
`Tests/host/libcommonCrypto/run.sh` holds it to them. The same on 26.5 is not verified.

Request R50 ran there too, on 2026-12-31. The two architectures agree in all but the
checksum below. `run.sh` holds our library to the 82 lines that do not depend on the keys
of a run (`publickey-macos-26.3.txt`); 26.5 is not verified.

| # | Source |
|---|---|
| O1 | probe `Tests/probes/commoncrypto/modes`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt` |
| O2 | probe `Tests/probes/commoncrypto/publickey`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261231T112923Z-Mac15,6-25D125-disk.txt` |

| Subject | macOS, and so we | Settled by |
|---|---|---|
| Division and remainder by zero | `kCCSuccess`, result 0 | O2 `divide-by-zero`, `modulo-zero` |
| Power modulo zero, one or an even number | `kCCParamError`, result 0 | O2 `power-zero`, `power-one`, `power-even` |
| Text of a number, read | Empty and a sign alone refused (`kCCDecodeError`); one `-` or `+` in front; either case; leading zeros; `-0` is 0; no spaces, no `0x` | O2 `number-text` |
| Text of a number, written | Upper-case hexadecimal, no leading zeros | O2 `number-text` |
| DH public value | Always 192 bytes | O2 `dh-public` |
| DH peer value 0 or 1 | -3 and the room left as it was: the import takes it, the computation refuses it | O2 `dh-peer` |
| EC key components | No leading zero bytes, in the private one either | O2 `ec-components` |
| Compact export of any key | Accepted, and it reads back | O2 `ec-compact` |
| RSA private exponent | Modulo lcm(p-1, q-1) | O2 `rsa-exponent` |
| `CCRSACryptorCrypt` with a larger buffer | Accepted, length set to the modulus | O2 `rsa-crypt` |
| `CCRSACryptorDecrypt` with a padding it does not know | `kCCSuccess` and no output, as published | O2 `rsa-decrypt-padding` |
| Import of SubjectPublicKeyInfo and PKCS #8 | The first is read, the second is not | O2 `rsa-containers` |
| Primes that do not make the modulus | Accepted, the modulus given is not looked at | O2 `rsa-from-data` |
| Primes that are none | Accepted. The key gives no result with us: the private operation checks it | O2 `rsa-from-data` |
| RSA key sizes made | 512, 1023 and 1025 bits as well; 8192 is `kCCParamError`, 0 is `kCCDecodeError` | O2 `rsa-generate` |
| RSA exponents 0 to 3 and 65536 | `kCCDecodeError` | O2 `rsa-generate` |
| DES checksum of part of a block | Padded with zeros | O2 `checksum` |
| The library's version | 65535.0.0 | O2 `library-version` |

One answer is not copied. With a key not of 8 bytes the checksum on macOS differs between
arm64 and x86_64 for the same input, so it is not a function of what the caller gives and may
come from memory next to it. Ours is 0 and reads nothing.

Request R51 asks what R50 left open. Until it has run these are our own choice:

| Subject | What we do (pending-probe) | Check |
|---|---|---|
| `CCBigNumCreateRandom` | At most `top` bits; `kCCParamError` when `bottom` is above `top` or below 0. R50 stopped at its alarm there: the published loop has no end for such a request, and we do not copy that | `number-random` |
| `CCBigNumMulMod` and `CCBigNumModI` by zero, and whether a result is set to 0 or was 0 before | As a division: `kCCSuccess`, set to 0 | `no-answer` |
| Remainder modulo a negative number | `kCCParamError`, result left alone | `no-answer` |
| DH peer value `p - 1`; `p` and above | -3; -2 | `dh-edge` |
| Public RSA key with an even modulus | Refused | `rsa-modulus` |
| Primes of unequal length | Refused from 8 bits on: `CommonRSA.c` has a pair 1 bit apart that is right, and one 8 bits apart that is not | `rsa-lengths` |
| Smallest RSA key made | 512 bits | `rsa-size` |

## Public keys

What the published callers and tests fix, read from them before any code was written:

| Subject | Behaviour | Settled by |
|---|---|---|
| `ccrsa_ctx_n`, `CCZP_N` | Assignable; the caller sets the capacity before an import or a make | `CommonRSACryptor.c`; xnu `corecrypto_rsa.c` |
| `ccrsa_import_priv_n`, `ccrsa_import_pub_n` | Limbs of the modulus, 0 when it is not such a key; no upper limit, since an 8192-bit key has to fail as `kCCMemoryFailure` | `CommonRSA.c` in CCRegression |
| Bytes after an RSA public key | Accepted | the AirTunes key in the same file has two |
| `p < q` | Accepted and exchanged; `CCRSAGetCRTComponents` refuses `p <= q` | the same file; `CommonRSACryptor.c` |
| Equal primes, a wrong length, a missing part | Refused | the same file |
| EC hash length | Any; the leftmost bits of a long one | `CommonEC.c` signs 16 bytes; FIPS 186-5 6.4.1 |
| EC signature that does not verify | No error and `valid = false` | `CommonEC.c` |
| Point off the curve, scalar out of range | `kCCInvalidKey` | `CommonEC.c` |
| Compact EC key | The x coordinate, 32 bytes for P-256 | `CommonEC.c`; draft-jivsov-ecc-compact |
| DH shared secret | No leading zero bytes | `CommonDH.c` |
| Text of a number | No leading zeros; its test has decimal digits only, so the case of the letters is O2's | `CommonBigNum.c` in CCRegression |
| `ccz_cmp` | -1, 0 or 1 | the same file |

## Undefined by public material (not invented)

1. **`ccckg2` / `CommonCollabKeyGen.c`** — the commitment/share protocol has
   no RFC, FIPS or NIST publication. It blocks `CommonCollabKeyGen.c` and the
   `CCKDF`/collab key-gen public API.
2. **EC key diversification** (`CCECCryptorTwinDiversifyEntropySize`,
   `CCECCryptorTwinDiversifyKey`, `ccec_diversify_key_*`) — the transform
   that maps entropy to a diversified scalar has no public specification.
   It blocks the TwinDiversify entry points and nothing else.
   Correction (2026-12-30): the published `CommonECCryptor.h` does define the
   transform. It stays out until the owner decides (ADR-354).
3. **`cc_absolute_time` on non-Android platforms** — no target-value is
   defined; Darwin callers use `mach_absolute_time` directly.

## Design

### Context and constraints

`Libraries/libcommonCrypto/lib` is the published CommonCrypto surface. Its
callers include `<corecrypto/*.h>` headers that are not part of the published
SDK, and they call both missing headers and missing entry points. The build
must link against our own corecrypto (`Kernel/libcc_kext`) for x86_64 and
arm64 macOS.

Constraints that shape the design:

- No Apple corecrypto source or header may be read or used. Names and
  signatures come only from our callers; results are defined by FIPS, NIST
  SP 800, RFC and SEC documents, and by Apple's published CCRegression
  answers where those exist.
- Results that no public document defines are not implemented.
- Secret data: no secret-dependent branch, index or division; wipe after use.
- xnu is not edited, so what `g_crypto_funcs` hands it must have the shape its
  published callers use.

### Options considered

| Option | Pros | Cons | Verdict |
|---|---|---|---|
| A. Compatibility layer inside `Kernel/libcc_kext` (new headers, wrapper C file) | Small, reversible, testable per function | A layer over the mode structs would cost a call and a copied context each time, and be a second definition | **Chosen** for the functions |
| B. Give the mode structs the shape the published callers use, once, for kernel and userland | The bridge and xnu compile unchanged; one definition; no adapter call | Every user in our tree moves with it | **Chosen** for the modes (ADR-341) |
| C. Rewrite CommonCrypto callers against our kernel API | No compatibility layer | Wide, hides missing semantics, rewrites published code | Rejected |
| D. Wait until every header and function exists, then build the dylib | One big change | Nothing testable until the end; blocked functions hold up the rest | Rejected |

### Chosen design (container view)

```mermaid
flowchart LR
  subgraph Userland
    CC["libcommonCrypto<br/>(CommonCryptor, CommonKeyDerivation, CommonCMAC, ...)"]
    DYL["libcommonCrypto.dylib<br/>(reexported by libSystem)"]
  end
  subgraph libcc_kext
    Compat["src/compat/commoncrypto_compat.c<br/>Group A wrappers + private headers"]
    Modes["src/modes: AES, ECB/CBC/CTR, XTS,<br/>ChaCha20-Poly1305 <br/>CFB, CFB8, OFB, CCM"]
    MAC["src/mac: HMAC, CMAC"]
    KDF["src/kdf: PBKDF2, NIST KDF"]
    Cipher["src/cipher: RC4"]
    Num["Group C: ccz/DH/EC/RSA/h2c adapters"]
  end
  CC --> DYL
  DYL --> Compat
  DYL --> Modes
  DYL --> MAC
  DYL --> KDF
  DYL --> Cipher
  DYL --> Num
  Compat --> Modes
  Compat --> MAC
  Compat --> KDF
  Compat --> Cipher
```

Group A adds `commoncrypto_compat.c` and private headers (`ccwrap_priv.h`,
`ccchacha20poly1305_priv.h`) plus declarations added to existing headers
(`cc_priv.h`, `ccaes.h`, `ccpad.h`, `ccpbkdf2.h`, `ccnistkdf.h`, `cccmac.h`,
`ccrc4.h`). Each wrapper is a thin, self-contained function over an existing
corecrypto primitive, so a failure is local to one entry point.

Data flow for the corrected KDF (`ccnistkdf_ctr_hmac_fixed`):
`fixed` buffer -> for each block i: HMAC(key, be32(i) || fixed) -> truncate to
the requested length -> wipe HMAC state. No `[L]` trailer, matching all 50
published answers.

### Failure modes

- Wrong or short buffers: the wrapper rejects them before touching the
  primitive (size helpers `ccwrap_wrapped_size` / `ccwrap_unwrapped_size`).
- Key wrap on unaligned lengths: only RFC 3394-aligned lengths are defined;
  others return an error rather than a guess.
- Padding helpers receive `const void *iv`; the CBC callback's chaining-value
  write-back goes to a local copy so the caller's IV is unchanged. PKCS #7
  encryption adds the pad block itself and wipes its copy of the final block;
  decryption returns the whole-input plaintext length and wipes the output
  when the padding is malformed.
- Undefined results (`ccckg2`, EC key diversification, `cc_absolute_time` on
  Darwin): left unimplemented and documented with what they block.

### Phased delivery and rollback

- Group A (this PR): `cc_priv.h` error/load additions, ChaCha20-Poly1305
  private aliases, PBKDF2 and SP 800-108 fixed-input wrappers, CMAC one-shot
  alias, key-wrap private API, PKCS#7 and XTS padding helpers, RC4-EAY
  descriptor, all with host tests and official/RFC vectors. Rollback: revert
  the single commit; no existing kernel interface changed.
- Group B (done): the mode structures in the published callers' shape, CFB, CFB8,
  OFB and CTR for every block cipher, streaming CCM, and `ccmode_factory.h`.
  Rollback: revert; the bridge has no user yet, but the kernel faults listed in
  ADR-341 come back with it.
- Group C (done): the `ccz` allocating big-number class over `ccn`, DH, EC, RSA and
  hash-to-curve; then `libcommonCrypto.dylib` for x86_64 and arm64, reexported by libSystem
  (`Docs/spec/libcommonCrypto-exports.md`), and `/bin/commoncrypto` in the image that
  `Tests/boot/smoke-userland.sh` boots on both.
- Blocked permanently until a public specification exists: `ccckg2`,
  `CCECCryptorTwinDiversify*`.

### Riskiest assumption to prove first

That the existing AES-ECB mode and expanded-key context give the exact key
wrap CommonCrypto expects. Group A tests RFC 3394 vectors against
that path before any adapter work is started.
