<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Security.framework: inventories

The long tables behind [the design](Security.md), whose [rules](Security.md#rules-that-hold-for-every-path)
they serve. T is `Frameworks/Security/trust/trustd`, S is `Frameworks/Security/OSX/sec/Security`. Line
numbers are those of the published source and were read there; none of it has been built.

**These tables are a start, not the complete inventory.** They hold what two reviews and one reading
found. Which part must be complete before which phase is in the
[entry conditions](Security.md#rules-that-hold-for-every-path); see also [the last section](#not-read-in-full).

## Operations of trustd

Everything that is not "kept" gets the error "unknown operation", also when the number is known on macOS.
An operation that fails always puts an error in its reply; an empty reply is an error for the client.
P: the published server ignores an unknown number, and a handler that returns false, and sends an empty
reply (`trustd.c` 943, 952, 970).

| Operation (`trustd.c` 605 to 637) | Right asked on macOS | Ours |
|---|---|---|
| evaluate | none | **kept**, none |
| get exception reset count | none | **kept**, none; see [exceptions](Security.md#stored-results-and-exceptions) |
| increment exception reset count | modify-anchor-certificates | refused until stored settings exist |
| store: set trust settings, remove certificate, remove all, copy all, copy usage constraints | modify-anchor-certificates | refused until then |
| store: contains | **none** | refused until then |
| settings: copy data | **none** | refused until then |
| settings: set data (754 to 798) | no entitlement; an Authorization right, `SecTrustSettingsServer.c` 326 to 358 | refused until then |
| reset settings | **none** | refused; later modify-anchor-certificates |
| migrate property list | trustd-private storage | refused |
| CT exceptions, CA revocation additions, transparent connection pins: set and copy | modify-anchor-certificates | refused; the parts behind them are absent |
| OCSP cache flush | **none** | refused; in S8 an entitlement |
| update of the Valid database | **none** | never |
| get new asset, get new experiment asset, get experiment asset | **none** | never |
| networking analytics report | **none** | never |
| trust store version, asset version, content digest | none | refused; the client functions are absent. P: the version handlers return true whatever the number is (342 to 352) |
| copy trusted CT logs, copy CT log for key | none | refused until the CT decision |
| copy Apple anchors | none | never |

## Keys of an evaluation request

A key that is not listed, is listed as refused, or has another type is an error. P: the published server
reads the two switches with a function that gives "false" for a wrong type, so a damaged "anchors only"
would silently widen the trust (`trustd.c` 681).

| Key | Type | Ours |
|---|---|---|
| Operation | unsigned integer, one of the two kept | required |
| Certificates | array of data, not empty | required |
| Policies | array of policies, not empty | required (optional on macOS, 689) |
| VerifyDate | double, finite | required |
| Anchors | array of data | optional |
| AnchorsOnly | bool | required; no default. The published client sends it only when true: patched to send it always |
| Exceptions | array of dictionaries, see [exceptions](#exceptions) | optional |
| KeychainsAllowed | bool | must be false before S9 |
| Responses (OCSP) | array of data | refused until S8 |
| SCTs, TrustedLogs | arrays | refused until the CT decision |
| AuditToken (evaluate for another process) | data | refused; no user of it here |
| URLAttribution | integer | refused; nothing uses it. The published client always sends it: patched out |

The client patches are needed in both request functions of `SecTrust.c`: the synchronous one (1465, 1481) and the
asynchronous one after it, which repeats the same code.

## Exceptions

An exception is an array of dictionaries, one per certificate. P: a stored value counts only for a recoverable
failure (`SecPolicyServer.c` 2771 to 2785).

| Form | Keys and types |
|---|---|
| With a digest, valid for that certificate | `SHA1Digest`, 20 bytes; the reset count, a number, optional; names of checks that are recoverable in `SecPolicyChecks.list`, value false |
| Empty dictionary, not for the leaf | none |
| Without a digest, only as the single element; applies to **every** certificate | only `TemporalValidity`, `ValidLeaf`, `ValidRoot`, `AnchorTrusted`, value false: what `SecTrustSetOptions` writes (`SecTrust.c` 2345 to 2355) |

Everything else is an error, also the name of a fatal check. `SecTrustCopyExceptions` therefore leaves fatal
failures out of what it returns; on macOS it copies them, and they have no effect.

## Policy options

P: the client's decoder checks only that the options are a dictionary (S `SecPolicy.c` 939 to 945). A known
option with a value of the wrong type is then **skipped without a trace** in `SecPolicyServer.c` lines 441,
464, 659, 682, 702, 722, 742, 761, 783, 899, 965, 986 and 2459, and an unknown option is skipped with a log
line outside debug builds (`SecPVCValidateKey`).

This is reachable by accident, not only by attack: `SecPolicySetProperties` on an EAP policy accepts the
server name as a string and stores it as such, while the check wants an array and returns. The names are
then never compared.

trustd's decoder accepts exactly this table. A test sends each option with a value of every other type.

| Option | Type and range | Used by |
|---|---|---|
| `CriticalExtensions`, `UnparseableExtension`, `DuplicateExtension`, `IdLinkage`, `BasicConstraints`, `NonEmptySubject`, `WeakKeySize`, `WeakSignature`, `TemporalValidity`, `BlackListedLeaf`, `GrayListedLeaf` | true | **every policy; all eleven required** |
| `NoNetworkAccess` | true | basic X.509, EAP |
| `ServerAuthEKU`, `SystemTrustedCTRequired` | true | SSL server |
| `SystemTrustedWeakHash`, `SystemTrustedWeakKey` | true | EAP |
| `SSLHostname` | string, not empty | SSL, IPsec |
| `EAPTrustedServerNames` | array of strings, not empty; the client turns one string into an array | EAP |
| `KeyUsage` | number, or array of numbers, not empty | SSL, code signing |
| `ExtendedKeyUsage` | data or string, or a non-empty array of these. An **element** may be empty data: it means "the extension may be missing", and the SSL and code signing constructors add it | SSL, EAP, code signing, time stamping |
| `KeySize` | dictionary, key type to positive number | SSL server |
| `SignatureHashAlgorithms` | array of known digest names | SSL server |
| `SystemTrustValidityPeriod`, `OtherTrustValidityPeriod` | array of pairs (date, positive number) | SSL server |
| `LeafSPKISHA256`, `CAspkiSHA256` | array of 32-byte data, not empty | SSL server, from the program's own Info.plist |

If the owner decides for no CT, `SystemTrustedCTRequired` moves to the next table and the SSL constructor stops
setting it.

Refused, with an error that names the option:

| Option | Why |
|---|---|
| `Revocation`, `RevocationOnline`, `RevocationIfTrusted`, `RevocationResponseRequired`, `RevocationDbIgnored` | S8 |
| `CTRequired`, `NonTlsCTRequired` | CT decision |
| `PinningRequired` | needs the pinning database |
| `QWAC`, `ExtendedValidation` | not supported |
| `AnchorApple` | the anchors are absent |
| everything else in `SecPolicyChecks.list` (79 names) | belongs to policies we do not build; each is added with its type, its test and its first user |
| any other name | unknown |

## Policies without the basic checks

P: `SecPVCSetResult` (`SecPolicyServer.c` 2750 to 2762) ignores a failure whose key is not among the options.
An empty policy therefore accepts an expired chain. Even `SecPolicySetOptionsValue` with `TemporalValidity`
= false removes the check (S `SecPolicy.c` 640 to 643). **trustd refuses a request with no policy, and one
in which any policy lacks one of the eleven basic options.**

These published constructors omit some on purpose. All are for Apple's own services or devices; none is
built, and trustd would refuse them:

| Omitted | Constructors |
|---|---|
| `TemporalValidity`, and both lists of distrusted leaves | iPhoneActivation, iPhoneDeviceCertificate, FactoryDeviceCertificate, iAP, iTunesStoreURLBag, iPhoneApplicationSigning, iPhoneVPNApplicationSigning, MacOSProfileApplicationSigning, iPhoneProvisioningProfileSigning, AppleTVOSApplicationSigning, AppleXROSApplicationSigning, ApplePackageSigning, XcodeAEASigning, URLBag, MobileAsset, MobileAssetDevelopment, AppleSMPEncryption and its test form, ApplePPQSigning and its test form, ApplePayIssuerEncryption, AppleATVVPNProfileSigning, AppleSoftwareSigning, AppleUniqueDeviceCertificate, AppleSecureIOStaticAsset, MobileSoftwareUpdate, AppleBasicAttestationSystem, AppleBasicAttestationUser and its form without expiry, AppleAssetReceipt, AppleDeveloperIDPlusTicket, AppleFDRProvisioning, ProvoloneFDRSigning, AppleComponentCertificate, AppleKeyTransparency, Alisha, MeasuredBootPolicySigning, AppleAccessoryUpdateSigning, DeveloperIDInstaller, MacAppStoreInstaller, AppleCHIPUpdateSigning, QiSigning, EDPSigning, DCAttestation |
| Expiry | iAPSWAuthWithExpiration(false), AppleIDValidationShortcutSigningPolicy |
| Those, `NonEmptySubject` and `WeakSignature` | LockdownPairing |
| All eleven | AppleAppTransportSecurity, Revocation |

The list was made by a script that reads each constructor's own calls. The two attestation policies check the
dates of the leaf only (`ValidLeaf`). A revocation policy is meant to stand beside another one: S8 accepts it only
in a request that also has a policy with all eleven.

Built in S2: basic X.509, SSL, EAP, IPsec, code signing and time stamping. S/MIME can set a revocation
option and waits for S8. `SecPolicySetOptionsValue` is absent.

## Setters

A setter that would have no effect at all is absent. One that works for some values returns
`errSecUnimplemented` for the others and changes nothing.

| Function (`SecTrust.c`) | Ours |
|---|---|
| `SecTrustSetPolicies`, `SetAnchorCertificates`, `SetAnchorCertificatesOnly`, `SetVerifyDate` | work |
| `SecTrustSetNetworkFetchAllowed` 712 | false works; true gives the error until S8; the getter says false |
| `SecTrustSetKeychainsAllowed` 617 | false works; true gives the error until S9; the getter says false, although macOS starts with true (319) |
| `SecTrustSetOptions` 2295 | `AllowExpired`, `AllowExpiredRoot`, `ImplicitAnchors` work. Any of `LeafIsCA`, `FetchIssuerFromNet`, `RequireRevPerCert`, `UseTrustSettings` gives the error, also beside a working one. macOS returns success and does nothing |
| `SecTrustSetOCSPResponse` 477, `SecTrustFlushResponseCache` 473 | absent until S8 |
| `SecTrustSetSignedCertificateTimestamps` 520, `SecTrustSetTrustedLogs` 531 | absent until the CT decision |
| `SecTrustSetPinningPolicyName` 600, `SecTrustSetPinningException` 760 | absent; no pinning database |
| `SecTrustSetURLRequestAttribution` 3384, `SecTrustSetClientAuditToken` 3364 | absent |
| `SecTrustResetSettings` 3408, `SecTrustIncrementExceptionResetCount` 3348 | absent until stored settings exist |
| Functions of `SecTrustStore.c` | absent until then |

| Function (`SecPolicy.c`) | Published | Ours |
|---|---|---|
| `SecPolicySetProperties` 661 | Applies the good properties and returns `errSecParam` for a bad one; stores an EAP name given as a string. Changing an SSL client policy into a server one replaces the key usages only, so the server's rules for key size, hashes, dates and CT stay missing | Checks everything first and changes nothing on an error; a string becomes an array; a change between client and server builds the options again |
| `SecPolicySetSSLHostname` 1814 | Returns true for a value that is no string | False for anything but a non-empty string, and nothing changes |
| `SecPolicySetATSPinning` 1842 | Returns true whatever the dictionary holds, if the policy has a host name | False if a pin that applies to the host is malformed, and nothing changes |
| `SecPolicySetSHA256Pins` 1692 | Returns nothing and stores any array; NULL takes the pins away | As published. It has no way to report an error: a bad value is kept, so that trustd refuses the request. It is never dropped |
| `SecPolicySetName` 593 | Stores the name of the policy | As published. The name is shown and sent, and no check reads it |
| `SecPolicySetOptionsValue` 650 | Stores anything; removes the check of dates on request | Absent |

| Function (`SecCertificate.c`) | Ours |
|---|---|
| `SecCertificateSetKeychainItem` | As published: keeps an object beside the certificate, which `SecCertificateCopyKeychainItem` gives back. Nothing else reads it |

`SecPolicySetOptionsValue_internal` (`SecPolicy.c`) stores any option. It is internal: not exported, and its
callers in the same file check first.

These are all functions that change an object in the fifteen files S2 builds.

## Compiled-in certificates, keys and hashes

The rule: none is in a built file unless this table says so. A search for the bytes covers **the framework,
trustd and every library linked into them**.

| Data | Where | Reached from | Ours |
|---|---|---|---|
| Six Apple roots | `OSX/utilities/SecAppleAnchor.c` 48 to 409, given out by `SecCopyBuiltInAppleTrustAnchors` 465 | see the next table | file not built |
| Escrow roots, ten | S `AppleBaselineEscrowCertificates.h` | `SecCertificateCopyEscrowRoots`, `SecCertificate.c` 7171 | cut in S2, function absent |
| Apple root, iPhone CA, iPhone Device CA | S `AppleiPhoneDeviceCACertificates.h` | `SecCertificateCopyiPhoneDeviceCAChain` 7405 | cut in S2, function absent |
| External Apple EC root | S `AppleExternalRootCertificates.h` | `SecCertificateCopyAppleExternalRoots` 7464; the exception from expiry | cut in S2, function absent |
| Corporate roots | S `AppleCorporateRootCertificates.h` | `SecAppleCorporateAnchors.c` 17 | file not built, functions absent |
| Test Apple root | S `SecPolicyCerts.h` line 36, included by `SecTrust.c` 33 | `SecAppleCorporateAnchors.c` 36 | include cut, function absent |
| Another company's root | T `SecPolicyServer.c` 488 | the exception from expiry | cut in S4b with the exception |
| Key hashes that a policy demands: factory, ITMS, GeoTrust, Entrust, SEP, two attestation roots, component, external EC | S `SecPolicy.c` 2147, 2207, 3684, 3766, 4281, 4488, 4497, 4770, 4911 | only policies that we do not build | cut with those policies |
| Five old roots: Equifax, GTE, two Thawte, VeriSign | `OSX/libsecurity_keychain/lib/SecTrustSettingsCertificates.h` 42 to 258, and its copies in two other directories | `SecTrustSettings.cpp` | file not built |
| Test private key and certificate | S `so_01_serverencryption.c` 20, 34 | the test itself | file not built |
| Hashes of seven roots limited by date, and one for tests | T `SecPolicyServer.c` about 3470 to 3503 | `SecPVCCheckIssuerDateConstraints` | **kept**: can only refuse |
| Issuer and nine serial numbers of false certificates | T `SecPolicyServer.c` 1000 to 1026 | `SecPolicyCheckBlackListedLeaf` | **kept**: can only refuse |

**S2, every file it builds.** The fifteen files of `Manifests/Security/manifest.toml`, after the patches, were
searched for tables of seven or more numbers, for long hexadecimal and base64 strings and for PEM text:

| Found | What it is |
|---|---|
| `SecCertificate.c`, `isAppleExtensionOID`: five tables of 8 bytes | the start of Apple's object identifiers for extensions |
| `SecCertificate.c`, `cccArc`, `rcsArc`, `mdlPolicy`, `qiPolicy`, `qiRSID` | object identifiers |
| `SecCertificate.c`, `mdays` | days before each month |
| `SecBase64.c` | the base64 alphabet |
| the other twelve files | nothing |

No certificate, key or hash is left. A second person checked this and the setters on 2027-01-01 at `e4087c50`:
applied the patches, followed every include of the fifteen files to 86 files in all, searched those for the
same tables, strings and PEM words, and listed every function that is not static and has a setting word in
its name. The 71 headers hold nothing of the kind.

The built framework holds no bytes that begin an X.509 certificate;
`Tests/images/userland/security.c` looks for them at every boot. libDER has object identifiers only.

The users of the six roots, all of which lose them:

| Side | Place |
|---|---|
| trustd | `SecAnchorCache.m` 107 (`loadBuiltInAppleAnchors`), 146, 178, 246, 332, 519; `SecTrustServer.c` 225 to 228, 246 to 252 (as issuers even when the caller asks for its own anchors only), 276 to 279; `SecCertificateSource.c` 387 to 391 (no constraints), 636, 677; `SecPolicyServer.c` 532, 929, 2121; `SecRevocationDb.c` 1459, 4288 |
| client | `SecAppleAnchor.c` 576 to 710: `SecIsAppleTrustAnchor`, `SecIsAppleTrustAnchorForPolicy`, `SecTrustCopyAppleTrustAnchors`. When trustd does not answer they fall back to the compiled-in roots; line 582 reads `gTrustd`. `SecTrust.c` 3376 to 3382: `SecTrustGetAppleAnchors`, `SecTrustCopyAppleAnchors` |
| other parts | `csutilities.cpp` (code signing), `CMSDecoder.c`; not built |

The client functions are absent and on the missing list.

## trustd's variants

`trustdVariants.m` is not built. Its functions become constants, each chosen so that **"no" removes a source
or a result, never a check**. Where the published code uses one to skip a check, the condition is patched
out, not answered.

| Function | Ours | Effect on a result | Changes in |
|---|---|---|---|
| `TrustdVariantAllowsNetwork` | no | No issuer is fetched. `SecPolicyServer.c` 3763 would also stop asking for a required revocation answer: until S8 such a request is refused before; in S8 the line is patched to ask always | S8 |
| `TrustdVariantAllowsKeychain` | no | No keychain source | S9 |
| `TrustdVariantAllowsFileWrite` | no | No caches. `SecTrustExceptionResetCount.m` would answer "0, not an error": file not built, see [exceptions](Security.md#stored-results-and-exceptions) | stored settings |
| `TrustdVariantAllowsMobileAsset` | no | `SecPolicyServer.c` 3551 to 3576 would drop a root's CT constraint: condition removed. Before the CT decision the loader refuses a root with a CT constraint | never |
| `TrustdVariantHasCertificatesBundle` | yes | The system source is asked; before S6 it is empty | — |
| `TrustdVariantAllowsAnalytics` | no | none | never |
| `TrustdVariantLowMemoryDevice`, `TrustdVariantPrivateServerOS` | no | none known; every use is read for the inventory | — |

Known uses elsewhere: `SecTrustServer.c` 198, 236, 253, 261, 280, 288, 434, 1326, 1328; `SecAnchorCache.m` 451;
`SecRevocationServer.c` 1166 to 1198; `SecTrustStoreServer.c` 273, 366; `SecTrustStoreServer.m` 108, 162, 196,
768; `SecTrustSettingsServer.c` 404, 475; `trustd_spi.c` 99; `OTATrustUtilities.m`.

## Feature flags

`featureflags/featureflags.h` is not published. Each flag becomes a constant.

| Flag | Ours | Effect on a result |
|---|---|---|
| `RemoveOldAppleAnchorSource` | yes | Removes one way to the six roots. The newer way (`SecAnchorCache.m`) is cut by hand |
| `RemoveOldSystemAnchorSource` | yes | Only the store with constraints is a system source |
| `QWACValidationEnabled` | no | The qualified certificate statement is not read and the QWAC check always fails; no chain is called QWAC |
| `EarlyAnchorExpirationEnabled` | no | On macOS it refuses an anchor 60 days early, only for programs of the system vendor (`SecPolicyServer.c` 548 to 575). Off: normal dates |
| `UseCRLite`, `UseCRLiteEnforcement` | no | No CRLite; part of the revocation gap |

## Symbols that a cut leaves open

Each needs a patch before S4b links. A definition that returns nothing is not a solution.

| Symbols | Used in | How | Effect on a result |
|---|---|---|---|
| `SecPolicyCheckCT`, `SecPolicyCheckNonTlsCT` | `SecPolicyServer.c` 3736, 2441 | first call cut; second with its option, which is refused | No path is marked CT; a demand for CT is refused |
| CT and extended validation code around 3626 to 3650 and 3739 | `SecPolicyServer.c` | kill switch and age conditions removed | The demand counts whatever the age of the data |
| `SecAnchorCache…`, `SecAnchorPolicyPermittedAnchorRecords` | `SecCertificateSource.c` 388, 400, 561, 588, 594, 607, 636 to 692 | `SecAnchorCache.m` is built in S4b and reads our resource; its compiled-in and Apple anchors are cut. `SecTrustStoreServer.c` 797, `trustd.c` 555 and `trustd_spi.c` 85 are cut | None before S6: the resource has no roots |
| `kSecUserAnchorSource` | `SecTrustServer.c` 259, 287; `SecPolicyServer.c` 1784, 1820, 2188, 2262, 2307, 3461 | uses cut | Exceptions that user anchors enjoy are gone: stricter |
| `kSecLegacyAnchorSource`, `kSecLegacyCertificateSource` | `SecTrustServer.c` 241, 282; `SecPolicyServer.c` 1788, 1822, 2192, 2266, 2311, 3466 | uses cut | same |
| `kSecCAIssuerSource` | `SecTrustServer.c` 262, 438, 450 | uses cut | No issuer is fetched |
| `SecRVC…`, `SecValidInfo…`, `SecCRLite…` | `SecCertificateServer.c` 319 to 1009; `SecPolicyServer.c` 3592 to 3617, 3767 to 3786 | per-certificate revocation state cut | None before S8; requests that need it are refused |
| `TAGetAnchorSource`, `TACopySigningIdentifier`, `TrustAnalyticsBuilder`, health and logging calls | `SecPolicyServer.c` 556, 568, 601, 605 and others; `SecTrustServer.c` | cut; the first two only serve the early expiry | none |
| `SecTrustedApplicationCopyRequirement`, `SecRequirementsCopyString`, `SecTaskValidateForRequirement` | `SecPolicyServer.c` 3249 to 3281 | cut; the constraint "only for this application" is refused by the loader | None: no constraint of that kind can exist |
| Trust store version, digest, CT log and `IsSystemTrustd` calls | `trustd.c`, `OTATrustUtilities.m` | operations refused | none |
| `SecPinningDb…`, `SecTrustStore…`, `SecItemCertificateSource…`, OCSP cache | see [without SQLite](Security.md#without-sqlite) | cut | listed there |

## Limits

Start values, not measurements; S4c measures real chains and fixes them. Above a limit the request is an error.
"Before" means before any certificate is parsed; the others can be known only while or after parsing. Each
limit has two tests: the largest allowed value and one more.

| What | Start value | Checked |
|---|---|---|
| Whole request | 4 MiB | before |
| One certificate | 64 KiB | before |
| Certificates | 64 | before |
| Anchors | 256 | before |
| Policies | 8 | before |
| Options in one policy; elements in one option | 64; 256 | before |
| Exceptions | 15, the longest path | before |
| SCTs, OCSP responses | 0 until the phase that uses them, then 16 each | before |
| Depth of a property list; nodes in it | 8; 4096 | before |
| Names in one certificate; name constraints in one path | 1024; 1024 | while parsing; when the path is checked |
| RSA modulus; exponent | what libcc_kext verifies; 32 bits | after parsing, before the signature |
| Certificates in one path | 15 | while building |
| Paths tried | 100 | while building |

P: `MAX_CHAIN_LENGTH` (`SecTrustServer.c` 85) is defined and **used nowhere**. `MAX_NUM_CHAINS` is compared
with `>` (1048) before a path is extended, and one extension can add many paths, so it is not a hard limit.
Both of ours are exact: a longer path is not built, and reaching the number of paths ends the search with
an error unless a path was accepted.

## Not read in full

Before S4b starts, a complete inventory of each class of this page is made from the source and committed
with the first patch; S2 and S4a need their part earlier. The classes: operations, request
keys, options, constraint keys, exceptions, setters, variants, flags, compiled-in data, open symbols, and every
place where missing data or a failed call means "go on". Someone who did not make it checks it. Nobody has read these files completely yet:

| File | Lines |
|---|---|
| T `SecPolicyServer.c` | 3790 |
| T `SecRevocationServer.c` | 1253 |
| T `policygraph.m` | 746 |
| T `nameconstraints.c` | 704 |
| T `SecTrustSettingsServer.c` | 521 |
| T `CertificateTransparency.m` | 790 |
| T `OTATrustUtilities.m` | 2946 |
| T `SecTrustStoreServer.c`, `SecTrustStoreServer.m` | 1232, 828 |
| S `SecPolicy.c` | 5853 |
| S `SecCertificate.c` | 7566 |
| `sectask/SecTask.c` | 506 |
