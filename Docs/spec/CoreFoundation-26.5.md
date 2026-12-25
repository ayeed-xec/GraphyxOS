<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreFoundation 26.5

The parity target is macOS 26.5's `CoreFoundation.framework` on x86_64 and
arm64: the same public API, binary interface and behaviour, from the
swift-corelibs-foundation 6.4.4 base (ADR-174) built in Darwin mode (ADR-175)
against GRAPHYX's own headers and libraries.

Status: **links on x86_64 and arm64 with the gaps below unresolved** (`-U` per
`Manifests/known-gaps.toml`). Parity counts from
`Docs/spec/CoreFoundation-exports.md`: total 2503; built 2348; gap-icu 12;
gap-objc4 3; gap-daemon 45; gap-other 95. Not yet run under GRAPHYX.

## Source and build

- `Frameworks/CoreFoundation/Sources/CoreFoundation` — pristine pin (VENDORS
  `corefoundation-adopt`, tree `2bc29bac7023abbcc895d64d1e943f39f08d426b`),
  plus `Manifests/CoreFoundation/patches/`:
  - `0001-cfdateintervalformatter-apple-icu-attribute.patch` — keeps Apple's
    ICU extension (`udtitvfmt_setAttribute`, `UDateIntervalFormatAttributeValue`,
    `uDateIntervalMinimizationStyle`) behind `defined(UDTITVFMT_MINIMIZE_TYPE)`.
  - `0002-cfutilities-drop-vproc-header.patch` — drops the unused `<vproc.h>`
    include (ADR-179).
  - `0003-cfmachport-from-cf-lite.patch`, `0004-cfmessageport-from-cf-lite.patch`
    — add CF-Lite CF-1153.18 (APSL-2.0) `CFMachPort.c` and `CFMessagePort.c`
    adapted to the CF 26 runtime (ADR-180).
  - `0005-cfxml-headers-from-cf-lite.patch` — adds the CF-Lite `CFXMLNode.h`
    and `CFXMLParser.h` public headers (ADR-180); the CFXML implementation
    is still a gap.
- `Manifests/CoreFoundation/manifest.toml` — 87 C sources (all of the pin's 86
  except `CFSystemDirectories.c`, which needs `<sysdir.h>` and the
  `sysdir_*` functions, a gap in `libsystem_coreservices`, plus the two CF-Lite
  Mach port sources; `CFDateIntervalFormatter.c`'s
  Apple-only branch is patched off above). Flags: Darwin mode
  (`-DCF_BUILDING_CF=1 -DDEPLOYMENT_TARGET_MACOSX=1 -DTARGET_OS_OSX=1
  -DTARGET_OS_MAC=1 -DTARGET_OS_WASI=0 -DTARGET_OS_DARWIN=1`), libc limits
  value `-DPTHREAD_DESTRUCTOR_ITERATIONS=4` (clang's `-ffreestanding`
  `limits.h` hides Libc's), `-include CoreFoundation_Prefix.h`.
- Headers: `Manifests/CoreFoundation-headers/installhdrs.txt` stages `include/*.h`
  as Headers and `internalInclude/*.h` as PrivateHeaders.
- ICU: headers from ICU 79.1 pins (ADR-176), staged by `Manifests/ICU` under
  `unicode/` and `_foundation_unicode/`.

## Verified build state

- `forge build -t x86_64-graphyx --ninja-only CoreFoundation` followed by ninja
  on `CoreFoundation/CoreFoundation.framework/Versions/A/CoreFoundation`
  (`.scratch/cf26/run12`, `build12.log`): every source compiles and the
  framework links (`-U` for each declared gap). Same result for
  `arm64-graphyx` in `.scratch/cf26/arm1` (Mach-O 64-bit arm64).
- Not verified: running under a GRAPHYX image (`Tests/userland/CoreFoundation/run.sh`).

## Open link gaps (Manifests/known-gaps.toml, component CoreFoundation)

- provider `libicucore` — 176 `*_79` symbols (ICU's `U_ICU_ENTRY_POINT_RENAME`
  names). Needs `libicucore.A.dylib` built from ICU 79.1 sources and data,
  lane D1; not started beyond the headers.
- provider `swiftFoundation` — Swift Runtime class references
  (`$s15SwiftFoundation...`), `_swift_allocObject`, `_swift_release`,
  `_swift_retain`, `___CFInitializeSwift`, `___CFSwiftGetBaseClass` and the
  internal `_kCFLocale*`/`_kCFDateFormatter*`/`_kCFGregorianCalendar`
  constants; and objc4-side symbols `___CFConstantStringClassReference`.
  ADR-175 records bridging as `needs-objc4`; no Swift runtime exists on
  GRAPHYX yet.
- provider `libxpc` — CFMessagePort's `_bootstrap_check_in`,
  `_bootstrap_look_up2`, `_bootstrap_register2` and `_bootstrap_strerror`;
  GRAPHYX libxpc does not export launchd's bootstrap API yet (ADR-180).
- provider `CoreFoundation` — `_CFCopySearchPathForDirectoriesInDomains` and
  `__CFGetCurrentDirectory` (excluded `CFSystemDirectories.c`), and
  `___CFMachMessageCheckForAndDestroyUnsentMessage` (CFRunLoop.c's Mach
  message helper; CFMachPort is now built from CF-Lite, ADR-180).

## Export list

`Docs/spec/CoreFoundation-exports.md` lists every parity export with its status
(built, gap-icu, gap-objc4, gap-daemon, gap-other with reasons) and the counts
at the top. Target names come from allowed sources only: the APSL-2.0 CF-Lite
1153.18 export list and the public and exported names of the pinned
swift-corelibs-foundation 6.4.4 headers and sources. The macOS 26.5 SDK
comparison of ADR-13 has not been run on this Linux host, so the SDK-verified
total is open for the owner's Mac.

`Tools/ci/exports.sh` compares each architecture's framework exports with that
list and fails on a lost built export, an unlisted export, or a count mismatch;
`Tools/ci/gates.sh` runs it after the whole-tree build.

## Rows with behaviour the base does not provide

| Area | Status |
| --- | --- |
| CFSearchPathForDirectoriesInDomains directory enumeration | gap (`sysdir.h` / `sysdir_*` in `libsystem_coreservices`) |
| CFDateIntervalFormatter boundary style | gap (Apple-only ICU attribute; patched off) |
| CFMachPort, CFMessagePort name registration | built from CF-Lite (ADR-180); `CFMessagePortCreateLocal`/`CreateRemote` need launchd's `bootstrap_*` (libxpc gap) |
| CFXMLParser, CFXMLTree, CFXMLNode | headers staged from CF-Lite; implementation is a gap (ADR-180) |
| CFNotificationCenter, CFFileDescriptor, CFURLEnumerator, CFFileSecurity, CFUserNotification, CFStringTokenizer, XPC bridge | gap (ADR-174) |
| CFPreferences via cfprefsd | needs-daemon (ADR-175) |
| Distributed notification centre | needs-daemon (ADR-175) |
| ObjC / Swift bridging | needs-objc4 (ADR-175) |
| ICU-backed API families | needs-ICU (lane D1 library and data) |
