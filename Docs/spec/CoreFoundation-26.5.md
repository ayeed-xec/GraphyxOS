<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreFoundation 26.5

The parity target is macOS 26.5's `CoreFoundation.framework` on x86_64 and
arm64: the same public API, binary interface and behaviour, from the
swift-corelibs-foundation 6.4.4 base (ADR-174) built in Darwin mode (ADR-175)
against GRAPHYX's own headers and libraries.

Status: **runs on GRAPHYX**, on x86_64 and arm64. As on macOS, the framework
links `libicucore.A.dylib` and `libSystem.B.dylib`, re-exports `libobjc.A.dylib` and links
Foundation upward (ADR-327). Nothing in it is unresolved.
Parity counts are at the top of `Docs/spec/CoreFoundation-exports.md`.

## Source and build

- `Frameworks/CoreFoundation/Sources/CoreFoundation` — pristine pin (VENDORS
  `corefoundation-adopt`, tree `2bc29bac7023abbcc895d64d1e943f39f08d426b`),
  plus `Manifests/CoreFoundation/patches/`:
  - `0002-cfutilities-drop-vproc-header.patch` — drops the unused `<vproc.h>`
    include (ADR-179).
  - `0003-cfmachport-from-cf-lite.patch`, `0004-cfmessageport-from-cf-lite.patch`
    — add CF-Lite CF-1153.18 (APSL-2.0) `CFMachPort.c` and `CFMessagePort.c`
    adapted to the CF 26 runtime (ADR-180).
  - `0005-cfxml-headers-from-cf-lite.patch` — adds the CF-Lite `CFXMLNode.h`
    and `CFXMLParser.h` public headers (ADR-180); the CFXML implementation
    is still a gap.
  - `0006-runtime-without-swift.patch` — CoreFoundation's own retain counts, 16-byte
    `CFRuntimeBase` and constant string class, as on macOS (ADR-198).
  - `0007-current-directory-and-unsent-mach-message.patch` — `_CFGetCurrentDirectory`
    and `__CFMachMessageCheckForAndDestroyUnsentMessage`, which the pin calls and
    does not define.
  - `0008-exports-swift-kept.patch` — the keys of CFURL's resource properties,
    `CFGetSystemUptime` and `CFLog1`, which the pin defines only for Swift.
  - `0009-start-up.patch` — dyld runs `__CFInitialize`, which Apple's build names to the
    linker, and the data of a thread is in the slot that libpthread reserves for it.
  - `0010-objective-c-runtime.patch` — the macros that hand an object of a bridged class to
    that class, and a class for every object (ADR-272).
  - `0011-foundation-string-and-number-bridge.patch`, `0012-foundation-strings-and-numbers.patch`
    — strings and numbers that are not CoreFoundation's own (ADR-321).
  - `0013-geometry-types.patch` — `CFCGTypes.h`, ours (ADR-328).
  - `0017-socket-streams-without-cfnetwork.patch` — the functions that make the streams of a
    socket give none where CFNetwork did not load. They called a null pointer.
  - `0018-text-at-any-address.patch` — UTF-16 and UTF-32 text is read and written at any
    address. The published code does both through pointers the compiler may take to be
    aligned; `forge test Security` has the check.
- `Manifests/CoreFoundation/src/{NSObject,NSBlock,NSException}.m`, `CFForwarding.S` and
  `CFBridgedClasses.h` — ours: CoreFoundation's side of the Objective-C runtime.
- `Manifests/CoreFoundation/src/CFURLResource.m` — ours: the resource properties of
  CFURL, which the pin takes from Swift (see below).
- `Manifests/CoreFoundation/manifest.toml` — every C source of the pin, the two CF-Lite
  Mach port sources and `CFMachMessage.c`. Flags: Darwin mode
  (`-DCF_BUILDING_CF=1 -DDEPLOYMENT_TARGET_MACOSX=1 -DTARGET_OS_OSX=1
  -DTARGET_OS_MAC=1 -DTARGET_OS_WASI=0 -DTARGET_OS_DARWIN=1`), libc limits
  value `-DPTHREAD_DESTRUCTOR_ITERATIONS=4` (clang's `-ffreestanding`
  `limits.h` hides Libc's), `-include CoreFoundation_Prefix.h`.
- Headers: `Manifests/CoreFoundation-headers/installhdrs.txt` stages `include/*.h`
  as Headers and `internalInclude/*.h` as PrivateHeaders.
- ICU: `libicucore.A.dylib`, Apple's ICU 78.1, and its data (ADR-197).

## What runs

`Tests/images/userland/corefoundation.c`, which `Tests/boot/smoke-userland.sh` starts on
both architectures:

- strings, numbers, retain counts, formats, arrays, dictionaries, sets, UUIDs;
- upper case in German, Turkish and English, normalization, order in German and Swedish,
  Greek to Latin;
- numbers and dates in English, German, Hindi, French and Japanese; a month added to
  31 January; the name of a language;
- property lists as XML and binary; URLs; files read and written as streams;
- the properties of files and volumes, read and set, their cache and their errors;
- the run loop with timers, a Mach port, a socket, blocks and a wake from another thread.

`Tests/userland/CoreFoundation/run.sh` checks the framework file itself.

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

## Resource properties of files

`CFURLCopyResourcePropertyForKey` and its family, as `CFURL.h` documents them. One
`getattrlist` answers every property of the file and one more every property of its
volume; the URL keeps both until the caller clears the cache or sets a property.
Dates, flags, Finder information, tags, the backup exclusion and names can be set.
Errors are in the Cocoa domain, with the URL and the POSIX error behind them.

These give no value yet; the call succeeds with `NULL`, as for a property a volume
does not support:

| Property | Needs |
| --- | --- |
| type identifier, localized type, icons, thumbnails, scriptable applications | Launch Services |
| file security | CFFileSecurity |
| quarantine, URL for remounting | the quarantine and NetFS services |
| volume is internal | DiskArbitration's description of the disk |
| ubiquitous items, apart from "not one" | file providers |

A package is a directory with the Finder's package flag or one of the system's own
extensions; types that programs declare need Launch Services.

## Rows with behaviour the base does not provide

| Area | Status |
| --- | --- |
| CFMachPort, CFMessagePort name registration | built from CF-Lite (ADR-180); a port with a name needs launchd to answer `bootstrap_*` |
| CFXMLParser, CFXMLTree, CFXMLNode | headers staged from CF-Lite; implementation is a gap (ADR-180) |
| CFFileDescriptor | written from Apple's documentation (ADR-1286) |
| CFNotificationCenter, CFURLEnumerator, CFFileSecurity, CFUserNotification, CFStringTokenizer | gap (ADR-174) |
| XPC bridge: the four functions of `CFXPCBridge.h` that IOKit and `powerd` call | built, ours (ADR-1284) |
| CFPreferences via cfprefsd | needs-daemon (ADR-175) |
| Distributed notification centre | needs-daemon (ADR-175) |
| ObjC bridging | built (ADR-272); the public classes, such as NSString, wait for Foundation |
| Swift bridging | needs Swift Foundation |
