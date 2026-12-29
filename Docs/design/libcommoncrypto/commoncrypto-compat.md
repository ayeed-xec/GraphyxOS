<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcommonCrypto on corecrypto — design

Decision record: ADR-340 in [Docs/DECISIONS.md](../../DECISIONS.md).
Per-header and per-function detail: [Docs/spec/commoncrypto.md](../../spec/commoncrypto.md).

## Context and constraints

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
- `src/arch`, SHA-512 and GCM belong to another session and are not edited.
- Existing kernel entry points must keep their signatures.

## Options considered

| Option | Pros | Cons | Verdict |
|---|---|---|---|
| A. Compatibility layer inside `Kernel/libcc_kext` (new headers, wrapper C file), kernel API untouched | Small, reversible, testable per function, no kernel ABI change | Bridge/mode-layout mismatch must be adapted later | **Chosen** |
| B. Change the kernel API to Apple's shapes (`ccc_*`, mode structs) | CommonCrypto calls compile unchanged | Breaks kernel callers and collides with GCM/AES work owned elsewhere | Rejected |
| C. Rewrite CommonCrypto callers against our kernel API | No compatibility layer | Wide, hides missing semantics, rewrites published code | Rejected |
| D. Wait until every header and function exists, then build the dylib | One big change | Nothing testable until the end; blocked functions hold up the rest | Rejected |

## Chosen design (container view)

```mermaid
flowchart LR
  subgraph Userland
    CC["libcommonCrypto<br/>(CommonCryptor, CommonKeyDerivation, CommonCMAC, ...)"]
    DYL["libcommonCrypto.dylib<br/>(Group C: install name, reexported by libSystem)"]
  end
  subgraph libcc_kext
    Compat["src/compat/commoncrypto_compat.c<br/>Group A wrappers + private headers"]
    Modes["src/modes: AES, ECB/CBC/CTR, XTS,<br/>ChaCha20-Poly1305 (Group B: CFB/OFB/CCM)"]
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

## Failure modes

- Wrong or short buffers: the wrapper rejects them before touching the
  primitive (size helpers `ccwrap_wrapped_size` / `ccwrap_unwrapped_size`).
- Key wrap on unaligned lengths: only RFC 3394-aligned lengths are defined;
  others return an error rather than a guess.
- Padding helpers receive `const void *iv`; the CBC callback's chaining-value
  write-back goes to a local copy so the caller's IV is unchanged.
- Mode-layout mismatch with `corecryptoSymmetricBridge.c`: deferred to Group B
  as an adapter, not a kernel struct change.
- Undefined results (`ccckg2`, EC key diversification, `cc_absolute_time` on
  Darwin): left unimplemented and documented with what they block.

## Phased delivery and rollback

- Group A (this PR): private headers and small wrappers, with host tests and
  official/RFC vectors. Rollback: revert the single commit; no existing
  kernel interface changed.
- Group B: mode-layout adapter, CFB/CFB8/OFB/CCM, `ccmode_factory.h`.
  Rollback: the adapter sits beside the existing mode structs and can be
  removed without touching them.
- Group C: `ccz`, DH, EC, RSA, hash-to-curve, then the dylib build with install
  name and versions, reexport by libSystem, and the userland boot test.
- Blocked permanently until a public spec exists: `ccckg2`,
  `CCECCryptorTwinDiversify*`.

## Riskiest assumption to prove first

That the existing AES-ECB mode and expanded-key context give the exact key
wrap CommonCrypto expects. Group A tests RFC 3394 and RFC 5649 vectors against
that path before any adapter work is started.
