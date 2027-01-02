<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Spec: Security.framework

**Status: S1 and S2 are built.** The framework has certificates and their values, six policies, random bytes
and the error texts ([exports](../../Manifests/Security/exports.txt),
[missing](../../Manifests/Security/missing.txt)). A second person checked the S2 inventory. The certificates
were fuzzed for 24.2 process-hours with ASan and UBSan, in six runs that each took the corpus of earlier ones
(a restart of the machine cut two of them short, and the first ran before the last of the reading functions were
in the target): 102.9 million inputs, no finding. CoreFoundation's text conversion then changed (patch 0018), and
1.3 process-hours on that build, 6.7 million inputs, found nothing. This page says what macOS does, what the published source needs, and in which order it can be built. The
decisions are ADR-520 to ADR-527, ADR-690 to ADR-696, and ADR-640 to ADR-648 for the cryptography. On
2026-12-31 the owner accepted 521, 523, 525 and item 5 of 522, and on 2027-01-01 the rest of ADR-520 to
ADR-527.

Certificate parsing and trust come first. The keychain comes later and gets its own design.

One rule governs everything here: **a function that is not built is absent** from the library, its
export list and its headers, and is listed as missing. No function returns success, an empty answer
or "trusted" because the part behind it does not exist.

Long tables are in [Security-inventory.md](Security-inventory.md).

## Sources

| Id | Source |
|---|---|
| D1 | `Frameworks/Security`: published Security-61901.120.67, APSL-2.0, pruned (ADR-17, 24, 42, 49, 161) |
| D2 | `20261230T184848Z-Mac15,6-25D125-disk.txt`: probes R74 to R77 on macOS **26.3** (25D125), arm64 native and x86_64 under Rosetta |
| D3 | Public headers of the 26.5 SDK, for names, documented behaviour and error numbers |
| D4 | RFC 5280 (certificates and paths), RFC 6125 (host names), RFC 6960 (OCSP), RFC 8017 (RSA), RFC 5480 (EC keys), X.690 (DER) |
| D5 | Security-58286.41.2, the last published release that contains the libDER implementation |
| D6 | security_certificates-55349.120.10, Apple's published root list |
| D7 | `Docs/spec/commoncrypto.md` and `Kernel/libcc_kext`: our own cryptography |
| D8 | `Docs/spec/libxpc.md`, `launchd.md`, `entitlements.md`, `libsystem_sandbox.md`, `network.md` |

A fact marked **M** was measured and names its request and check line in D2. A fact marked **P** was
read in the published source; file names without a path are in `trust/trustd` or `OSX/sec/Security`.
Everything else is a decision or an assumption and says so. **D1 to D8 are sources, S1 to S9 are the
[phases](#phases).**

**D2 is macOS 26.3, not the 26.5 target.** The library measured is 61901.80.25 (M R74 `library`); our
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

- Bytes after a certificate are accepted and dropped. Cut data and a wrong outer tag give NULL. So do
  four changes to the length of the **outermost** SEQUENCE: a leading zero byte, the indefinite form, a
  value one too small and values far too large (`malformed`). Lengths inside the certificate, and a long
  form used where the short one would do, were not tried. See [open question 9](#open-questions).
- An explicit version of 0, 3 or 255 gives NULL. Zero and negative serials and a changed signature are
  accepted: creating a certificate checks its form, not its truth (`malformed`).
- The normalised name keeps case and double spaces (`normalized`). The serial keeps its leading zero
  byte (`fields`).
- Two certificates from the same data are equal and have the same hash (`equal`).
- In `SecCertificateCopyValues` the entry `IPADDRESSES` holds the DNS names (`value case=rich`). This
  looks like a defect; ours does the same, until it has been compared with 26.5.
- The SSL server policy asks for RSA of at least 2048 bits and EC of at least 256, refuses MD2, MD4,
  MD5 and SHA-1, and limits validity: 825 days (71283600 s with one hour of slack) for other anchors
  from 2019-06-30 23:00 UTC; for system anchors 825 days from 2018-03-01 and 398 days (34387200 s) from
  2020-09-01 (`policy-description case=ssl-server`).
- The same policy also demands Certificate Transparency for system anchors (`SystemTrustedCTRequired`)
  and a look-up of the leaf's key in two lists of distrusted keys (`BlackListedLeaf`,
  `GrayListedLeaf`). These need data that we do not have; see [trust data](#trust-data).
- These are the rules the policy states; no chain was refused to prove them.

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

Not measured: refused chains. One did happen by accident: a draft of the probe evaluated a chain without its
anchor and got result 5 (recoverable failure), once, on arm64. That line is not in D2 and proves nothing about
the reasons for a refusal. See [open question 1](#open-questions).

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

## Rules that hold for every path

Two reviews in a row found new ways to the same few mistakes. So the design does not rely on a list of known
cases. These rules decide every case, also one that nobody has found yet.

| | Rule | How it is enforced |
|---|---|---|
| a | **Positive lists.** trustd accepts listed operations, request keys, policy options (name and type) and constraint keys. Everything else is an error | One decoder with one table per list; a test sends every other name and every wrong type |
| b | **A verdict comes from trustd, in this session.** Only an answer that this process received from trustd can set a trusted result. The client by itself can set only a failure. Loaded data sets nothing | One function in the client writes a trusted result; a test forges each stored form |
| c | **Something absent never removes a requirement.** A check that cannot run is an error: no data, no key, no digest, no memory, wrong type | The inventory lists every place where the source goes on after a failure; each has a test |
| d | **No silent setter.** If we do not have the effect, the function is absent or returns a documented error | [Table of setters](Security-inventory.md#setters); a test per row |
| e | **All compiled-in trust is on one list.** Every certificate, key and hash in the source, with what happens to it | [The list](Security-inventory.md#compiled-in-certificates-keys-and-hashes); a search for the bytes in every built file |

**Entry conditions.** Before a phase starts, the part of the source inventory that it needs is complete, checked
by a second person and committed with the first patch:

| Phase | Needs complete |
|---|---|
| S2 | Compiled-in certificates, keys and hashes, and the policy setters, for the files S2 builds |
| S4a | The keys, types and values allowed in a root's constraint |
| S4b | Every class, for every file of the engine and trustd |

The [inventory page](Security-inventory.md) is the beginning and names the files that nobody has read in full.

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
| Certificate | `CoreFoundation/CFXPCBridge.h` | `SecCertificate.c` lines 44, 7251, 7289; `ipc/securityd_client.h` | S2 leaves out the functions that use it, see [phases](#phases); the conversion belongs to CoreFoundation and is needed from S5a |
| Certificate | `SecCertificatePath.h` | `SecCertificatePath.c` | do not build the file; nothing here needs it |
| Certificate, policy, keys | `Security/SecAsn1Types.h` | `SecFramework.h`, `SecKeyPriv.h`, `SecSignatureVerificationSupport.h` and more | pruned for its licence; see below |
| Policy | `MobileGestalt.h` | `SecPolicy.c` (release type) | patch: GRAPHYX has no such release type |
| Trust, keys | `os/activity.h` | `SecTrust.c`, `SecTrustStore.c`, `SecKey.m` | leave tracing out by patch |
| Shared | `AppleKeyStore/libaks.h`, `MobileKeyBag/MobileKeyBag.h`, `AppleKeyStoreDefs.h`, `libaks_acl_cf_keys.h` | `SecAKSWrappers.h`, `SecKeybagSupport.h` | hardware key store: cut the include from the trust files |
| Shared | `Foundation/NSXPCConnection.h` | `ipc/securityd_client.h` | only for Objective-C clients of secd; cut |
| Evaluator | `featureflags/featureflags.h` | six files, e.g. `SecTrustServer.c`, `SecPolicyServer.c` | patch each flag to its [listed value](Security-inventory.md#feature-flags) |
| Evaluator | `dispatch/private.h` | `SecTrustServer.c` | the header is in `Libraries/libdispatch/private`; only the install path is missing |
| Evaluator, trustd | `sqlite3.h` | `utilities/SecDb.h`, reached from `SecTrustServer.c` line 37 through `SecPinningDb.h`, and from `trustd.c` line 49; also `SecItemInternal.h`, `SecPinningDb.m`, `SecTrustStoreServer.c`, `SecOCSPCache.c`, `SecCAIssuerCache.c`, `SecRevocationDb.c` | cut before S4b, see [without SQLite](#without-sqlite) |
| trustd | CFNetwork headers | `SecCAIssuerRequest.m`, `SecRevocationNetworking.m`, `TrustURLSessionCache.m` | S8 |
| trustd | MobileAsset, MobileKeyBag, MobileGestalt | `OTATrustUtilities.m`, `OTAAutoAssetClient.m`, `trustdVariants.m` | Apple's update service: never built. The engine calls into the first file throughout; see [trust data](#trust-data) |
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

`SecAsn1Types.h` came from Mozilla's NSS and was removed for its [licence](#licences), with the other
files that carried NSS terms. The removal is partial: 38 files that build on it are still in
`OSX/include/security_asn1` and cannot compile. None of them is used. Every place in the files we want
that includes one:

| File, line | Includes | What happens |
|---|---|---|
| `SecFramework.h` 36, `SecSignatureVerificationSupport.h` 12, `SecKeyPriv.h` | `SecAsn1Types.h` | the pair "algorithm and parameters" becomes libDER's `DERAlgorithmId`, which the certificate code already uses |
| `SecKey.m` 60, 61 | `SecAsn1Coder.h`, `oidsalg.h` | cut; identifiers come from libDER |
| `SecPolicyServer.c` 48 to 51 | `SecAsn1Coder.h`, `ocspTemplates.h`, `oidsalg.h`, `oidsocsp.h` | cut in S4b |
| `SecDigest.c` 34 | `SecAsn1Coder.h` | needed in S2, because `SecCertificate.c` hashes through it; the function that takes an NSS algorithm (line 74 on) moves to libDER identifiers |
| `CertificateTransparency.m` 29, 30 | `SecAsn1Coder.h`, `oidsalg.h` | file not built until the CT decision in S6 |
| `SecOCSPResponse.c` 37 to 40, `SecOCSPResponse.h` 33, 38 | coder and OCSP templates | rewritten on libDER in S8; not built before |

`SecCMS.c`, `SecCertificateRequest.c`, `SecCertificateRequest.m` and `p12import.c` include them too and
are not built. No NSS header or template is brought back or retyped.

### libDER

The certificate code stands on **libDER**, Apple's small DER reader. Its 11 headers are in
`Kernel/xnu/EXTERNAL_HEADERS/libDER`. Its implementation is not in release
61901.120.67 and not published as a project of its own. It was last published in D5, from where it is in
`Libraries/libDER` with five patches (ADR-690).

| Check | Result |
|---|---|
| Licence of every D5 libDER source and header | APSL-2.0 |
| The six D5 sources compiled alone with `-Wall -Wextra`, arm64 and x86_64 | exit 0, no warning |
| The same sources against the newer xnu headers | five of six exit 0; `oids.c` fails, it wants `oidsPriv.h` |
| libDER functions used by our certificate, policy, trust and key files | 25, of which 5 are not in D5 |
| Object identifiers declared by the headers | 173, of which 40 are not in D5 (counted from the object file; ADR-690) |

The five: `DERDecodeSequenceWithBlock`, `DERDecodeSequenceContentWithBlock`,
`DERParseSequenceContentToObject`, `DEREncodeSequenceFromObject` and
`DERLengthOfEncodedSequenceFromObject`. The published headers declare them. `DEROidCompare` is in D5
(`oids.c` line 841) but returns `bool`; the newer header says `DERBool`, so a patch changes it.

**Two weaknesses.** The identifiers of P-384 and P-521 were wrong in D5 (ADR-690). And `DER_Decode.c`
(lines 145 and 241) refuses a length that starts with a zero byte but accepted the long form where the short
one is required, such as `81 05` for five. X.690 section 10.1 forbids that. Our patch refuses it everywhere; see [strictness](#hostile-certificates).

Compiling proves that the declarations fit. It does not prove that code published in
February 2018 behaves like the version in macOS 26.

### Cryptography

Our cryptography is `Kernel/libcc_kext`, in user space `libcorecrypto`. Apple's corecrypto is never opened.
The list comes from the published files of S1 to S3 and S7; `forge test libcc_kext_security` compares it with
our headers and names what else stops each file. The decisions are ADR-640 to ADR-648.

| File | corecrypto it calls | State before ADR-640 |
|---|---|---|
| `SecCertificate.c`, `SecDigest.c`, `SecKey.m`, `SecCFAllocator.c`, `SecCFCCWrappers.c`, `SecCertificateSource.c` | digests, `cc_clear`, `ccrng` | present |
| `SecSignatureVerificationSupport.c` | `ccder_decode_tl`, `ccder_decode_sequence_tl`, `ccder_sizeof`, `ccder_sizeof_integer`, `ccder_encode_constructed_tl`, `ccder_encode_integer`, the tags; `ccec_cp_256`, `ccec_cp_n` | `ccder_*` absent |
| `SecCoreCrypto.c` | `ccder_encode_tl`, `ccder_encode_body`, `CCDER_BOOLEAN` | absent |
| `SecRSAKey.c` | `ccrsa_*` import, export, generation and the raw operations | present, up to 4096 bits instead of 8192 |
| `SecKeyAdaptors.m`, signatures | `ccrsa_emsa_pkcs1v15_encode`, `_verify`, `ccrsa_emsa_pss_encode`, `_decode`, `ccder_decode_seqii` | absent |
| `SecKeyAdaptors.m`, encryption | `ccrsa_oaep_encode`, `_decode`, `ccrsa_eme_pkcs1v15_encode`, `_decode`, `_decode_safe`, `cccbc_one_shot`; `ccgcm_one_shot`, `ccansikdf_x963` | the first six absent |
| `SecECKey.m`, keys | `ccec_import_pub`, `ccec_export_pub`, `ccec_export_pub_size`, `ccec_ctx_pub`, `ccec_ctx_size`, `ccec_curve_for_length_lookup`, `ccec_generate_key_fips`, `ccec_der_import_priv`, `ccec_der_import_priv_keytype`, `ccoid_t`, `ccoid_equal`, `CC_EC_OID_*`, the header `ccder_decode_eckey.h` | absent |
| `SecECKey.m`, OpenPGP | `ccec_rfc6637_wrap_key`, `_unwrap_key`, `_wrap_key_size` and their six descriptions | absent |

**RSA with SHA-384 and SHA-512 works** since CommonCrypto Group C, for PKCS#1 v1.5 and PSS; an earlier
version of this page said otherwise. The condition of ADR-525 is proven by `libcc_kext_rsa_openssl` for whole
signatures and by `libcc_kext_pad_openssl` for the padding steps that `SecKeyAdaptors.m` calls: both run
SHA-1, SHA-256, SHA-384 and SHA-512 with OpenSSL on the other side, also at 8192 bits.

**What stays absent.** The compact form of the RFC 6637 wrap (ADR-643). The keychain and SOS files of S9 use
more names: other `ccder_*` types, `ccwrap_*` descriptions and SIV; they are not part of this list.

**What an import accepts.** R75 shows that macOS makes an RSA key from a file with a damaged prime. Ours
refuses it: every number of a private key must belong to the others. A byte after the key is accepted by both.

**Faults in the published callers**, for the phase that builds them:

| Place | Fault | Phase |
|---|---|---|
| `SecKeyAdaptors.m` 1093 to 1101 | the number of blocks to decrypt comes from the length of the **key**, not of the data: 32 bytes are read and written however short the message is, and the result of the call is ignored | S7: check the length or leave the algorithm out |
| `SecKeyAdaptors.m` 568 | reads one byte before it checks that the length is above zero | S3 |
| `SecECKey.m` 449 to 472 | the bytes form takes a private number without comparing it with the point; R75 shows that zero and numbers above the order pass. Our `ccec_sign` and `ccecdh_compute_shared_secret` refuse such a key when it is used | S7 |

### Services

| Service | Needed for | Without it |
|---|---|---|
| none | certificate parsing, names, dates, policies as objects, digests, random bytes, keys that are not stored | these work alone |
| **trustd** | `SecTrustEvaluateWithError` and everything that gives a trust result | those functions are absent |
| trustdFileHelper | moving trust files to their protected place | not needed in S5a to S5c; revisit with S6 |
| **secd** | data protection keychain, `SecItem*`, access groups | absent |
| **securityd** | file keychains, `SecKeychain*`, the older keys' storage | absent |
| authd, security agent | `Authorization*`, password windows | absent |
| CloudKeychain, Octagon, stasher | iCloud keychain | never planned here |

What trustd itself needs (S5a):

| Need | Where | State |
|---|---|---|
| Mach service owned by launchd | `launchd.md` L2a | not finished |
| Named listener | `xpc_connection_create_mach_service` in libxpc | exists; the subset is experimental |
| The caller's audit token | `xpc_dictionary_get_audit_token`, used by `sectask/SecTask.c` line 148 | absent from libxpc |
| The caller's entitlements | `SecTask.c`, system call `csops_audittoken` (170 in `syscalls.master`) | the call is in the kernel source; to be tested on our kernel with our signer (ADR-381) |
| Account `_trustd` | user database of the image | absent |
| Its temporary and cache directories, mode 0700 | `trustd.c` 1017 to 1035, `_set_user_dir_suffix` | to be created when the image is built or by dirhelper; trustd exits without them |
| CF-to-XPC conversion | `CFXPCBridge.h` | absent |

### Without SQLite

The engine reaches SQLite in the places below. All are stored state that no phase before S8 has. **SQLite
is therefore cut out in S4b, not added**, and each cut is a listed patch. Other cuts leave symbols open that
have nothing to do with SQLite; they are in the [symbol table](Security-inventory.md#symbols-that-a-cut-leaves-open).

| Cut | Place (P) | Effect on a result |
|---|---|---|
| Pinning database | `SecTrustServer.c` 37 and the look-up around 814 | No extra rules for named hosts. macOS can refuse a chain here that we accept. The database holds Apple's rules, not the program's own |
| Pins for "transparent connections" | `SecTrustServer.c` 759 to 787 | none without the pinning database |
| Stored user and administrator anchors | `kSecUserAnchorSource`, `SecCertificateSource.c` 830 to 853 | Fewer chains accepted. A stored "never trust this" cannot act either; the functions that store one are absent, so nobody is misled |
| CT exceptions, extra revocation rules | `SecPolicyServer.c` 2050, `SecCertificateServer.c` 1149 | none while CT and revocation are off |
| OCSP cache, revocation database | `SecPathBuilderCheckRevocation`, called in `SecTrustServer.c` 1181 and 1216; results read in `SecPolicyServer.c` 3592 to 3617 and 3767 to 3786 | No certificate is refused as revoked. The database also limits some authorities by date and name; that is lost too |
| Cache of fetched issuers | `SecCAIssuerCache.c` | none; fetching is off |
| Database set-up | `trustd.c` 49 and 1092 | none |

## Trust data

P: the engine asks one file, `OTATrustUtilities.m`, for everything that Apple updates between releases:
roots, distrusted keys, CT logs, pins and extended validation. We do not build that file. **Returning
"nothing" from its functions would be wrong**: the engine treats missing data as "no objection". Examples:
`SecPolicyServer.c` lines 1066, 1091, 2982 and 3023 skip the lists of distrusted keys, and line 2108 skips
the CT check when the log list has no recent date.

So we replace the file with one of ours. It reads a single resource, owned by root and read-only, with a
version and a digest. **If the resource is missing, damaged or of an unknown version, every evaluation
ends in an error**, also one with the program's own anchors. An empty list in a valid resource is
something else: it is a statement that we list nothing, and it is recorded as a difference from macOS.

**Constraints of a root.** P: bad constraints fail open in the published engine. A constraint without a
result, or with a wrong one, means "trusted root" (`SecPolicyServer.c` 3368 to 3376); one that is no
dictionary is skipped; no constraints at all mean "for everything" (1260 to 1263, 3409 to 3414); a NULL list
becomes an empty one (`SecCertificateServer.c` 229 to 234, 674 to 681); a purpose that is no string is dropped
(`SecCertificateSource.c` 323 to 328), and a root without purposes is unlimited on purpose (368). Our loader
**refuses the whole resource** if any root lacks a constraint, or has one with a missing result, a wrong type
or an unknown key. "Unrestricted" is a value that must be written out. The engine's own defaults are patched
to "not trusted" as well. Anchors that the program gives are unrestricted, as on macOS: it chose them.

**A missing digest.** P: the checks for distrusted keys are skipped when the digest of the key cannot be made
(`SecPolicyServer.c` 1074, 1100, 2995, 3036). By rule (c) that becomes an error.

**What trustd believes about its machine.** P: `trustdVariants.m` answers whether network, keychain, files and
updates exist, and some checks are off when the answer is "no". Our answers and the conditions we remove are
in [a table](Security-inventory.md#trustds-variants).

| Function | Ours before S6 | Ours from S6 |
|---|---|---|
| `SecOTAPKICopyCurrentOTAPKIRef` | the loaded resource; never NULL, a failed load has already stopped the request | same |
| `SecOTAPKICopyRevokedListSet`, `SecOTAPKICopyDistrustedList` | valid list, empty | our distrust list |
| `SecOTAPKICopyAnchorLookupTable`, `SecOTAPKIGetAnchorTable` | valid table, no roots | our root store |
| `SecOTAPKICopyConstrainedAnchorLookupTable`, `SecOTAPKICopyConstrainedAnchorData` | same | roots with their constraints |
| `SecOTAPKICopyEVPolicyToAnchorMapping` | empty: no chain is ever called "extended validation" | same, until someone needs it |
| `SecOTAPKIKillSwitchEnabled` | always "no": nothing can switch CT off | same |
| `SecOTAPKIAssetStalenessLessThanSeconds` | "yes", so no check is skipped for age | "yes" for a log list in its valid time, otherwise the load has failed |
| `SecOTAPKICopyTrustedCTLogs`, `SecOTAPKICopyNonTlsTrustedCTLogs` | valid list, empty: a check that needs a log fails | as the CT decision says |
| `SecOTAPKICreateTrustedCTLogsDictionaryFromArray` | not built; a request that brings its own logs is refused | as the CT decision says |
| `SecOTAPKICopyPinningList` and the functions of `SecPinningDb.m` | not built, their caller is cut | same |

**Anchors compiled into the program.** P: besides the root store there are other certificates in the source. The
most dangerous are six Apple roots in `OSX/utilities/SecAppleAnchor.c`. They reach the engine in several ways:
through the old source and through the newer anchor cache, as anchors trusted for every purpose, and as issuers
even when the caller asks for its own anchors only. In the **client**, `SecIsAppleTrustAnchor` and its relatives
fall back to them when trustd does not answer. Cutting one use at a time has failed twice, so **the data is
removed at its origin**: the file is not built, every user has to be patched before anything links, and the
client functions are on the missing list. The [list](Security-inventory.md#compiled-in-certificates-keys-and-hashes)
has the users and all other compiled-in certificates, some of which would otherwise ship in S2. The removal
stands (ADR-523). Policies for Apple's own services are absent.

P: `SecPolicyServer.c` also skips the expiry check for these certificates, for a list of "external" Apple
roots and for one compiled-in root of another company (`_ShouldSkipExpirationCheck`, lines 488 to 540).
That exception is removed: no certificate is exempt from its dates.

After S4b and S5c there is **no anchor except those the caller gives**. A test proves it by evaluating a
self-made chain without giving its root, and by searching the framework, trustd and the libraries in them for
the bytes of each removed certificate.

**Conditions before S6 may start**, because the first public root makes each of them matter:

1. a distrust list of our own, with an owner and a way to deliver a change quickly;
2. constraints per root (purposes, last accepted issue date), stored with the root and tested;
3. a recorded decision on CT, one of two: a log list of our own and the check enforced; or no CT, and then the
   SSL constructor no longer sets `SystemTrustedCTRequired` and trustd refuses that option like the other CT
   options. Either way rule (c) holds: no request asks for a check that is not made. The second is named as a
   difference from macOS.

### Checks that are off

Until the phase named, a chain that macOS would refuse for this reason is accepted by us:

| Check | macOS has it from | Ours |
|---|---|---|
| Revocation by OCSP, CRLite and Apple's "Valid" database | trustd's caches, network | S8, OCSP only |
| Apple's lists of distrusted keys | update service | our own list in S6 |
| Certificate Transparency for system anchors | log list | decision before S6, see condition 3; without system anchors it does not apply |
| Constraints on single system roots | root store | S6 |
| Pinning rules for named hosts | pinning database | not planned |
| Stored "never trust" settings | trust settings | absent with their functions |
| A distrusted key that belongs to the anchor itself | not on macOS either: `SecPolicyServer.c` 2982 to 3057 leave the anchor out | S6 checks the anchor too |

These also differ, but only make us refuse more: no Apple roots, no fetching of missing intermediates, no
search in keychains, no extended validation, and the size and work limits below.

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
| A. Vendor D5's libDER, add the five functions and the identifiers | Apple's code; compiles today | Old; the additions are ours | **Chosen** (ADR-521), if the fuzzing in S1 holds |
| B. Write it new from the published headers | Small, BSD, bounds checked our way | Edge cases of DER are where parsers differ | Fallback if A fails |
| C. Put our `cck_der_*` reader under libDER's names | Exists | Other model; an adapter for every template | Rejected |

**Where trust is evaluated**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. In trustd | One place for anchors, caches and revocation; the engine's faults stay out of the program; as on macOS (P) | Needs launchd, XPC and a sandbox | **Chosen** (ADR-522) |
| B. In the calling process | Works now | Every program carries the engine and its faults; no single place enforces stored settings and lists; must be undone later | Rejected as a product |
| C. In process now, trustd later | Early result | Two security models; the first one stays | Rejected |

**Two kinds of anchors.** A program may always give anchors for **its own** evaluation
(`SecTrustSetAnchorCertificates`). That needs no right and affects nobody else, in process or in trustd.
**Stored** settings change the result for other programs, so changing them needs an entitlement. P: of the
operations in `trustd.c` that change stored settings, `trust_reset_settings` asks for none (line 634). Ours
asks for the same entitlement as the others when stored settings are built.

**Which trustd.** P: `ipc/client.c` (lines 271 to 285 and 540 to 543) sends root and the login window to
`com.apple.trustd` and every ordinary program to `com.apple.trustd.agent`, which runs in the user's own
domain. That domain is launchd's L3, which comes after L2a. Until then our client always uses
`com.apple.trustd`. The result is the same, because before S8 there is no stored setting, keychain or cache
that differs between users. The price is that all users share one process, which the limits below must
carry. The agent comes with L3 and **before** the first setting that is kept per user.

**No evaluation in the program.** P: two things in the published framework break this rule.
`SecTrustEvaluateLeafOnly` (`SecTrust.c` line 2987) checks only the leaf, in the caller, and can answer
"trusted" without any chain; we leave it out. `gTrustd` is an exported, writable pointer to a table that
replaces trustd; any code in the process can set it. Our host tests build with that table. The released
framework is compiled without the variable and without the branches that read it (`securityd_client.h`
121, `SecCertificate.c` 7231, `SecTrust.c` 2704 and 2946, `SecTrustStore.c` 69 and 83). Both names are in
the 26.5 stub, so both stand on the missing list, and a test checks that the built file contains neither.
`SecAppleAnchor.c` 582 has another such branch; that file is not built.

**Keys**

| Option | For | Against | Verdict |
|---|---|---|---|
| A. Only the modern implementation | One key type; no CDSA; no crash without a size | Differs from macOS for `SecKeyCreateRandomKey` without the data protection option | **Chosen** (ADR-525) |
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
  subgraph D["trustd, user _trustd (one for all until launchd L3)"]
    Engine["path builder, policy checks"]
    Rev["revocation (S8)"]
  end
  Data[("trust data, read only: no roots before S6")] --> Engine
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

If trustd cannot be reached or breaks off, the result is an error and never "trusted". P: when trustd is not
available, the published client returns success with an invalid result and the leaf as the chain, for a system
that runs from a memory disk (`SecTrust.c` 1766 to 1783, and again in the asynchronous path). Ours returns the
error in both. P: the published server
answers an operation it does not know with an empty reply and no error, and the client reads a missing number
as 0. Ours puts an error in the reply, and the client treats a missing field as an error too.

trustd accepts only what is on its lists: [operations](Security-inventory.md#operations-of-trustd), of which two
are kept, [request keys](Security-inventory.md#keys-of-an-evaluation-request) and
[policy options](Security-inventory.md#policy-options) with their types. A request must have at least one
policy, and every policy must have the eleven basic options. P: the engine ignores a failure whose key the
policy does not name (`SecPolicyServer.c` 2750 to 2762), so an empty policy would accept an expired chain. The
client checks the same before it sends, but only the server's check counts. P: the published client calls
`SecTrustValidateInput` (`SecTrust.c` 1755, 1866) and ignores its answer, also when the policy is missing.

Certificates come only from the request, and from S6 from the root store. The sources that search keychains
(`SecItemCertificateSource`, `kSecLegacyCertificateSource`, `kSecLegacyAnchorSource`) are not compiled
until S9, and the one that fetches from the network (`kSecCAIssuerSource`) not until S8. A switch that is
off could be turned on by a request; code that is absent cannot. P: the published builder stops at the first
path that is accepted and has no weak hash. Its limits on length and number of paths are not real ones: the
first is used nowhere, the second can be exceeded. Ours are [exact](Security-inventory.md#limits).

**Every signature is verified, or there is no trust.** P: if the key of an issuer cannot be created,
`SecCertificatePathVCVerify` says "unknown" (`SecCertificateServer.c` 694 to 698) and the path is kept as a
partial one. The published engine refuses such a chain through its score (`SecTrustServer.c` 1015 to 1020, 1114
and 1171; `SecCertificateServer.c` 814 to 861) and, in addition, the weak-key check. Neither is an explicit rule,
so ours adds one: a signature that was not verified is an error before the result is set, whatever the score,
the policy and the exceptions. S3 removes key types, so the case is more common here. Tests: an anchor and an
intermediate with an unsupported key, each with a right and a wrong signature, with and without an exception.

### Stored results and exceptions

- **Loading a trust object.** P: `SecTrustDeserialize` and `SecTrustCreateFromPropertyListRepresentation`
  (`SecTrust.c` 3178 to 3300) copy result, chain, details, dates of validity and exceptions from the caller's
  data. `SecTrustIsTrustResultValid` (1635 to 1662) believes those dates, so the next evaluation answers
  "trusted" without asking trustd. Ours loads only the input: certificates, policies, anchors, "anchors only"
  and the date. The result is "invalid", and chain, details and info are empty. A policy, or an input we do
  not support (OCSP answers, SCTs, own logs, keychains), makes loading fail if it would not be accepted by
  trustd. Test: a forged "trusted" result with dates in the future, and one with a date far from the clock.
- **Exceptions are not loaded** with the object. The program gives them again with `SecTrustSetExceptions`,
  which checks the leaf and the epoch; the loading path does neither. This is a difference from macOS.
- **The asynchronous call must not lose them.** P: it copies the trust object through the same loading function
  (`SecTrust.c` 1810, 1811, called at 1858). Ours has a separate internal copy that keeps the exceptions and
  takes no data from outside. Test: the synchronous and the asynchronous call give the same result, chain and
  details, with and without exceptions.
- **Exceptions have a positive list** of [keys](Security-inventory.md#exceptions). P: a single dictionary without
  a digest applies to every certificate of the chain (`SecPolicyServer.c` 2600 to 2613). trustd accepts that form
  only for the four keys that `SecTrustSetOptions` writes.
- **The epoch of exceptions.** P: macOS counts how often a user has reset all exceptions, and an exception
  from an earlier count is invalid. The client treats 0 as "never reset" (2218), and an unknown operation, a
  machine without files and a missing field all give 0. In ours trustd keeps the operation and answers 0
  explicitly, which is true as long as nothing can reset them: `SecTrustIncrementExceptionResetCount` is
  absent. A reply without the number is an error and the exceptions are refused. When stored settings come, the
  count comes with them in a file, and a file that cannot be read is an error, not 0.

### Hostile certificates

- **Bounds.** Every length is checked against what is left before use; subtraction, never addition that
  can wrap. libDER works on pointer and length and does not allocate; no recursion follows the input.
- **Size limits.** We found no limit in the published engine on the size of one certificate or on the number
  of names. Ours are in [a table](Security-inventory.md#limits): request, certificates, anchors, policies,
  options, exceptions, SCTs, OCSP answers, depth of property lists, names, keys, length and number of paths.
  The final numbers come from measuring real chains in S4c with a wide margin and are recorded as a difference
  from macOS.
- **Work limits.** Name constraints cost names times constraints, and policy mapping can grow
  exponentially. The published `policygraph.m` addresses the second. Both get a test with the worst input
  that fits the size limit.
- **Name constraints we cannot read.** P: a constraint on a form of name that the engine does not support is
  ignored unless the extension is critical (`SecPolicyServer.c` 1432, 1459). By rule (c) ours refuses it in both
  cases. RFC 5280 wants the extension critical anyway; S4c counts how many real chains this costs.
- **Strictness.** A length must be in its only valid DER form at every level (X.690 section 10.1). That is
  stricter than D5 and perhaps stricter than macOS. Bytes after the certificate are dropped, as measured. If
  macOS turns out to accept other forms inside a certificate, the owner decides whether we follow; until
  then a refusal is the safe side.
- **Fuzzing** is part of S1, S2, S4c and S5a with the same bar for each, not a later task.

### Denial of service

One process answers for everyone, so one caller must not be able to stop it. The numbers are **starting
values, not measurements**; S4c and S5b measure and fix them.

| Mechanism | How it works | Start value | Test |
|---|---|---|---|
| Deadline per request | A monotonic end time is set on arrival. The path builder checks it before each new path, each signature and each step of the name and policy checks. When it has passed the request ends in an error | 5 s | worst input for each check; ends within the deadline plus one signature |
| Bounded single step | One signature cannot be interrupted, so key and exponent size are limited before it starts | with the size limits | largest allowed key |
| Limit per caller | Counted by process and by user from the audit token. Above it the answer is an error at once | 8 running, 32 waiting per process; twice that per user | one program floods, another still gets answers |
| Fair, bounded queue | A fixed number of workers takes requests from the callers in turn. A full queue answers with an error; it does not grow | one worker per processor, 256 waiting | memory stays flat under flood |
| Lost caller | A closed connection cancels its requests | — | caller killed in the middle |
| Repeated crash by one request | Before work starts, the digest of the request is written to a small file mapped by trustd, and removed after the answer. The mapping survives a crash. After a restart, a request whose digest is still there twice is refused until the next boot | 2 crashes | a build with a planted fault; the third attempt is refused, others work |
| Restart limit | launchd's own throttle delays the restart (`launchd.md`). Meanwhile callers get an error, not a hang | launchd's value | crash loop |

P: the published client sends an interrupted synchronous request up to four times (`ipc/client.c` lines 634
and 759), so one bad certificate could crash trustd four times. Ours sends a trust request once more at most.

### Time

- The date is the caller's if set, otherwise the clock, read once per evaluation (P:
  `SecTrustGetVerifyTime`). A test always sets it.
- A wrong clock gives "expired" or "not yet valid". We report that and never widen the window: accepting
  an expired certificate is not a remedy for a bad clock.
- P: `TRUST_TIME_LEEWAY` is 4500 s. It widens the dates of OCSP answers and limits how long a result may
  be reused. We found no use that widens a certificate's own dates.
- **A stored result must age.** P: `SecTrustIsTrustResultValid` (`SecTrust.c` line 1635) calls a result
  valid without end when the verify date is more than 4500 s from the clock. `SecTrustGetVerifyTime` stores
  the current time as that date at first use. So, by reading, an ordinary object kept for more than 75
  minutes would answer "trusted" from its first evaluation for as long as it lives, even after the
  certificate has expired. Ours evaluates again when a result is older than 4500 s on the monotonic clock,
  and takes the current time again if the caller gave no date. This is a difference from macOS; whether
  26.5 really behaves so can be measured with an accepted chain. Test in S5c with a clock the test controls.
- Dates before 1970, after 2049 (the change from UTCTime to GeneralizedTime) and leap days are tests.

### Revocation

Until S8 nothing checks revocation. That must be visible:

- `SecPolicyCreateRevocation` is absent. `SecPolicyCreateWithProperties` with the revocation identifier
  gives NULL, as for an identifier it does not know (M R76 `policy-from-identifier`).
- P: it is not the only way to ask. `SecPolicy.c` sets a revocation option in 34 lines, among them in
  `SecPolicyCreateApplePinned` (1952), `SecPolicyCreateAppleSSLPinned` (2052) and the two profile signing
  policies (2445, 2493). **Every constructor that sets one is absent until S8**, and a test goes through all
  policies we can create and finds none with such an option.
- P: `SecTrustSetOptions` with `kSecTrustOptionRequireRevPerCert` returns success and does nothing
  (`SecTrust.c` 2300 to 2306). Ours returns `errSecUnimplemented` for it, as for the three
  [other options](Security-inventory.md#setters) without effect. `SecTrustSetOCSPResponse` is absent until S8.
- **trustd refuses what it cannot honour.** The client may be old, changed or hostile, so the server checks
  too: a request with a revocation option, a CT demand that applies without system anchors, OCSP answers or
  its own log list ends in an error that names it. See the [lists](Security-inventory.md#policy-options).
- D3: on macOS revocation is a best attempt, and an unreachable server is not fatal unless
  `kSecRevocationRequirePositiveResponse` is set. So we expect an ordinary evaluation to give the result
  macOS gives without network; this is an assumption until measured.
- S8 adds OCSP first. Apple's "Valid" database is a service of Apple's; GRAPHYX does not contact it.
- OCSP tells the responder which site a person visits, and is often sent unencrypted. Whether it is on by
  default is a decision for the owner, taken with S8.

### Secrets

Trust handles only public data, so the rules below concern keys (S7).

- Private operations run in constant time. That is libcc_kext's duty; `Tests/host/libcc_kext_ct` measures
  it statistically and does not prove it. Every private operation S7 uses must have an entry there.
- P: the key files wipe their RSA and EC contexts with `cc_clear`. A private key's exported data is a
  CFData that nobody wipes. This is also so in the published source and will be documented.
- A failed RSA decryption with PKCS#1 v1.5 must not tell why. P: `SecKeyAdaptors.m` uses a decoder that
  returns random-looking data instead. S7 does not ship that algorithm without an equal decoder.
- Descriptions of private keys print no key material (M R75 `key`); a test keeps it so.

### Sandbox, entitlements and users

- P: trustd enters the sandbox profile `com.apple.trustd` and **exits if that fails**. Our
  `libsystem_sandbox` always reports failure, because there is no sandbox in the kernel yet (ADR-149). So
  an unchanged trustd ends at once. We do not make the call pretend to succeed.
  It is built and tested without one, and is not released before the sandbox confines it (ADR-522).
- trustd runs as its own user `_trustd`, not as root, in either case. The agent, once it exists, runs as the
  user.
- P: changing **stored** settings needs an entitlement, or for the settings files an Authorization right. Several
  other operations that change state or start work ask for nothing: resetting all settings, flushing the OCSP
  cache, updating the Valid database, fetching assets and reporting analytics. None of them is
  [kept](Security-inventory.md#operations-of-trustd); one that comes back names its right. Only our signer
  grants entitlements (ADR-381). trustd reads the caller's from the kernel through its audit token,
  never from the message.
- If the entitlement cannot be read, the answer is "no".

While trustd is built and tested without a sandbox, all of these must hold, each with a test:

1. It is the user `_trustd`, with no shell, no home and no entitlement of its own.
2. It cannot write its program, its job file or the trust data; it writes only its own two directories.
3. It contains no network and no keychain code. **S8 does not start without a sandbox.**
4. The job sets hard limits: no child processes, few open files, small files, bounded memory.
5. No memory is writable and executable, and only code from the system image is loaded, as far as our kernel
   enforces this; what it does not enforce is written down.
6. **No released image contains trustd, and S5c does not ship, before the sandbox confines it.** Before S5c is
   merged, the fuzzing of S4c and S5a is finished and the
   limits of S5b are in place. S5a and S5b themselves are built and tested without this condition.
7. trustd logs the missing sandbox at each start, and the change is removed by
   the pull request that brings the sandbox.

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
| libDER from D5 | APSL-2.0 | allowed |
| New files and patches of ours | BSD-2-Clause; a patch keeps the file's licence | allowed |
| `security_asn1`, `security_smime` | offered under MPL, GPL or LGPL | prohibited; the files with those terms are removed, the rest of the directory is not used |
| SQLite | public domain | allowed; not in the tree |
| coreTLS | not checked | check before use |
| **D6, Apple's root list** | **no licence file**; scripts say "All rights reserved" | not usable without the owner's decision |
| Mozilla's `certdata.txt` | MPL-2.0 | prohibited by our policy |

### Root store

A root store is a list of who may vouch for every web site. It is a policy, not only a file.

| Option | For | Against |
|---|---|---|
| A. Take D6 | Same trust as macOS; also has the constraints on single roots | No licence. A certificate may be free to copy, the selection and its data may not be |
| B. Our own list: each root fetched from its operator, with fingerprint, source and reason | Clean origin; we can explain every entry | Work, and permanent care: a distrusted root must go quickly |
| C. No store until one is decided | Nothing wrong can be trusted | Only anchors given by the program work; no public web site does |

**Recommended: C now, then B** (ADR-523). Comparing only the fingerprints of D6 with ours
would help review B; whether even that comparison is acceptable has not been decided.
Without a store, and with the [compiled-in anchors](#trust-data) patched out, trustd has no system anchor, and a public chain is reported as **not trusted**, which is true. Apple's six
compiled-in roots are not kept.

## Dependencies

| Needed | For | State |
|---|---|---|
| CoreFoundation | all | built; the runtime header is in the tree |
| libDER | S1 on | built: `Manifests/libDER`, `forge test libDER`; fuzzed for 24 hours and 55 minutes with ASan and UBSan, in 13 runs of two processes that each took the corpus of the one before: 121 million inputs, no finding |
| CommonCrypto dylib, Groups A to C | S2 (digests, random), S3 | built and tested, see [commoncrypto.md](commoncrypto.md) |
| The corecrypto names of the [list above](#cryptography), RSA up to 8192 bits | S3, S7 | ADR-640 to ADR-648 |
| Foundation F1b (`NSData`, `NSMutableData`, strings, collections) | S3: `SecKey.m` 1364 to 1371, `SecECKey.m` 266 to 280, `SecKeyAdaptors.m` 450 to 454 and 943 to 984 | F1b in work |
| Foundation `NSData`, `NSArray`, `NSDictionary`, `NSSet`, their mutable forms, `NSHashTable`, fast enumeration | S4b: `policygraph.m`, `SecAnchorCache.m` | arrays, dictionaries, sets and data in F1b; `NSHashTable` with weak references to be asked for |
| launchd L2a, libxpc named services and audit token | S5a | in work; the token is absent |
| CF-to-XPC conversion | S5a in trustd; **S5c in every program that evaluates trust**, so its faults and its speed count there too | absent |
| Account `_trustd` and its directories in the image, `SecTask` with `csops_audittoken` | S5a | see [services](#services) |
| launchd L3 | the per-user agent | after L2a |
| SQLite | stored settings, the caches of S8 | absent; not needed before |
| CFNetwork | S8 | in design |

## Phases

One pull request each. No phase starts before what it needs is on main.

| Phase | Content | Needs | Proves | Rollback |
|---|---|---|---|---|
| **S1** libDER | Vendored implementation, the functions and 38 identifiers it lacked, strict lengths, fuzzer | nothing | The reader survives hostile input and agrees with the published headers | Revert; nothing links it |
| **S2** Certificates | Framework with the certificate functions that need no key and no XPC, six kinds of [policy](Security-inventory.md#policies-without-the-basic-checks), no compiled-in certificate, `SecRandomCopyBytes`, error texts; export and missing lists | S1, a libcommonCrypto that builds, with digests and random, its [inventory](#rules-that-hold-for-every-path) | R76 line by line, except the lines that wait for S3 | Revert; the framework goes away |
| **S3** Signatures | Public `SecKey` for the types below; the certificate functions that need a key | The [cryptography](#cryptography) above, which is there; Foundation F1b | R75 verify lines, the rest of R76, published vectors | Revert; S2 stands |
| **S4a** Trust data | The resource, its digest and version, the loader with strict types and constraints; no roots in it | S2, its [inventory](#rules-that-hold-for-every-path) | Missing, cut, damaged, unknown or badly constrained data is an error | Revert; nothing reads it |
| **S4b** Engine | Path builder and policy checks as a library for host tests; `SecAnchorCache.m`, reading our resource; every cut of the inventory; the rule on signatures | S3, S4a, Foundation, **the complete inventory** | Accepted chains of R77; refused ones by RFC 5280; no anchor unless given | Revert; nothing shipped uses it |
| **S4c** Limits | Deadline, size and work limits measured on real chains; fuzzer | S4b | Worst inputs end in time; 24 hours without a finding | Revert; S4b stands, still not shipped |
| **S5a** Protocol | The daemon: account, directories, job, CF-to-XPC conversion, positive lists, request decoder and its fuzzer | S4c, launchd L2a, libxpc, `SecTask` | The protocol, driven by a test client on a booted system, both processors | Remove the job; no program uses it |
| **S5b** Protection | Limits per caller, queue, crash record | S5a | Every row of [that table](#denial-of-service) | Revert; still no client |
| **S5c** SecTrust | The client functions in the framework | S5b | Trust with the program's own anchors, forged and aged results evaluated again, the forbidden names absent | Revert the client; the daemon idles |
| **S6** Root store | Roots with constraints, distrust list, CT as decided | S5c, who removes a distrusted root, the three [conditions](#trust-data) | Public chains verify at a fixed date; a distrusted key and a broken constraint are refused | Replace by data without roots; public chains are refused |
| **S7** Modern keys | Create, sign, decrypt, exchange, without storage | S3; the [cryptography](#cryptography) above, which is there | R75 | Revert; public keys stand |
| **S8** Revocation | OCSP on libDER, cache, network limits, the revocation policies and options | CFNetwork, S5c, a sandbox, question 6 | Good, revoked, unknown, stale and absent answers from a server of our own | Remove the policies again; requests that ask are refused again |
| **S9** Keychain | Design only | S5c, S7 | — | — |

S1 can begin at once. S2 needs only parts that are close. No phase up to S7 waits for cryptography.

**What S2 leaves for later in `SecCertificate.c`.**

- Until S3, because they need a key or a signature: `SecCertificateIsSignedBy`, `SecCertificateCopyKey`,
  `SecCertificateCopyPublicKey`, `SecCertificateIsSelfSigned`, `SecCertificateIsSelfSignedCA`, the key's
  algorithm and size, and the property lists that show them (`SecCertificateCopyProperties`,
  `SecCertificateCopyLegacyProperties`).
- Until S5a, because they need XPC: the four functions that move certificates in and out of XPC arrays
  (lines 7094 to 7160).
- Until the CT decision: `CopyTrustedCTLogs` and `CopyCTLogForKeyID` (7241 to 7300) with their two exported
  callers, and `SecTrustSetTrustedLogs`. With these cut, line 44 goes and S2 needs no XPC.

**Key types in S3.** RSA public keys up to the size libcc_kext verifies, and EC on P-256, P-384 and P-521.
`SecKey.m` (lines 45 to 50) also brings in Curve25519, Curve448, Kyber, ML-KEM, ML-DSA and CryptoTokenKit. One
patch removes those includes, their cases in `SecKeyCreateWithData` and the functions that exist only for
them; asking for such a type gives the error for an unknown type. P-192 and P-224 are refused too, although
macOS has them. All of this is on the missing list.

### What S2 refuses and macOS accepts

Each is a known difference on purpose ([ADR-693](../DECISIONS.md)). The programs of the census were searched:
Keynote calls no policy function, Gemini only `SecPolicyCreateBasicX509` and `SecPolicyCreateSSL`, and the
Firefox list names none.

| Call | macOS | Ours | Why |
|---|---|---|---|
| `SecPolicySetProperties` with one good and one bad property | keeps the good one, `errSecParam` | `errSecParam`, nothing changes | half a change is a policy nobody asked for |
| `SecPolicySetProperties`, a key usage that is no Boolean | ignores it | `errSecParam` | the caller believes that the usage is checked |
| `SecPolicySetProperties`, client turned into server | the rules of a client stay | the rules of a server | key size, hashes and dates would go unchecked |
| `SecPolicySetSSLHostname` with a value that is no string, or an empty one | true | false, nothing changes | the name would never be compared |
| `SecPolicySetATSPinning` with a pin that cannot be read | true, the pin is left out | false, nothing changes | a list of only such pins would pin nothing |
| `SecPolicyCreateSSLWithATSPinning` with such a pin | the pin is left out | the pin stays, and no key matches it | the same; this call cannot report an error |
| `SecPolicyCreateWithProperties` for any but the six policies | a policy | NULL | trustd could not check it (ADR-526) |
| `SecPolicySetOptionsValue` | takes checks away on request | absent | rule d |

Two more differences. A system without a preferred language, as ours is today, finds no localised label, because
Apple's property list names the language "English" and the folder is `en.lproj`; a Mac has a preferred language.
And a marker extension that does not decode is never a marker (ADR-696).

### Could a phase give false safety?

| Phase | What a caller could wrongly believe | Answer |
|---|---|---|
| S1 | — | Nobody calls it |
| S2 | "It parsed, so it is genuine" | As on macOS, parsing says nothing about trust. No function in S2 returns a verdict; this holds only because `SecIsAppleTrustAnchor` and the other functions around compiled-in roots are absent |
| S3 | "The signature is right, so I can trust it" | The same limit as on macOS; the header says so |
| S4a to S4c | — | Not shipped |
| S5a, S5b | — | No client ships |
| S5c | "Trusted" although the certificate is **revoked** | **Yes, this remains.** Only for anchors the program gave itself. A program that asks for revocation gets an error. In the release notes |
| S5c | "Trusted" although Apple distrusts the key, the host is pinned on macOS, or CT is missing | **Yes, this remains**, for the same anchors: no distrust list, no pinning database, and `SystemTrustedCTRequired` does not apply because no anchor is a system one |
| S5c | "I set it, so it works" | No: a setter without effect is [absent or an error](Security-inventory.md#setters) |
| S6 | The same for public sites, and CT if the decision is "no CT" | **Yes, the largest gap.** The distrust list covers a bad authority, not a single stolen key. Whether S6 may ship before S8 is [question 10](#open-questions) |
| S6 | "Pinned hosts are safe" | **Yes, this remains**: no pinning database |
| S6 | "A distrusted key is always refused" | On macOS it is not, for two reasons that ours removes. The anchor's own key is not checked. And a key on the gray list is a recoverable failure (`SecPolicyChecks.list` 91), so an exception stored earlier still gives "trusted"; ours makes it fatal, like the black list |
| S3, S7 | "The key is stored" because it says `perm=true` | Question 4 (c); recommended: say `false` |
| S8 | "Checked" when the responder did not answer | As on macOS by default. A program that must know sets the positive-response option, which then works |

Not planned: iCloud keychain, Octagon, escrow, tokens, Apple's update service for trust data.
Separate designs, not started: code signing, Authorization, CMS, Secure Transport.

## Tests

Expected values are measured, taken from a standard, or marked as an assumption.

| Kind | What |
|---|---|
| Comparison | The same source, compiled against Apple's framework on the Mac and against ours, output compared line by line: parsing (S2), verification (S3), accepted chains (S5c). The probes of R74 to R77 are that source |
| Vectors | RFC and NIST vectors for signatures and paths; the published `tests/TrustTests` data after a licence check per file. They use XCTest classes, so the data is reused and the runner is ours |
| Refused chains | One chain per rule of RFC 5280, made by a script in the test. "Refused" is asserted from the standard; the exact error number is an **assumption** from `SecPolicyChecks.list` until question 1 is settled |
| Fuzzing | libFuzzer with ASan and UBSan: DER reader (S1), certificate (S2), trust data loader and whole path with several certificates and policies (S4c), request decoder (S5a). Seeds are generated, none private. **Each of the four** needs a recorded run of at least 24 hours without a finding before it is merged, plus a short run in CI |
| Differential | Certificates changed at random: accept or reject compared with the Mac's `SecCertificateCreateWithData`, which touches no keychain |
| Memory | Allocation failure at every allocation in turn; leaks |
| Threads | One object on eight threads and one per thread, with TSan; trustd stopped in the middle of a request |
| Protocol | Requests cut short, from a caller without the entitlement, with every operation, key and option that is not on its list, and every listed one with each wrong type; no policy, an empty policy, a policy without each basic option in turn; empty replies |
| Limits | For each [limit](Security-inventory.md#limits) the largest allowed value and one more |
| Forged state | A serialized trust object that claims "trusted", with each combination of dates; exceptions inside it; exceptions with a missing epoch, an unlisted key, or no digest and another key; trustd not available, in both calls |
| Unverified signatures | An issuer whose key type we do not support, as anchor and as intermediate; a digest or a key that cannot be made because memory is out |
| Denial of service | One test per row of [that table](#denial-of-service) |
| Trust data | Missing, cut, wrong digest, unknown version, one root without a constraint, with a wrong type, with an unknown key: each gives an error and never "trusted" |
| Name constraints | An unsupported form of name, critical and not critical |
| Anchors | S4b and S5c: no chain is accepted unless its anchor was given; none of the removed certificates is in the framework, trustd or a library in them |
| Boot | A small program in the userland image on x86_64 and arm64 |
| Absence | Every name on the missing list is not exported. The released framework contains neither `gTrustd` nor `SecTrustEvaluateLeafOnly`, exported or not |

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
| Evaluate a chain of three through trustd | goal set in S5c | only fair on real hardware |

An emulator gives instruction counts, not times. The worst inputs from "work limits" get a hard upper
limit in CI.

## Failure modes

| Failure | Effect | Handling |
|---|---|---|
| trustd absent or stopped | No evaluation | Error; never "trusted"; the client does not evaluate itself |
| Trust data missing or damaged | No evaluation at all | Loaded as a whole or not at all, logged; every request gets an error |
| Crafted certificate crashes the engine | trustd restarts, for all users | After the second crash the request is refused. The caller gets an error; its own process is unharmed. The client still parses for reading functions, hence S2's fuzzing |
| Very expensive chain or a flood | trustd busy | Deadline, limits per caller, fair queue |
| Wrong clock | Valid sites refused | Correct error; no widening |
| Our verification accepts a bad signature | Total loss of trust | Vectors with every byte of a signature changed; second reviewer for S3 |

## Riskiest assumption to prove first

That the published libDER of 2018, with five functions of ours, reads certificates as macOS 26 does and
survives hostile input. S1 proves the second part with fuzzing, S2 the first with the differential test.
If it fails, ADR-521 falls back to our own reader and nothing after S1 has been built on sand.

## Open questions

1. **Refused chains.** They were not measured, because a refused chain can make trustd search the user's
   keychains (P: `SecTrustServer.c`; D3: the text for `SecTrustSetKeychains`). Unknown are result, error
   number and text for: wrong host; common name only or no alternative name; expired; not yet valid;
   missing intermediate; wrong key usage or extended key usage; intermediate that is no CA; path length;
   name constraints; SHA-1 or RSA-1024 in a chain; unknown critical extension; untrusted self-signed
   leaf; more than 825 or 398 days. The owner chooses:
   - (a) allow one non-public call, `SecTrustSetKeychainsAllowed(false)`, in a probe;
   - (b) allow trustd's search of the keychains;
   - (c) measure on a Mac or an account whose keychains are empty.
2. **Root store.** Decided: C now, then B (ADR-523). Open before S6: who removes a distrusted root, and how fast.
3. **libDER.** Decided: vendored from the 2018 release and fuzzed before it is merged (ADR-521).
4. **Keys.** (a) Decided: `SecKeyCreateRandomKey` gives a modern key (ADR-525).
   Open: (b) Equal keys with unequal hashes: copy, or correct and record the
   difference? Recommended: correct, after a check on 26.5. (c) `perm=true` on a key that is not
   stored: copy? Recommended: say `false`.
5. **trustd without a sandbox.** Decided: build and test it under the seven
   [conditions](#sandbox-entitlements-and-users), release it only with the sandbox (ADR-522).
6. **SQLite.** Not needed before S8. Then: vendor it as a component of its own, or a small cache of ours and
   no stored trust settings?
7. **Repeat on 26.5**, above all `IPADDRESSES`, the hashes of equal keys and the SSL policy's limits.
8. **An Intel Mac** for any x86_64 claim about macOS.
9. **Length forms.** Cases to add to the R76 probe, none of which evaluates trust: inside a certificate, a
   short length written as `81 nn`, a leading zero byte, and the indefinite form, each in the serial number,
   an algorithm identifier, a name, the validity, the public key and an extension, with the outer lengths
   corrected. The outermost length cannot be written as `81 nn` wrongly unless the certificate is shorter
   than 128 bytes. Does macOS accept any of them, and if so, do we?
10. **Public roots before revocation.** May S6 ship before S8? Recommended: only with the three conditions met
    and the gap in the release notes; otherwise S6 waits.
11. **Certificate Transparency.** A log list of our own with someone to maintain it, or no CT, with the option
    removed from the SSL policy and refused by trustd?
12. **Differences that refuse more than macOS.** Loaded trust objects lose result and exceptions;
    `SecTrustSetNetworkFetchAllowed(true)` and four options of `SecTrustSetOptions` return an error;
    unsupported name constraints are refused even when not critical; a policy without the basic checks is
    refused. Recommended: accept all of them.
