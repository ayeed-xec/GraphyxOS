<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Spec: Security.framework

**Status: design, nothing built.** `Manifests/Security/manifest.toml` says `incomplete` with
`sources = []`. This page says what macOS does, what the published source needs, and in which order
it can be built. The decisions are proposed as ADR-520 to ADR-526; the owner has not accepted them.

Certificate parsing and trust come first. The keychain comes later and gets its own design.

One rule governs everything here: **a function that is not built is absent** from the library, its
export list and its headers, and is listed as missing. No function returns success, an empty answer
or "trusted" because the part behind it does not exist.

## Sources

| Id | Source |
|---|---|
| S1 | `Frameworks/Security`: published Security-61901.120.67, APSL-2.0, pruned (ADR-17, 24, 42, 49, 161) |
| S2 | `RESULTS_FILE`: probes R74 to R77 on macOS **26.3** (25D125), arm64 native and x86_64 under Rosetta |
| S3 | Public headers of the 26.5 SDK, for names, documented behaviour and error numbers |
| S4 | RFC 5280 (certificates and paths), RFC 6125 (host names), RFC 6960 (OCSP), RFC 8017 (RSA), RFC 5480 (EC keys), X.690 (DER) |
| S5 | Security-58286.41.2, the last published release that contains the libDER implementation |
| S6 | security_certificates-55349.120.10, Apple's published root list |
| S7 | `Docs/spec/commoncrypto.md` and `Kernel/libcc_kext`: our own cryptography |
| S8 | `Docs/spec/libxpc.md`, `launchd.md`, `entitlements.md`, `libsystem_sandbox.md`, `network.md` |

A fact marked **M** was measured and names its request and check line in S2. A fact marked **P** was
read in the published source. Everything else is a decision or an assumption and says so.

**S2 is macOS 26.3, not the 26.5 target.** The library measured is 61901.80.25 (M R74 `library`); our
source is 61901.120.67. Tag 61901.80.25 is published too, so a difference can be looked up: 538 of the
files present in both differ, among them `SecCertificate.c`, `SecPolicyServer.c` and `SecTrustServer.c`.
Every M line is to be repeated on 26.5 before it becomes a parity claim. The x86_64 lines come from
Rosetta on Apple silicon and settle nothing about an Intel Mac.

## What macOS does

### Library (R74)

| Fact | Check line |
|---|---|
| Version 61901.80.25, compatibility 1.0.0. The 26.5 SDK stub says 61901.120.67 | `library`, `sdk` |
| 4578 exports on arm64, 4576 on x86_64, none re-exported | `export-total` |
| 1912 of them are named in a public header (word match, so an upper bound) | `export-total` |
| 6 names are in the library but not in the stub; 19 the other way round (21 on x86_64), none public | `not-in-stub`, `stub-only` |
| 26 linked libraries; Foundation is linked upward | `link` |
| 102 Objective-C classes, none Swift; the public headers declare no class | `class-count` |
| Services: trustd (user `_trustd`), trustd.agent, trustdFileHelper, securityd, secd, authhost and others | `service` |

Which function talks to which service was not measured.

### Certificates and policies (R76)

- Bytes after a certificate are accepted and dropped. Non-minimal, indefinite, short or huge lengths,
  a wrong tag and cut data give NULL (`malformed`).
- An explicit version of 0, 3 or 255 gives NULL. Zero and negative serials and a changed signature are
  accepted: creating a certificate checks its form, not its truth (`malformed`).
- The normalised name keeps case and double spaces (`normalized`). The serial keeps its leading zero
  byte (`fields`).
- Two certificates from the same data are equal and have the same hash (`equal`).
- In `SecCertificateCopyValues` the entry `IPADDRESSES` holds the DNS names (`value case=rich`). This
  looks like a defect; compare with 26.5 before copying it.
- The SSL server policy asks for RSA of at least 2048 bits and EC of at least 256, refuses MD2, MD4,
  MD5 and SHA-1, and limits validity: 825 days (71283600 s with one hour of slack) for other anchors
  from 2019-06-30 23:00 UTC; for system anchors 825 days from 2018-03-01 and 398 days (34387200 s) from
  2020-09-01 (`policy-description case=ssl-server`). These are the rules the policy states; no chain
  was refused to prove them.

### Trust (R77): accepted chains only

- 22 of 22 chains gave result 4 (unspecified, meaning trusted). Order, duplicates and an unrelated
  certificate make no difference (`evaluate`).
- If an intermediate is an anchor, the chain ends there (`evaluate`).
- `SecTrustGetTrustResult` evaluates by itself when nothing did so before (`evaluate … implicit=`).
- With the basic X.509 policy, network fetch is **not** allowed by default
  (`setting case=network-default`, value 0). P: `SecPolicyCreateBasicX509` sets this; the SSL policy
  does not, so its default is "allowed". The SSL default was not measured.
- Exceptions are a property list with a SHA-1 digest per certificate; once set the result is 1
  (`exceptions`).
- The asynchronous call runs its block on the given queue after returning (`async`). Eight threads
  work on one trust object and on eight separate ones (`threads`).

Not measured: every refused chain. See [open question 1](#open-questions).

### Keys (R75)

- There are **two implementations** behind one type. `SecKeyCreateWithData`, and
  `SecKeyCreateRandomKey` with `kSecUseDataProtectionKeychain`, give the modern one.
  `SecKeyCreateRandomKey` without it gives the older CDSA one, with other limits, block sizes and
  attributes (`random-key`, `random-attribute`).
- The older path **ends the process with signal 11** when no size is given (`random-key path=default`).
- Two keys from the same data are equal but have different hashes (`equal`), which breaks the rule of
  CFEqual and CFHash.
- Every modern key says `perm=true`, although nothing was stored (`attribute`).
- RSA import is lenient (a trailing byte and a damaged prime pass), EC import is strict (`create`).
- Errors: -50 bad parameter, -67808 bad signature, -26275 other curve, -4300 NULL random buffer.

## What our source needs

### How this was checked

- **Include tracing.** A script followed every `#include` and `#import` of the files below through the
  whole repository and listed headers that exist nowhere in it. It ignores `#if`, so it can name a
  header that a macOS build does not reach.
- **Build files.** The published tree has no Xcode project, only six `.xcconfig` files. Apple's list of
  files per target is therefore not published; our list has to be made and reviewed.
- **Syntax check.** `clang -fsyntax-only` against the host's public SDK, the framework's own headers
  and `Kernel/libcc_kext/include`, with Apple's internal availability macros defined empty.

**Nothing in `Frameworks/Security` has been built.** In that check all 17 main certificate, policy, trust
and key files stop at a missing header (exit 1). Seven stop at `CoreFoundation/CFRuntime.h`, five at
`Security/SecAppleCorporateAnchors.h`, and one each at `os/log_private.h`,
`CommonCrypto/CommonRandomSPI.h` and `sys/codesign.h`. Those five headers are in our tree and were only
not on the search path, so they say nothing against our own build. The last two files stop at headers
that are really missing: `SecCertificatePath.h` and `featureflags/featureflags.h`. A compiler stops at
the first missing header, so the tracing, not this check, gives the complete list.

### Headers that are nowhere in the tree

| Part | Missing header | Needed by | What to do |
|---|---|---|---|
| Certificate | `CoreTrust/CTCompress.h` | `SecCertificate.c` (two compression functions) | leave both functions out |
| Certificate | `CoreFoundation/CFXPCBridge.h` | `SecCertificate.c`, `ipc/securityd_client.h` | CF-to-XPC conversion belongs to CoreFoundation; needed from S5 |
| Certificate | `SecCertificatePath.h` | `SecCertificatePath.c` | do not build the file; nothing here needs it |
| Certificate, policy, keys | `Security/SecAsn1Types.h` | `SecFramework.h`, `SecKeyPriv.h`, `SecSignatureVerificationSupport.h` | pruned for its licence; see below |
| Policy | `MobileGestalt.h` | `SecPolicy.c` (release type) | patch: GRAPHYX has no such release type |
| Trust, keys | `os/activity.h` | `SecTrust.c`, `SecTrustStore.c`, `SecKey.m` | leave tracing out by patch |
| Keys | `corecrypto/ccrsa_priv.h` | `SecRSAKey.c`, `SecKeyAdaptors.m` | CommonCrypto Group C |
| Keys | `corecrypto/ccder_decode_eckey.h` | `SecECKey.m` | our own corecrypto |
| Shared | `AppleKeyStore/libaks.h`, `MobileKeyBag/MobileKeyBag.h`, `AppleKeyStoreDefs.h`, `libaks_acl_cf_keys.h` | `SecAKSWrappers.h`, `SecKeybagSupport.h` | hardware key store: cut the include from the trust files |
| Shared | `Foundation/NSXPCConnection.h` | `ipc/securityd_client.h` | only for Objective-C clients of secd; cut |
| Evaluator | `featureflags/featureflags.h` | six files, e.g. `SecTrustServer.c`, `SecPolicyServer.c` | patch each flag to a fixed, listed value |
| Evaluator | `dispatch/private.h` | `SecTrustServer.c` | the header is in `Libraries/libdispatch/private`; only the install path is missing |
| Evaluator | `sqlite3.h` | `SecDb.h`; `SecTrustStoreServer.c`, `SecCAIssuerCache.c`, `SecRevocationDb.c` | needs SQLite, not in the tree; see S6 and S8 |
| trustd | CFNetwork headers | `SecCAIssuerRequest.m`, `SecRevocationNetworking.m`, `TrustURLSessionCache.m` | S8 |
| trustd | MobileAsset, MobileKeyBag, MobileGestalt | `OTATrustUtilities.m`, `OTAAutoAssetClient.m`, `trustdVariants.m` | Apple's update service: never built |
| trustd | `Network/Network.h`, `CFHostPriv.h` | `md.m` | not built |
| trustd | `login/SessionAgentStatusCom.h` | `trustd.c` | cut by patch |

For the later parts the main gaps are:

- **secd** (data protection keychain): AppleKeyStore, LocalAuthentication, `ACMLib.h`,
  SecurityFoundation (`SecDbKeychainItemV7.m`), UserManagement, SQLite.
- **securityd** (file keychain): `SecurityTokend/SecTokend.h` (`token.cpp`), `corecrypto/ccmode_siv.h`
  (`kcdatabase.cpp`), and MIG output that we can generate.
- **Code signing**: CoreEntitlements, `libamfi-interface.h`, CoreServices private headers, `rootless.h`.
- **Authorization**: OpenDirectory, LocalAuthentication, DiskManagement, EndpointSecurity, SQLite.
- **CMS and S/MIME**: the sources are gone from the tree; they carried GPL and MPL terms.
- **Secure Transport**: `tls_*.h` from coreTLS, published by Apple separately and not vendored.

### The pruned ASN.1 types

`SecAsn1Types.h` came from Mozilla's NSS and was removed with the rest of `security_asn1`
([licences](#licences)). The trust files use it for two things: the pair "algorithm identifier and
parameters", and the templates that decode an OCSP answer. The pair is replaced by libDER's own
`DERAlgorithmId`, which the certificate code already uses. OCSP decoding is rewritten on libDER in S8.
No NSS header or template is brought back or retyped.

### libDER

The certificate code stands on **libDER**, Apple's small DER reader. Its 11 headers are in
`Kernel/xnu/EXTERNAL_HEADERS/libDER`. Its implementation is **not in the tree**, not in release
61901.120.67, and not published as a project of its own. It was last published in S5.

| Check | Result |
|---|---|
| Licence of every S5 libDER source and header | APSL-2.0 |
| The six S5 sources compiled alone with `-Wall -Wextra`, arm64 and x86_64 | exit 0, no warning |
| The same sources against the newer xnu headers | five of six exit 0; `oids.c` fails, it wants `oidsPriv.h` |
| libDER functions used by our certificate, policy, trust and key files | 25, of which 6 are not in S5 |
| Object identifiers used | 127, of which 55 are not in S5 |

The six: `DERDecodeSequenceWithBlock`, `DERDecodeSequenceContentWithBlock`,
`DERParseSequenceContentToObject`, `DEREncodeSequenceFromObject`,
`DERLengthOfEncodedSequenceFromObject`, `DEROidCompare`. The published headers declare them.

Compiling proves that the declarations fit. It does not prove that code published in
February 2018 behaves like the version in macOS 26.

### Cryptography

Our cryptography is `Kernel/libcc_kext`. Apple's corecrypto is never opened.

| Need | State today |
|---|---|
| SHA-1, SHA-2 | present |
| ECDSA verify, P-256, P-384, P-521 | present, in our own calling shape |
| RSA verify PKCS#1 v1.5 | present, but **only with SHA-1 and SHA-256** (`rsa.c`) |
| RSA verify PSS | present, with the same two hashes |
| RSA size | at most **4096 bits**; the published `SecRSAKey.c` allows 8192 |
| Generic `ccec_*`, `ccrsa_*`, `ccz_*`, `ccdh_*` names that Security calls | absent: CommonCrypto Group C |
| RSA encryption, OAEP, RSA key generation; P-192 and P-224 | not found in our headers |

**The hash gap blocks trust.** Certificates signed by RSA with SHA-384 or SHA-512 are in everyday use,
and without them a correct chain would be refused. The files for certificates, policy and trust
need only eight corecrypto names, seven of them in `SecSignatureVerificationSupport.c`:
`ccder_decode_sequence_tl`, `ccder_decode_tl`, `ccder_encode_constructed_tl`, `ccder_sizeof`,
`ccder_sizeof_integer`, `ccec_cp_256`, `ccec_cp_n`. The key files need about 80. The three missing
private headers named in `commoncrypto.md` (`ccec_priv.h`, `ccrsa_priv.h`, `ccz.h`) are the same blockers.

### Services

| Service | Needed for | Without it |
|---|---|---|
| none | certificate parsing, names, dates, policies as objects, digests, random bytes, keys that are not stored | these work alone |
| **trustd** | `SecTrustEvaluateWithError` and everything that gives a trust result | those functions are absent |
| trustdFileHelper | moving trust files to their protected place | not needed in S5; revisit with S6 |
| **secd** | data protection keychain, `SecItem*`, access groups | absent |
| **securityd** | file keychains, `SecKeychain*`, the older keys' storage | absent |
| authd, security agent | `Authorization*`, password windows | absent |
| CloudKeychain, Octagon, stasher | iCloud keychain | never planned here |

trustd needs launchd to own its Mach service (`Docs/spec/launchd.md` L2a, not finished) and a named
listener from libxpc (`xpc_connection_create_mach_service` exists; the subset is experimental).

## Design

### Context and constraints

- Use the published source. Changes go to `Manifests/Security/patches`; `Frameworks/Security` is not edited.
- Certificates come from the network. All of their bytes are hostile.
- CFNetwork will ask "is this server who it claims to be". A wrong "yes" is worse than no answer.
- Each step must be useful and testable without the next.

### Options considered

**Base of the code**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. Published source, chosen file by file | Same behaviour and error numbers as macOS; reviewed for years | Patches for missing parts | **Chosen** (ADR-520) |
| B. Our own implementation | No missing parts | About 25,000 lines of security code to get right again; behaviour drifts | Rejected |
| C. Another project's library behind Apple's names | Ready path builder | Other rules and errors; a second set of cryptography, against ADR-12 | Rejected |
| D. Whole framework at once | One export list | Blocked by keychain, hardware and account parts | Rejected |

**libDER**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. Vendor S5's libDER, add the six functions and 55 identifiers | Apple's code; compiles today | Old; the additions are ours | **Chosen** (ADR-521), if the fuzzing in S1 holds |
| B. Write it new from the published headers | Small, BSD, bounds checked our way | Edge cases of DER are where parsers differ | Fallback if A fails |
| C. Put our `cck_der_*` reader under libDER's names | Exists | Other model; an adapter for every template | Rejected |

**Where trust is evaluated**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. In trustd | One place for anchors, caches and revocation; hostile data away from the program's own memory; as on macOS (P) | Needs launchd, XPC and a sandbox | **Chosen** (ADR-522) |
| B. In the calling process | Works now | Every program carries the engine and its faults; a program could change its own anchors; must be undone later | Rejected as a product |
| C. In process now, trustd later | Early result | Two security models; the first one stays | Rejected |

The published code has a seam between client and engine: `TRUSTD_XPC` in `ipc/securityd_client.h`
calls a function table when one is installed and XPC otherwise. Our host tests use that seam to run the
engine in the test process. The released framework never installs the table, and a test checks that.

**Keys**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. Only the modern implementation | One key type; no CDSA; no crash without a size | Differs from macOS for `SecKeyCreateRandomKey` without the data protection option | **Chosen** (ADR-525), owner to confirm |
| B. Both, as on macOS | Full parity | CDSA, its plug-in and securityd for a deprecated path | Later, with the file keychain, if ever |

### Chosen design (container view)

```mermaid
flowchart LR
  App["Program or CFNetwork"] --> Sec
  subgraph Sec["Security.framework"]
    Cert["SecCertificate, SecPolicy"]
    Key["SecKey (modern)"]
    Trust["SecTrust client"]
  end
  Trust -- "XPC: certificates, policies, date" --> D
  subgraph D["trustd, user _trustd"]
    Engine["path builder, policy checks"]
    Rev["revocation (S8)"]
  end
  Roots[("root store, read only (S6)")] --> Engine
  Cert --> DER["libDER"]
  Engine --> DER
  Cert --> CC["libcommonCrypto, libcorecrypto"]
  Key --> CC
  Engine --> CC
  Rev --> Net["CFNetwork"]
```

Flow of one evaluation: the program gives certificates, policies, optional anchors and an optional
date. The client encodes them and sends one request. trustd parses everything again and believes nothing
the client computed. It builds candidate paths, checks signatures and policies, and returns the chain,
the result and the details. The client stores them in the trust object.

If trustd cannot be reached or breaks off, the result is an error and never "trusted". P: the published
builder tries at most 100 chains of at most 15 certificates and stops at the first accepted one.

### Hostile certificates

- **Bounds.** Every length is checked against what is left before use; subtraction, never addition that
  can wrap. libDER works on pointer and length and does not allocate; no recursion follows the input.
- **Size limits.** The published engine has the chain limits above and no limit we found on the size of
  one certificate or on the number of names. We set limits at the XPC boundary: total request, one
  certificate, and number of certificates. The numbers come from measuring real chains in S4 with a wide
  margin and are recorded as a difference from macOS.
- **Work limits.** Name constraints cost names times constraints, and policy mapping can grow
  exponentially. The published `policygraph.m` addresses the second. Both get a test with the worst input
  that fits the size limit and a time limit on it.
- **Strictness.** Follow the measured results: indefinite and non-minimal lengths are refused, trailing
  bytes are dropped. A reader that accepts more than macOS could show a user another name than the one
  that was signed.
- **Fuzzing** is a deliverable of S1, S2 and S4, not a later task.

### Time

- The date is the caller's if set, otherwise the clock, read once per evaluation (P:
  `SecTrustGetVerifyTime`). A test always sets it.
- A wrong clock gives "expired" or "not yet valid". We report that and never widen the window: accepting
  an expired certificate is not a remedy for a bad clock.
- P: `TRUST_TIME_LEEWAY` is 4500 s. It widens the dates of OCSP answers and limits how long a result may
  be reused. We found no use that widens a certificate's own dates.
- Dates before 1970, after 2049 (the change from UTCTime to GeneralizedTime) and leap days are tests.

### Revocation

Until S8 nothing checks revocation. That must be visible:

- `SecPolicyCreateRevocation` is absent until S8. A program that demands a check cannot link, which is
  better than believing it got one. `SecPolicyCreateWithProperties` with the revocation identifier gives
  NULL, as it does for an identifier it does not know (M R76 `policy-from-identifier`).
- S3: on macOS revocation is a best attempt, and an unreachable server is not fatal unless
  `kSecRevocationRequirePositiveResponse` is set. So we expect an ordinary evaluation to give the result
  macOS gives without network; this is an assumption until measured.
- S8 adds OCSP first. Apple's "Valid" database is a service of Apple's; GRAPHYX does not contact it.
- OCSP tells the responder which site a person visits, and is often sent unencrypted. Whether it is on by
  default is a decision for the owner, taken with S8.

### Secrets

Trust handles only public data, so the rules below concern keys (S7).

- Private operations run in constant time. That is libcc_kext's duty; `Tests/host/libcc_kext_ct` measures
  it statistically and does not prove it. Every private operation S7 uses must have an entry there.
- P: the key files wipe their RSA and EC contexts with `cc_clear`. `SecDH.c` line 200 uses plain `bzero`,
  which a compiler may drop; a patch changes it. A private key's exported data is a CFData that nobody
  wipes. This is also so on macOS and will be documented.
- A failed RSA decryption with PKCS#1 v1.5 must not tell why. P: `SecKeyAdaptors.m` uses a decoder that
  returns random-looking data instead. S7 does not ship that algorithm without an equal decoder.
- Descriptions of private keys print no key material (M R75 `key`); a test keeps it so.

### Sandbox, entitlements and users

- P: trustd enters the sandbox profile `com.apple.trustd` and **exits if that fails**. Our
  `libsystem_sandbox` always reports failure, because there is no sandbox in the kernel yet (ADR-149). So
  an unchanged trustd ends at once. We do not make the call pretend to succeed.
  [Open question 5](#open-questions) decides between waiting and running without it.
- trustd runs as its own user `_trustd`, not as root, in either case. The agent runs as the user.
- P: changing anchors or exceptions in trustd needs an entitlement. Only our signer grants entitlements
  (ADR-381). trustd reads the caller's from the kernel through its audit token, never from the message.
- If the entitlement cannot be read, the answer is "no".

### Exports, headers, version

- Location and layout follow ADR-304. Version 61901.120.67 and compatibility 1.0.0, from the 26.5 stub.
- The export list is generated from what is built and compared with the 26.5 stub. The missing names are
  a file in the build, not a remark in a text.
- A public header is installed only when all of its functions exist. A header with a missing function is
  installed without that function's declaration, by patch, so that a program fails to compile rather than
  to run.
- The framework links nothing upward to Foundation until a built file needs it.

## Licences

| Part | Licence | Verdict |
|---|---|---|
| Security-61901.120.67 as pruned | APSL-2.0, with BSD and similar files | allowed |
| libDER from S5 | APSL-2.0 | allowed |
| New files and patches of ours | BSD-2-Clause; a patch keeps the file's licence | allowed |
| `security_asn1`, `security_smime` | offered under MPL, GPL or LGPL | prohibited, already removed |
| SQLite | public domain | allowed; not in the tree |
| coreTLS | not checked | check before use |
| **S6, Apple's root list** | **no licence file**; scripts say "All rights reserved" | not usable without the owner's decision |
| Mozilla's `certdata.txt` | MPL-2.0 | prohibited by our policy |

### Root store

A root store is a list of who may vouch for every web site. It is a policy, not only a file.

| Option | For | Against |
|---|---|---|
| A. Take S6 | Same trust as macOS; also has the constraints on single roots | No licence. A certificate may be free to copy, the selection and its data may not be |
| B. Our own list: each root fetched from its operator, with fingerprint, source and reason | Clean origin; we can explain every entry | Work, and permanent care: a distrusted root must go quickly |
| C. No store until one is decided | Nothing wrong can be trusted | Only anchors given by the program work; no public web site does |

**Recommended: C now, then B** (ADR-523). Comparing only the fingerprints of S6 with ours
would help review B; whether even that comparison is acceptable is part of the owner's
decision. Without a store trustd has an empty set of system anchors, and a public chain is reported as
**not trusted**, which is true.

## Dependencies

| Needed | For | State |
|---|---|---|
| CoreFoundation | all | built; the runtime header is in the tree |
| libDER | S1 on | to be vendored |
| CommonCrypto dylib, Group C | S3 (public half), S7 (private half) | not started |
| RSA with SHA-384 and SHA-512; 8192 bits | S3 | absent; request to the owner of libcc_kext |
| Foundation (F1b) | `policygraph.m`, `SecKey.m`, `SecAnchorCache.m` | F1b in work |
| launchd L2a, libxpc named services, CF-to-XPC conversion | S5 | in work; the conversion is absent |
| Entitlement reader for a peer | S5 | see `entitlements.md` |
| SQLite | trust settings, caches | absent; own decision |
| CFNetwork | S8 | in design |

## Phases

One pull request each. No phase starts before what it needs is on main.

| Phase | Content | Needs | Proves | Rollback |
|---|---|---|---|---|
| **S1** libDER | Vendored implementation, the six functions, 55 identifiers, fuzzer | nothing | The reader is safe and agrees with the published headers | Revert; nothing links it |
| **S2** Certificates | Framework with `SecCertificate` reading functions, `SecPolicy` objects, `SecRandomCopyBytes`, error texts; export and missing lists | S1, CommonCrypto digests and random | R76 line by line, without `SecCertificateCopyKey` | Revert; the framework goes away |
| **S3** Signatures | Public `SecKey` from data and from a certificate; verification | Group C public half, SHA-384/512 with RSA | R75 verify lines; published vectors | Revert; S2 stands |
| **S4** Engine | Path builder and policy checks as a library, used by host tests only | S3, Foundation F1b | Accepted chains of R77; RFC 5280 and published tests for refused ones | Revert; nothing shipped uses it |
| **S5** trustd | Service, XPC protocol, `SecTrust` client | S4, launchd L2a, libxpc, question 5 | Trust with the program's own anchors on a booted system, both processors | Remove job and client functions; S2 and S3 stand |
| **S6** Root store | List, origin record, build into a read-only resource | S5, question 2 | Public chains verify at a fixed date | Replace by the empty store; public chains are refused |
| **S7** Modern keys | Create, sign, decrypt, exchange, without storage | Group C private half, question 4 | R75 | Revert; public keys stand |
| **S8** Revocation | OCSP on libDER, cache, network limits | CFNetwork, S5, SQLite or another cache | Good, revoked, unknown, stale and absent answers from a server of our own | Switch the check off and remove `SecPolicyCreateRevocation` |
| **S9** Keychain | Design only | S5, S7 | — | — |

S1 can begin at once. S2 needs only parts that are close. Group C is on the critical path of
everything after S2.

Not planned: iCloud keychain, Octagon, escrow, tokens, Apple's update service for trust data.
Separate designs, not started: code signing, Authorization, CMS, Secure Transport.

## Tests

Expected values are measured, taken from a standard, or marked as an assumption.

| Kind | What |
|---|---|
| Comparison | The same source, compiled against Apple's framework on the Mac and against ours, output compared line by line: parsing (S2), verification (S3), accepted chains (S5). The probes of R74 to R77 are that source |
| Vectors | RFC and NIST vectors for signatures and paths; the published `tests/TrustTests` data after a licence check per file. They use XCTest classes, so the data is reused and the runner is ours |
| Refused chains | One chain per rule of RFC 5280, made by a script in the test. "Refused" is asserted from the standard; the exact error number is an **assumption** from `SecPolicyChecks.list` until question 1 is settled |
| Fuzzing | libFuzzer with ASan and UBSan: DER reader, certificate, one whole path with several certificates, XPC request. Seeds are generated, none private. S1 and S2 each need a recorded run of at least 24 hours without a finding, plus a short run in CI |
| Differential | Certificates changed at random: accept or reject compared with the Mac's `SecCertificateCreateWithData`, which touches no keychain |
| Memory | Allocation failure at every allocation in turn; leaks |
| Threads | One object on eight threads and one per thread, with TSan; trustd stopped in the middle of a request |
| Protocol | Requests cut short, with wrong types, too large, from a caller without the entitlement |
| Boot | A small program in the userland image on x86_64 and arm64 |
| Absence | Every name on the missing list is not exported; no in-process engine in the released framework |

Mac comparisons set their own anchors, a fixed date and no network. They read, write and search no
keychain and do not evaluate a chain that can be refused, unless question 1 allows it.

## Speed

There are **no baselines yet**; none was measured and none is invented here. The first step of each phase
is the measurement on the Mac with the same source, compiled the same way, median of many runs with the
spread given.

| Operation | Goal against Apple on the same Mac | Note |
|---|---|---|
| Create a certificate from 1 to 2 KB | not slower | S2 |
| Read all common fields | not slower | S2 |
| One RSA-2048 and one P-256 verification | not slower; reported separately | time belongs to libcc_kext, not to us |
| Evaluate a chain of three, engine alone | recorded, no goal | Apple's includes XPC, ours on the host does not, so a ratio would mislead |
| Evaluate a chain of three through trustd | goal set in S5 | only fair on real hardware |

An emulator gives instruction counts, not times. The worst inputs from "work limits" get a hard upper
limit in CI.

## Failure modes

| Failure | Effect | Handling |
|---|---|---|
| trustd absent or stopped | No evaluation | Error; never "trusted"; the client does not evaluate itself |
| Root store damaged | No system anchors | Loaded as a whole or not at all, logged; public chains refused |
| Crafted certificate crashes the engine | trustd restarts | The caller gets an error; its own process is unharmed. The client still parses for reading functions, hence S2's fuzzing |
| Very expensive chain | trustd busy | Work limits; one request cannot block the others for good |
| Wrong clock | Valid sites refused | Correct error; no widening |
| Our verification accepts a bad signature | Total loss of trust | Vectors with every byte of a signature changed; second reviewer for S3 |

## Riskiest assumption to prove first

That the published libDER of 2018, with six functions of ours, reads certificates as macOS 26 does and
survives hostile input. S1 proves the second part with fuzzing, S2 the first with the differential test.
If it fails, ADR-521 falls back to our own reader and nothing after S1 has been built on sand.

## Open questions

1. **Refused chains.** They were not measured, because a refused chain can make trustd search the user's
   keychains (P: `SecTrustServer.c`; S3: the text for `SecTrustSetKeychains`). Unknown are result, error
   number and text for: wrong host; common name only or no alternative name; expired; not yet valid;
   missing intermediate; wrong key usage or extended key usage; intermediate that is no CA; path length;
   name constraints; SHA-1 or RSA-1024 in a chain; unknown critical extension; untrusted self-signed
   leaf; more than 825 or 398 days. The owner chooses:
   - (a) allow one non-public call, `SecTrustSetKeychainsAllowed(false)`, in a probe;
   - (b) allow trustd's search of the keychains;
   - (c) measure on a Mac or an account whose keychains are empty.
2. **Root store.** Origin and licence: A, B or C above, and who removes a distrusted root, how fast.
3. **libDER.** Is vendoring from a second, older Security release acceptable?
4. **Keys.** (a) May `SecKeyCreateRandomKey` give a modern key where macOS gives a CDSA one? Until that is
   answered, the function is absent. (b) Equal keys with unequal hashes: copy, or correct and record the
   difference? Recommended: correct, after a check on 26.5. (c) `perm=true` on a key that is not
   stored: copy?
5. **trustd without a sandbox.** Wait for the kernel sandbox, which holds up S5, or run as `_trustd`
   without one, recorded as a known weakness and removed once the sandbox exists? Recommended: wait,
   unless CFNetwork's TLS is needed earlier.
6. **SQLite.** Trust settings and caches use it. Vendor it as a component of its own, or leave stored
   trust settings out?
7. **Repeat on 26.5**, above all `IPADDRESSES`, the hashes of equal keys and the SSL policy's limits.
8. **An Intel Mac** for any x86_64 claim about macOS.
