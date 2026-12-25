<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld source coverage

Pinned tree: `Libraries/dyld` (Apple dyld-1378, `VENDORS`, `PROVENANCE`).
Every source, flag, generated file and static archive of the macOS dyld
product is listed here. The survey was read with:

    forge xcode survey Libraries/dyld/dyld.xcodeproj/project.pbxproj dyld-mighty --platform macosx --arch x86_64
    forge xcode survey Libraries/dyld/dyld.xcodeproj/project.pbxproj dyld-mighty --platform macosx --arch arm64
    forge xcode survey Libraries/dyld/dyld.xcodeproj/project.pbxproj libmach_o --platform macosx --arch x86_64
    forge xcode survey Libraries/dyld/dyld.xcodeproj/project.pbxproj libmach_o --platform macosx --arch arm64

The `dyld` target is an aggregate; its native target is `dyld-mighty`, whose
product is `dyld` (MH_DYLINKER). It depends on the static library target
`libmach_o` (product `libmach_o.a`). Both architectures produce the same
source list and differ only in the per-arch `-Xclang -target-feature +mte`
flag on arm64.

The project uses Xcode 16 synchronized root groups, so `forge xcode survey` was
taught to expand `PBXFileSystemSynchronizedRootGroup` membership (the files
listed by each `PBXFileSystemSynchronizedBuildFileExceptionSet`, the attached
`libdyld_introspection` group and `platformFiltersByRelativePath`).

## Sources: dyld-mighty (41)

    common/AAREncoder.cpp
    common/CRC32c.cpp
    common/CachePatching.cpp
    common/Diagnostics.cpp
    common/DyldSharedCache.cpp
    common/FileManager.cpp
    common/MachOAnalyzer.cpp
    common/MachOFile.cpp
    common/MachOLayout.cpp
    common/MachOLoaded.cpp
    common/MetadataVisitor.cpp
    common/MurmurHash.cpp
    common/ObjCVisitor.cpp
    common/OptimizerSwift.cpp
    common/PerfectHash.cpp
    common/ProcessAtlas.cpp
    common/PropertyList.cpp
    common/SwiftVisitor.cpp
    common/TargetPolicy.cpp
    common/Utilities.cpp
    dyld/DyldAPIs.cpp
    dyld/DyldDelegates.cpp
    dyld/DyldProcessConfig.cpp
    dyld/DyldRuntimeState.cpp
    dyld/ExternallyViewableState.cpp
    dyld/JustInTimeLoader.cpp
    dyld/Loader.cpp
    dyld/PrebuiltLoader.cpp
    dyld/PrebuiltObjC.cpp
    dyld/PrebuiltSwift.cpp
    dyld/PremappedLoader.cpp
    dyld/RemoteNotificationResponder.cpp
    dyld/SharedCacheRuntime.cpp
    dyld/Tracing.cpp
    dyld/dyldMain.cpp
    dyld/dyldStartup.s
    dyld/glue.c
    libdyld_introspection/dyld_introspection.cpp
    lsl/Allocator.cpp
    lsl/PVLEInt64.cpp
    lsl/ProtectedStack.s

Left out of this target: the shared cache builder (`cache_builder/*`),
`kernel-collection-builder`, the `libdsc` and `libdyld_introspection_static`
archives (their code is compiled into the sources above or belongs to the
builder), `other-tools/*` (dsc_extractor and friends), and the Rosetta,
ExclaveKit, DriverKit and simulator paths (`SUPPORT_ROSETTA` and
`TARGET_OS_*` are off; no `Rosetta/Dyld/Traps.h` is needed).

## Sources: libmach_o (30, static archive `libmach_o.a`)

    mach_o/Architecture.cpp
    mach_o/Archive.cpp
    mach_o/BindOpcodes.cpp
    mach_o/ChainedFixups.cpp
    mach_o/CompactUnwind.cpp
    mach_o/DataInCode.cpp
    mach_o/DwarfDebug.cpp
    mach_o/Error.cpp
    mach_o/ExportsTrie.cpp
    mach_o/Fixups.cpp
    mach_o/FunctionStarts.cpp
    mach_o/FunctionVariants.cpp
    mach_o/GradedArchitectures.cpp
    mach_o/Image.cpp
    mach_o/Instructions.cpp
    mach_o/LazyLoadDylib.cpp
    mach_o/LinkerOptimizationHints.cpp
    mach_o/LoggingStub.cpp
    mach_o/Misc.cpp
    mach_o/NListSymbolTable.cpp
    mach_o/ObjC.cpp
    mach_o/Platform.cpp
    mach_o/Policy.cpp
    mach_o/RebaseOpcodes.cpp
    mach_o/SplitSeg.cpp
    mach_o/Symbol.cpp
    mach_o/Universal.cpp
    mach_o/UnsafeHeader.cpp
    mach_o/Version32.cpp
    mach_o/Version64.cpp

## Flags

`configs/base.xcconfig` (shared by both targets):

- `GCC_C_LANGUAGE_STANDARD = c2x`, `CLANG_CXX_LANGUAGE_STANDARD = c++20`,
  `GCC_ENABLE_CPP_EXCEPTIONS = NO`, `GCC_ENABLE_CPP_RTTI = NO`,
  `CLANG_CXX_STANDARD_LIBRARY_HARDENING = none`.
- `GCC_OPTIMIZATION_LEVEL`: `0` Debug, `s` Release;
  `DEBUG_INFORMATION_FORMAT`: `dwarf` Debug, `dwarf-with-dsym` Release.
- `OTHER_CFLAGS[arch=arm64*] = -Xclang -target-feature -Xclang +mte`.
- `USER_HEADER_SEARCH_PATHS = ./dyld ./common ./mach_o`,
  `SYSTEM_HEADER_SEARCH_PATHS = ./include`, `GCC_INLINES_ARE_PRIVATE_EXTERN = YES`.

`configs/dyld.xcconfig`:

- `PRODUCT_NAME = dyld`, `INSTALL_PATH = /usr/lib`,
  `ENTRY_NAME[sdk=macosx*] = __dyld_start`.
- `GCC_PREPROCESSOR_DEFINITIONS = DYLD_VERSION=$(RC_ProjectSourceVersion)
  BUILDING_DYLD=1 [DEBUG=1] _LIBCPP_NO_EXCEPTIONS=1` (plus
  `GCC_PREPROCESSOR_DEFINITIONS_FEATURES` from the optional
  `dyld_features.xcconfig`; no features file is committed).
- `OTHER_LDFLAGS = -e __dyld_start -Wl,-exported_symbol,__dyld_start
  -Wl,-exported_symbol,_lldb_image_notifier
  -Wl,-exported_symbol,_dyld_all_image_infos -Wl,-no_inits
  @$(DERIVED_SOURCES_DIR)/archives.txt -nostdlib -Wl,-dylinker
  -Wl,-dylinker_install_name,/usr/lib/dyld -Wl,-fixup_chains -Wl,-data_const
  -fapple-link-rtlib -Wl,-dirty_data_list,$(DERIVED_SOURCES_DIR)/dyld.dirty
  -Wl,-section_order,__TPRO_CONST,__data:__auth_got:__allocator`.
- `USER_HEADER_SEARCH_PATHS = ./dyld ./common ./libdyld $(DERIVED_FILE_DIR)`.

What `forge` emits for the `dynamic-linker` kind (ADR-132, ADR-133): `-arch`,
`-platform_version macos 26.5 26.5`, `-fixup_chains`, `-dylinker`,
`-dylinker_install_name /usr/lib/dyld`, `-e __dyld_start`, the `-exported_symbol`,
`-no_inits` and `-data_const` flags above. Apple's ld64 957.1 does not accept
`-dirty_data_list` or `-section_order` (and takes options as separate words,
never comma-separated), so those are dropped; `-nostdlib` and
`-fapple-link-rtlib` are clang driver flags, not ld64 flags.

## Generated files

- `$(DERIVED_SOURCES_DIR)/archives.txt` and `dyld.dirty`, written by the
  `configure archives` shell phase (`build-scripts/configure-dyld-archives.sh`).
  For macOS the script lists `${SDKROOT}/usr/local/lib/dyld/*.a`, excluding
  `libcompiler_rt` and `libunwind`, and adds `libCrashReporterClient.a` and
  `libcorecrypto_static.a` when present. forge passes the archives from the
  manifest's `deps.internal` directly instead of a response file.
- `$(DERIVED_FILE_DIR)/PrebuiltLoader_version.h`: upstream hashes the
  `dyld/PrebuiltLoader.h` record layout with Apple's clang (`-cc1
  -fdump-record-layouts`) against the macOS SDK. GRAPHYX stages
  `Manifests/dyld/include/PrebuiltLoader_version.h` (forge `stage` generate),
  a GRAPHYX-owned constant (`0x13780001`, dyld 1378 layout revision 1).
- `dyld.dirty` is the list of dirty-data symbols in `dyld/dyld.dirty`.

## Static archives dyld links

- `libmach_o.a` from the `libmach_o` target (30 sources above).
- `libc++.a` and `libc++abi.a` (`Manifests/libcxx`, `Manifests/libcxxabi`).
- `libCrashReporterClient.a`: implemented in `Libraries/libCrashReporterClient`
  from the pinned callers (`Docs/spec/crash-reporter-client.md`); its header
  is staged into dyld's `gen/` directory.
- Static variants of libsyscall (`libsyscall_static`), libplatform
  (`libplatform_dyld`), libpthread (`libpthread_static` and
  `libpthread_dyld`), Libc (`libc_dyld`), libsystem_m
  (`libsystem_m_static`), libmalloc (`libmalloc_static`) and compiler-rt
  builtins (`compiler-rt_static`), each built with the settings upstream's
  target uses (ADR-134).
- `libcorecrypto_static.a`, `libamfi` and `libsystem_sandbox_static`.

## Patches

`Manifests/dyld/patches/series` applies these to the pinned tree in order
(never edited in place):

- `exclavekit-unavailable`: defines the ExclaveKit-only `dyld.h` declarations
  as unavailable so the non-ExclaveKit build sees them.
- `linker-optimization-hints`: `mach_o/LinkerOptimizationHints.cpp` ships
  `valid()` without a body.
- `fixups-header`: `libdyld/utils.cpp` includes `"Fixup.h"`, which the
  dyld-1378 release does not ship; the header is added from the tree's own
  `Fixup.h` declarations.
- `write-chain-entry`: `PointerFormat::writeChainEntry()` is declared virtual
  in `ChainedFixups.h` with no base definition.
- `process-config-fcntl`: `DyldProcessConfig.cpp` uses `O_RDONLY`,
  `O_WRONLY` and `O_NOCTTY` without `<fcntl.h>`.
- `dyld-static-glue`: adds `dyld/dyldStaticGlue.cpp` and the `sStaticLinkAPIs`
  pointer `dyldMain.cpp` fills, because the dyld executable links the static
  Libc/libmalloc/libpthread archives and therefore cannot take the C API
  wrappers from `libdyld.dylib` (ADR-134). It also compiles
  `libdyld/ThreadLocalVariables.cpp` and `libdyld/threadLocalHelpers.s` into
  dyld and wraps the image-header, lazy-load and TLV-error entry points. It
  also names the Mach-O header symbol as `segment$start$__TEXT` (patch 0003),
  because the static `libmalloc` archive bounds its `__TEXT` segment with that
  symbol and ld64's synthesized boundary would move `__text` out of the slot
  the dyld layout requires.
- `dyld-static-libc-fallbacks`: removes `dyld/glue.c`'s fallback `fprintf`,
  `__stdoutp`/`__stderrp` and Block runtime symbols, which collide with the
  real `libc_dyld` and `libclosure_static` members the dyld executable now
  links (ADR-134).

## Missing headers, resolved in GRAPHYX

- `mach-o/compact_unwind_encoding.h`: LLVM libunwind's header; staged from the
  pinned llvm-project tree with the libc++ headers component
  (`Manifests/libcxx-headers`).
- `CrashReporterClient.h`: no source in the pinned trees; written in
  `Libraries/libCrashReporterClient` (BSD-2-Clause) after
  `Docs/spec/crash-reporter-client.md`.
- `mach-o/fat.h`: xnu's copy has no `fat_arch_64`; clean-room header in
  `Manifests/dyld-headers/include/mach-o/fat.h`
  (`Docs/spec/mach-o-fat.md`), staged by `dyld-headers`.
- `mach-o/ranlib.h`: xnu has none and Libc's lacks the 64-bit names;
  clean-room header in `Manifests/dyld-headers/include/mach-o/ranlib.h`
  (`Docs/spec/mach-o-ranlib.md`), staged by `dyld-headers`.
- `PrebuiltLoader_version.h` and `CrashReporterClient.h`: staged into
  `dyld/gen/` by `[[generate]]` rows in `Manifests/dyld/manifest.toml`.
- `liblibc/plat/dyld/exclaves_dyld.h`: ExclaveKit only; ExclaveKit,
  DriverKit and simulator paths are excluded from GRAPHYX builds.
- `System/sys/codesign.h`, `System/sys/csr.h`, `System/sys/reason.h`,
  `System/machine/cpu_capabilities.h`: from the xnu headers staged read-only
  from `Kernel/xnu`; `libamfi.h` is behind `__has_include(<libamfi.h>)`.
