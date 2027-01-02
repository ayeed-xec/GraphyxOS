<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# GRAPHYX design of record

Parity target: macOS 26 (Darwin 25) and its SDK. Apple source comes from
`github.com/apple-oss-distributions` at the macOS 26 release tags.

This is the only design document. Two companions are kept beside it:

| Document | Read it for |
|---|---|
| [STATUS.md](STATUS.md) | Where the code stands, subsystem by subsystem, with numbered gaps |
| [DECISIONS.md](DECISIONS.md) | Why each major choice was made, dated |

Superseded material is parked, never deleted, under
[design/archive/](design/archive/): the 4.0 roadmap design (DESIGN-4.0.md), the
subsystem chapters (SYSTEM-DESIGN.md and 01- through 15-), the old ROADMAP.md,
and the libcc/kext and PureDarwin seed notes. Comments in older code cite
`SYSTEM-DESIGN.md` section numbers; that document is archived at
`Docs/design/archive/SYSTEM-DESIGN.md` and the numbers refer to it, not to this
file. Clean-room behavioural notes live in [spec/](spec/).

## 1. Goal and users

GRAPHYX runs unmodified Mac applications on Apple's open-source XNU kernel, with
our own implementations of everything Apple keeps closed, and an SDK shaped like
Apple's.

The users are, in order: people running Mac apps that no longer run on a current
Mac; developers who build against Apple's SDK and want another host; and the
GRAPHYX contributors themselves, who need one tree whose parts install where an
app expects them.

"Working" is behavioral parity, not resemblance:

- An app built for macOS 26 links and launches because every `LC_LOAD_DYLIB`
  install name and every imported symbol exists.
- The Objective-C ABI is objc4's, so classes, selectors, categories and
  associated objects behave as AppKit, Foundation and the Swift runtime expect.
- The Swift ABI is swift.org's, unmodified.
- A conformance test recorded on a real Mac produces the same observable
  behavior on GRAPHYX.
- Each subsystem has a benchmark, and CI fails when it regresses.

Hand-written framework surfaces without resolved behavior are the core failure
mode this design exists to prevent.

## 2. What the previous session got wrong

Recorded so it is not rebuilt:

- `Frameworks/AppKit` and `Frameworks/Foundation` were implemented in C. Apple
  writes those in Objective-C; the C prototypes are archived under
  `Docs/design/archive/c-prototype/` and are not built.
- A top-level `Foundation/` directory held `libSystem`, `objc4`,
  `libcorecrypto` and `libhello`, which install to `/usr/lib`. They live in
  `Libraries/`, which is where `/usr/lib` content belongs.
- A `Vendor/` folder held pristine copies of other projects, separate from the
  components that use them, and the `_PROVENANCE` files named
  a mirror branch instead of the real upstream. Third-party
  code now lives inside its component and the provenance names the project it
  came from.
- Several competing design documents described different trees. This file is the
  one design; the rest are archived.

## 3. Architecture

### 3.1 The stack

| Layer | What it is |
|---|---|
| Firmware and boot | UEFI loader on x86-64, SBI on riscv64; builds the kernel image |
| Kernel | Apple xnu, vendored and pinned, plus our patches and kexts |
| `/usr/lib` | dyld, Libsystem family, libdispatch, objc4, libcorecrypto, libxpc |
| Frameworks | CoreFoundation (C), Foundation, CFNetwork and AppKit (Objective-C), CoreGraphics (C), newer frameworks (Swift) |
| PrivateFrameworks | SkyLight and the private surfaces apps link against |
| Services | launchd, WindowServer, cfprefsd, notifyd, configd, securityd |
| Applications | Finder, Dock, Terminal and System Settings equivalents |
| SDK and Toolchain | Generates MacOSX.sdk from the frameworks; pins LLVM, ld64, mig |

Layering is strict: a framework never reaches into another framework's sources.
Cross-cutting needs become a library in `Libraries/`, an SPI header, or a vended
symbol.

### 3.2 Repository layout

One directory per Apple project, named as Apple names it, grouped by where it
installs. The folder is the upstream project root, as in Apple's own
repositories; what GRAPHYX adds is in `Manifests/` (ADR-71). This tree is the layout of record; `Tools/ci/layout.txt` is its machine
copy and `Tools/ci/check-layout.sh` fails when the two disagree.

```
graphyx/
├── Docs/                         DESIGN.md, STATUS.md, DECISIONS.md
│   ├── design/apfs/              APFS research and design (clean-room, from Apple's reference)
│   ├── design/archive/           superseded design and roadmap documents
│   ├── design/w2d/               wave-2d boot lane notes, designs and critiques
│   └── spec/                     clean-room behavioural notes
├── Kernel/
│   ├── xnu/                      Apple xnu-12377.x, APSL, pinned and pristine
│   │                             (xnu-headers, its user headers, and
│   │                             libsyscall-headers and libsyscall, its user
│   │                             side, are built from it)
│   ├── libcc_kext/               our corecrypto replacement
│   ├── libapfs/                  our APFS core library (read side)
│   ├── libfirehose_kernel/       Apple's kernel firehose buffer; fetched, never in the tree
│   └── Extensions/               our IOKit drivers (storage, net, GPU, input)
│       ├── ACPIPlatform/         ACPI platform expert, CPU and RTC drivers
│       ├── apfs/                 APFS file system, read-only, on libapfs (ADR-186)
│       ├── tmpfs/                file system in memory (ADR-200); tmpfs-headers
│       ├── Image4/         Image4 and AMFI interfaces, trust cache (ADR-127)
│       ├── Pthread/         pthread kernel external component (ADR-128)
│       ├── VirtBoardPlatform/       VIRTBOARD (QEMU virt) platform expert, GICv3, PSCI, PL031
│       ├── IOStorageFamily/      Apple's, APSL, pinned: disks, partitions, /dev/disk (ADR-201);
│       │                         IOStorageFamily-headers
│       ├── IOPCIFamily/          Apple's, APSL, pinned: PCI bus, bridges, MSI (ADR-201)
│       ├── ECAMHostBridge/       PCI host bridge the loader describes (ADR-201)
│       ├── IONVMeFamily/         NVMe controllers and their namespaces (ADR-201)
│       ├── IOSurface-kext/       pixels that processes and drivers share (ADR-660)
│       ├── IONetworkingFamily/   Apple's, APSL, pinned: IONetworkController, IOEthernetController (ADR-380);
│       │                         IONetworkingFamily-headers
│       ├── IO82574L/              Intel 82574L ethernet controller, ours (ADR-380)
│       ├── IOGraphicsFamily/     Apple's, APSL, pinned: framebuffers and displays (ADR-610);
│       │                         IOGraphicsFamily-support, what it lacks, ours
│       ├── GOPFramebuffer/       the framebuffer the firmware left, ours (ADR-613)
│       ├── VirtIOGPU/            virtio-gpu, modes and swaps, ours (ADR-614)
│       ├── IOHIDFamily/          Apple's, APSL, pinned; keyboard and mouse (ADR-622);
│       │                         IOHIDFamily-support, two header names it uses, ours
│       ├── IOHIDEventHeaders/    four headers of an older release of it
│       ├── IOUSBFamily/          Apple's, APSL, pinned; the family and its drivers (ADR-630);
│       │                         IOUSBFamily-headers, for programs
│       ├── IOACPIFamily/         Apple's, APSL, pinned: two headers the USB family includes (ADR-632)
│       ├── AppleUSBXHCI/         xHCI USB controllers, ours, from the specification (ADR-631)
│       └── IOFireWireFamily/     Apple's, APSL, pinned; IOFireWireFamily-headers
│                                 (their IOKit.framework headers only, so far)
├── Boot/                         loader, elf2pe, mkapfs, mkfat, mkkernel, testkernel, include
├── Libraries/                    → /usr/lib
│   ├── libSystem/  objc4/  libcorecrypto/  libhello/
│   ├── dyld/  Libc/  libclosure/  compiler-rt/  libmalloc/  libplatform/  libpthread/
│   ├── libcxx/  libcxxabi/       LLVM's libc++ and libc++abi, vendored
│   ├── libamfi/                  libamfi.h, the AMFI query dyld makes, ours
│   │                             (Docs/spec/libamfi.md)
│   ├── libsystem_sandbox/        clean-room sandbox library, ours (Docs/spec/libsystem_sandbox.md),
│   │                             and sandbox/private.h, the sandbox_check query
│   │                             dyld makes (Docs/spec/sandbox-private.md)
│   ├── libCrashReporterClient/   CrashReporterClient.h and its C stub
│   │                             (Docs/spec/crash-reporter-client.md)
│   │                             (the static variants dyld and libdyld link build
│   │                             from these trees too: libmach_o, libdyld, libc_dyld
│   │                             from Libc, libplatform_dyld, libpthread_dyld,
│   │                             libsyscall_static, libcorecrypto_static,
│   │                             libclosure_static, libmalloc_static,
│   │                             libpthread_static, libsystem_m_static,
│   │                             libsystem_sandbox_static, libcxx_static,
│   │                             libcxxabi_static and compiler-rt_static; for
│   │                             commands, libapfs_static from Kernel/libapfs)
│   ├── AvailabilityVersions/     Availability.h and its family, Apple's, generated
│   ├── AppleFeatures/            AppleFeatures.h, ours (Docs/spec/AppleFeatures.md)
│   ├── architecture/             architecture/arm/asm_help.h, ours (Docs/spec/architecture-arm-asm_help.md)
│   ├── CarbonHeaders/            MacTypes.h and its family, Apple's (CarbonHeaders-headers)
│   ├── libdispatch/              Apple's libdispatch; libdispatch-headers so far
│   ├── libsystem_m/              Darwin math entry points and fenv, ours (Docs/spec)
│   ├── libkeymgr/                keymgr, ours, clean-room (Docs/spec/keymgr.md)
│   ├── msun/                     FreeBSD msun, vendored for libsystem_m
│   ├── TargetConditionals/       TargetConditionals.h, ours (Docs/spec)
│   ├── SystemVersion/            SystemVersion.plist, which forge writes (ADR-841):
│   │                             a manifest only, no folder
│   │                             (a project's installed headers are a component built
│   │                             from its tree: Libc-headers, libcxx-headers,
│   │                             libsystem_m-headers, liblaunch-headers, dyld-headers,
│   │                             libclosure-headers, libmalloc-headers,
│   │                             libplatform-headers, libpthread-headers, objc4-headers,
│   │                             libSystem-headers, libsystem_trace-headers,
│   │                             libsystem_coreservices-headers, libmacho-headers,
│   │                             libxpc-headers, libunwind-headers,
│   │                             libcommonCrypto-headers, libDER-headers)
│   │                             (objc4-trampolines is a second library from objc4's tree)
│   ├── libsystem_trace/          os/log.h and the clean-room logger, ours (Docs/spec/libsystem_trace.md)
│   ├── libcache/                 clean-room cache library, ours (Docs/spec/libcache.md)
│   ├── libedit/                  Apple's libedit-65 line editing and history, vendored
│   ├── ncurses/                  Apple's ncurses-79, widec libncurses.5.4.dylib (Docs/spec/ncurses-26.5.md)
│   ├── libutil/                  Apple's libutil-73, libutil.dylib (humanize_number and friends)
│   ├── libxo/                    libxo 1.6.0, libxo.dylib (text, XML and JSON output of wc and df)
│   ├── zlib/                     Apple's zlib-100.120.1, libz.1.dylib
│   ├── bzip2/                    Apple's bzip2-49, libbz2.1.0.dylib
│   ├── xz/                       XZ Utils v5.8.1, 0BSD parts only, liblzma.5.dylib
│   ├── libcommonCrypto/          Apple's CommonCrypto, vendored
│   ├── libaudiocore/             samples, formats, mixing and rates, libaudiocore.a, ours (ADR-1232)
│   ├── libalac/                  Apple Lossless, libalac.a, after Apple's code (ADR-1254)
│   ├── libaac/                   AAC, libaac.a, ours (ADR-1256)
│   ├── libmp3/                   MP3 and its older layers, libmp3.a, ours around minimp3 (ADR-1255)
│   ├── minimp3/                  minimp3, the decoder in libmp3, CC0-1.0, vendored
│   ├── libaudiofile/             sound files, libaudiofile.a, ours (ADR-1242)
│   ├── libDER/                   Apple's DER reader of 2018 and our patches, libDER.a (ADR-521)
│   ├── libcopyfile/              Apple's copyfile, vendored
│   ├── libmacho/                 clean-room libmacho, ours (Docs/spec/libmacho.md)
│   ├── libremovefile/            Apple's removefile, vendored
│   ├── libsystem_asl/            Apple's syslog, vendored for libsystem_asl
│   ├── libsystem_collections/    our component folder; sources in Libc/collections
│   ├── libsystem_configuration/  our component folder; configd is in Services/configd
│   ├── libsystem_coreservices/   clean-room coreservices library, ours (Docs/spec/libsystem_coreservices.md)
│   ├── libsystem_darwin/         our component folder; sources in Libc/libdarwin
│   ├── libsystem_dnssd/          our component folder; mDNSResponder is in Services/mDNSResponder
│   ├── libsystem_info/           Apple's Libinfo, vendored
│   ├── libsystem_notify/         our component folder; Libnotify is in Services/Libnotify
│   ├── libunwind/                LLVM libunwind, vendored
│   ├── libxpc/                   clean-room XPC library, ours (Docs/spec/libxpc.md)
│   ├── ICU/                      Apple's ICU: libicucore and its data, vendored (Manifests/ICU)
├── Frameworks/                   → /System/Library/Frameworks
│   ├── AppKit/                   Objective-C (CFNetwork joins it when written)
│   ├── Foundation/               Objective-C root classes (include/Foundation, src)
│   ├── CoreFoundation/  CoreGraphics/  CoreText/  Security/    C
│   ├── IOSurface/                pixels that processes share (ADR-660)
│   ├── QuartzCore/               Core Animation: a C core (src/model), Objective-C classes over it
│   └── IOKitUser/                builds IOKit.framework
│                                 (CoreFoundation-headers, Foundation-headers,
│                                 IOSurface-headers, Security-headers,
│                                 IOKitUser-headers and QuartzCore-headers stage
│                                 their framework headers)
├── PrivateFrameworks/            → /System/Library/PrivateFrameworks (SkyLight)
│   └── SkyLight/                 the window server: SkyLight.framework is its client half
│                                 (SkyLight-headers stages its headers)
├── Services/                     launchd, WindowServer, cfprefsd, notifyd, configd
│   ├── configd/  launchd/  Libnotify/  mDNSResponder/   the ones the 26.5 release publishes
│   ├── kernelmanagerd/           ours: tells the kernel that every driver personality is there
│   └── WindowServer/             our own, with SkyLight's server half
├── Commands/                     → /bin, /sbin, /usr/bin, /usr/sbin, /usr/libexec
│   └── adv_cmds/  apfs_cmds/  diskdev_cmds/  file_cmds/  IOKitTools/  kext_tools/
│       launchctl/  misc_cmds/  mount_tmpfs/  network_cmds/  shell_cmds/  system_cmds/  text_cmds/
├── Applications/                 Finder, Dock, Terminal, System Settings equivalents
├── Manifests/<component>/        manifest.toml, PROVENANCE, patches/ and any source of
│                                 ours that belongs to an upstream component
├── SDK/                          generates MacOSX.sdk (headers and .tbd) from Frameworks/
├── Toolchain/                    the shipped compiler: LLVM, ld64, mig, iig, codesign
├── Tools/                        the build harness
│   ├── apfs/                     the owner-run APFS corpus maker
│   ├── ci/                       the gates
│   ├── forge/                       the build orchestrator
│   ├── kernelcache/              the boot collection builder (ADR-84)
│   ├── objctest/                   compiles Apple's tests of objc4 (ADR-271)
│   ├── tcsign/                     the build-time trust cache signer (ADR-165)
│   ├── mig/  iig/                generators (mig's build is in Manifests/mig)
│   ├── xnu-setup/                the host tools xnu's build runs: setsegname,
│   │                             kextsymboltool, installfile, newvers, plutil
│   ├── fetch/                    pinned downloads
│   └── toolchain/                buildtools, byacc, bmake, chimerautils, compiler-rt-kext,
│                                 config, ld64, libdispatch, llvm, unifdef
├── Tests/
│   ├── conformance/<Framework>/  behavior tests run on macOS and on GRAPHYX
│   ├── apps/                     the app corpus with launch scripts
│   └── gates, host, kexts, forge, tools, boot, iig, probes, fixtures, images, toolchain, userland
└── Images/                       not created yet: assembled OS images
```

Rules that keep it clean:

- One framework is one directory, one install name, one test suite.
- A component folder is the project root: for an adopted project, exactly the
  tree `VENDORS` pins, with its own licence file and without the `prune` paths.
  There is no `upstream/` level and no `Vendor/` staging folder.
- Everything of ours about a component is in `Manifests/<component>/`: the build
  manifest, the provenance, the patch series and any source beside the project.
  Third-party trees are never edited.
- `Tools/toolchain/<tool>/` is the exception: a stage-1 recipe keeps its manifest
  and `_PROVENANCE` beside its scripts (ADR-71).
- Empty directories that the target needs but no component fills yet are
  declared `dir` in `Tools/ci/layout.txt` and carry a README saying what lands
  there.
- The language follows Apple: kernel and CoreFoundation/CoreGraphics in C,
  Foundation and AppKit in Objective-C, SwiftUI and newer frameworks in Swift.
- Public class names, selectors, symbols and install names are Apple's exactly.
- Behavior is learned from documentation and observation, never from
  disassembling Apple binaries.

## 4. Languages, ABI and provenance

- C for the kernel, Mach and BSD layers, CoreFoundation, CoreGraphics, libc.
- Objective-C (objc4 ABI) for Foundation, CFNetwork, AppKit and the private frameworks.
- Swift for SwiftUI and the newer frameworks, against the swift.org runtime.
- C for daemons, commands, and the tools and tests that belong to the system; Rust only in the
  build tools that already use it (ADR-271).
- Every adopted tree has a `PROVENANCE`: upstream URL, tag, commit, license,
  and the list of local changes. `forge vendors check` holds the tree to its pin.
- New code written for GRAPHYX is BSD-2-Clause.

## 5. Licenses and the clean-room boundary

Decided 2026-12-13; recorded in DECISIONS.md.

| License | Status |
|---|---|
| APSL-2.0 (and APSL-1.x for old drivers) | Accepted, for Apple open source |
| BSD, MIT, ISC, Apache-2.0 (with or without LLVM exception), zlib, FTL, Unicode, public domain | Accepted |
| GPL, LGPL, AGPL (any version, even "with exception" build files) | Rejected everywhere: source, scripts, generated files |
| MPL-2.0, CC-BY-SA and other copyleft | Rejected unless a dated DECISIONS.md entry admits it |

GPL projects (GNUstep, Darling, Linux, GNU tools) may be studied for design only,
clean-room: write a plain-language spec in `Docs/spec/` first, then implement from
that spec and public documentation. No copying, no translation, no reuse of
tables, constants or structure. The license gate scans for GPL text and for the
prohibited programs.

## 6. Waves

The work is split into waves; each ends with something that runs and is checked.
Wave 0 is structure only (this document): the tree, the gates, the build paths,
no features. Wave 1 links a kernel and boots it. Wave 2 builds the dynamic
runtime. Wave 3 puts user-space on it. Wave 4 is graphics and real hardware.
Wave 5 is arm64 and Apple Silicon. STATUS.md records what each wave has left.

## 7. Keep, move, rewrite

- **Keep:** xnu and its patch series, libcc_kext, the forge harness and its gates,
  the boot chain, the ObjC object-model tests.
- **Move:** `Foundation/*` to `Libraries/*`; adopting trees into their own
  component; the C framework prototypes to `Docs/design/archive/c-prototype/`.
- **Rewrite:** AppKit and Foundation in Objective-C, starting from the archived
  demos and swift-foundation as an allowed seed; CoreFoundation replaced
  by a current CF; the SDK generated from the frameworks rather than hand-kept.
