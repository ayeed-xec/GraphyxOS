<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Swift: runtime, standard library and concurrency

The goal: a command-line Swift program that Apple's `swiftc` compiled on a normal Mac for
macOS 26 runs on GRAPHYX unchanged, on x86_64 and arm64, on our own build of the public
Swift source. This is the design of subsystem S16 of
[../design/archive/SYSTEM-DESIGN.md](../design/archive/SYSTEM-DESIGN.md); where the archive
differs, this document holds. The decisions are ADR-550 to ADR-566. The work is ordered in
"Step plan" below. No library is linked yet; what was tried is in "The first build".

The names that differ from macOS are in [Swift-exports.md](Swift-exports.md), and every
function Swift needs from the system is in [Swift-needs.md](Swift-needs.md).

## Sources

The probes ran on macOS **26.3 (25D125)**, not on the 26.5 target
(`macos.target-match: no`). Rows for x86_64 ran under Rosetta (`translated=1`); they are
recorded and settle no x86_64 claim.

| Id | Source |
|---|---|
| O1 | probe `Tests/probes/swift/libraries` (R70), macOS 26.3 (25D125), Mac15,6, output `Tests/probes/results/20261230T181546Z-Mac15,6-25D125-disk.txt` |
| O2 | probe `Tests/probes/swift/values` (R71), same machine and file |
| O3 | probe `Tests/probes/swift/objc` (R72), same machine and file |
| O4 | probe `Tests/probes/swift/concurrency` (R73), same machine and file |
| N1 | names compared with the macOS 26.5 SDK (25F70) on a Mac, under ADR-13: `Swift-exports.md` |
| N2 | the compiler named in the header of the 26.5 SDK's Swift module interface |
| S1 | `swiftlang/swift` at `swift-6.3.2-RELEASE`, read as source |
| S2 | the public swift-6.3.2-RELEASE macOS toolchain, run and read on the Mac |
| T1 | trials on the Mac, described where they are used |
| T2 | trials on Linux x86_64 with the pinned compiler, described in "The first build" |

## Behavior

### The libraries macOS has

1. Swift's libraries are in `/usr/lib/swift`, named `libswift<Module>.dylib`; a module
   whose name starts with an underscore keeps it (`libswift_Concurrency.dylib`). (O1)
2. `libswiftCore` has current and compatibility version 0.0.0. The other Swift libraries
   have compatibility version 1.0.0 except `SwiftOnoneSupport`, which has 0.0.0. (O1)
   Programs linked against the 26.5 SDK record 0.0.0 for `_Concurrency` and
   `_Builtin_float`, so 26.5 may differ from 26.3 here: `pending-probe`
   `swift/libraries:link` on 26.5. (T1)
3. `_SwiftStdlibVersion` on macOS 26.3 is 6.2.0. (O2)
4. The 26.5 SDK's Swift interface was written by Swift **6.3.2** (swiftlang-6.3.2.1.2).
   So macOS 26.5 most likely ships a 6.3.2 runtime. That is a conclusion, not an
   observation: `pending-probe` `swift/values:version` on 26.5. (N2)
5. On macOS `libswiftCore` also names Foundation, CoreFoundation, `libswiftObjectiveC` and
   `/usr/lib/libswiftPrespecialized.dylib`. The public build of the same source names only
   libc++, libSystem and libobjc. (O1, S2)

| Library | Version in 26.3 | Exports arm64 | Exports x86_64 |
|---|---|---:|---:|
| `libswiftCore` | 0.0.0 | 15009 | 14869 |
| `libswiftSwiftOnoneSupport` | 0.0.0 | 1365 | 1365 |
| `libswift_Concurrency` | 0.0.0 | 1224 | 1224 |
| `libswift_StringProcessing` | 0.0.0 | 373 | 373 |
| `libswift_RegexParser` | 0.0.0 | 2557 | 2557 |
| `libswiftRegexBuilder` | 0.0.0 | 207 | 207 |
| `libswiftSynchronization` | 0.0.0 | 228 | 226 |
| `libswiftObservation` | 0.0.0 | 50 | 50 |
| `libswift_Builtin_float` | 0.0.0 | 16 | 23 |
| `libswiftObjectiveC` | 951.1.0 | 81 | 81 |
| `libswiftDispatch` | 56.0.0 | 743 | 743 |
| `libswiftDarwin` | 347.40.2 | 154 | 154 |
| `libswiftCoreFoundation` | 120.100.0 | 153 | 154 |

The results file has every library, link and re-export, with a hash of each export list.

### What a program links

6. A program that only prints links `libSystem` and `libswiftCore`. `import Darwin` adds
   `_Builtin_float` weakly. `import Dispatch` adds `Dispatch`, and weakly `ObjectiveC` and
   `_Builtin_float`. `import Foundation` adds Foundation itself, and weakly
   `CoreFoundation`, `Dispatch`, `IOKit`, `ObjectiveC`, `XPC` and `_Builtin_float`; a
   program that uses `NSObject` from Swift links `ObjectiveC` strongly. (T1: `otool -L` on
   programs built by Apple Swift 6.3.3 for macOS 26.0, arm64)
7. Some `String` and `Collection` methods link `_StringProcessing`, even without a regex.
   The `values` probe does. (T1)
8. A weak library that is absent does not stop a program from starting. This is dyld's
   documented rule for `LC_LOAD_WEAK_DYLIB`. A strong one that is absent does.

### Why a macOS program accepts our library

9. dyld finds a library by its install name. Our dyld reads the compatibility version a
   program recorded and compares it with nothing (`Libraries/dyld/dyld/JustInTimeLoader.cpp`),
   so the versions of claim 2 are kept for parity and do not decide whether it loads.
10. The program binds each symbol to a library by name. The Swift ABI is stable on macOS,
    and the libraries are built with library evolution, so programs use only exported names
    and layouts that later versions keep.
11. The public 6.3.2 libraries prove this on a Mac. The three probe programs, compiled by
    Apple's `swiftc`, ran with `DYLD_LIBRARY_PATH` set to the public libraries. dyld's own
    log named the public `libswiftCore`, `_Concurrency` and `_StringProcessing` as loaded.
    On arm64, and on x86_64 under Rosetta, all three exited 0, and their output was the same
    as with Apple's libraries but for the version line (6.3.0 against 6.2.0). (T1) This
    used Apple's libSystem, libobjc and Foundation, so it says nothing about ours.

### Which names are missing

12. Against the 26.5 SDK, public 6.3.2 lacks 192 names of `libswiftCore` on both
    architectures, and no name of any other library we plan to build. Public 6.4.4 lacks
    the same 192, one more on x86_64 (`__swift_stdlib_strtof16_clocale`) and 5 of
    `libswiftRuntime`. (N1)
13. The 192 are ready-made copies of generic functions for common types and the entry points
    that select them, four pairs of `_StringGuts` helpers, `_availabilityNextMajorVersion`
    and `_swift_stdlib_CFStringCreateTaggedPointerString`. They are in no public release
    that was checked (5.5 to 6.4.4).
14. Nothing in the macOS 26.3 shared cache binds to any of the 192, nor did a test program
    with many collections, built for 13.0, 15.0 and 26.0 at `-O`, `-Osize` and `-Onone`.
    (T1) Other programs, and names looked up with `dlsym`, were not checked.

## What the runtime needs

This is the largest risk, so it was measured first.

### From libSystem, libobjc and libc++

Of 179 names from libSystem, 5 were missing; the table says where each is now (ADR-557).
All 55 from libobjc are there. All 21 from libc++, and the two more that our headers add, are in LLVM's own list of libc++'s names
for both architectures (`Libraries/libcxx/lib/abi`), which `Tools/ci/libcxx-exports.sh`
holds our libc++ to. No library uses ICU. Built with our headers the runtime uses 16 more
names, and all are there.

| Was missing | Used for | Now in | Needed in |
|---|---|---|---|
| `os_system_version_get_current_version` | the system version for old programs | `libsystem_darwin`, until R441 says where macOS has it | step 1 |
| `os_signpost_enabled`, `os_signpost_id_generate`, `_os_signpost_emit_with_name_impl` | tracing of the runtime | `libsystem_trace` | step 1 |
| `os_signpost_id_make_with_pointer` | tracing of tasks and actors | `libsystem_trace` | step 2 |

`os_system_version_get_current_version` is imported weakly, but
`stdlib/public/stubs/Availability.mm` calls it without a check, in
`_swift_stdlib_operatingSystemVersion`. Upstream keeps that entry for programs that inlined
an older `#available`; without the function such a program would jump to
address zero. The call does not look at the result, so a failure leaves the zeros it passed
in. In 6.3.2 `#available` itself takes another way: `__isPlatformVersionAtLeast` of compiler-rt, which
asks `_availability_version_check`. Our libdyld exports that. (S1)

A name that exists may still behave wrongly. The tests of step 1 cover what the runtime
relies on: `_dyld_register_func_for_add_image` and the objc image hooks,
`_dyld_lookup_section_info`, `malloc_size`, thread-local keys, `os_unfair_lock`, and the
objc hooks for class names and lazy classes.

### Headers

93 C++, Objective-C and C files of the 6.3.2 runtime were checked with the public
toolchain's clang (`-fsyntax-only`, arm64) against the GRAPHYX headers staged by forge.
(T1) 84 are accepted. The other 9 have these causes:

| Cause | Files | Answer |
|---|---:|---|
| `<os/signpost.h>` did not exist | 4 | added with the functions above ([os-signpost.md](os-signpost.md)) |
| `ImageInspectionMachO.cpp` uses `LLVM_ATTRIBUTE_WEAK` without its header when the private dyld headers are present | 1 | patch: include the header |
| `Actor.cpp` jumps over a variable when priority escalation is on | 1 | patch (ADR-558) |
| `NSCoder` is not declared | 2 | Foundation |
| `-[NSString decomposedStringWithCanonicalMapping]` is not declared | 1 | Foundation |

The flags were written by hand, not taken from a configured build. As a control, the same
command with the macOS SDK accepts all 93. x86_64 was not checked:
its headers were not staged. No Swift file has been compiled against the GRAPHYX headers.

The tree has no umbrella `Darwin` clang module, which `import Darwin` and the standard
library's own build need. Step 1 adds the module map to the SDK that forge writes.

### The first build

On Linux x86_64 (4 processors), with the pinned compiler archive (its SHA-256 checked) and
upstream's `Runtimes/Core` project, run by CMake 3.30.2 and Ninja against the headers that
forge stages for `arm64-graphyx`. (T2)

- The compiler accepts `arm64-graphyx-macosx26.5` and `x86_64-graphyx-macosx26.5`, and a
  file compiled for them sees `os(macOS)` and `_runtime(_ObjC)`.
- Every compile step of `libswiftCore` for arm64 passes: the runtime's C++ and Objective-C++
  files and the whole Swift module, with Objective-C interoperation and library evolution.
  `Swift.o` is 24 MB and defines 24,910 global names. The module files are written under the
  name `arm64-apple-macos`, the name a program built for macOS looks for.
- It passes only with these changes, none of them committed by the trial: tracing off
  (`os/signpost.h`), the include that `ImageInspectionMachO.cpp` lacks, and declarations of
  `NSCoder` and `-[NSString decomposedStringWithCanonicalMapping]`. With the include, the
  error about `_dyld_lookup_section_info` goes too; it was a consequence.
- The link was not tried: the stage-1 linker was not built on that machine yet. x86_64 was
  not built. Nothing was run.
- Time: about 1 minute for the C++ files and 5 minutes 31 seconds for the Swift module,
  which one compiler process builds. The build tree is 120 MB. The same machine was building
  LLVM at the time, so a runner should not be slower.
- Upstream's projects ask for CMake 3.29. The CI image has 3.28.3 (ADR-564).

### Objective-C, CoreFoundation and Foundation

The runtime does not link CoreFoundation or Foundation. It finds them while it runs: (S1)

| What | How | In our tree |
|---|---|---|
| `NSString`, `NSError`, `NSNull` | `objc_lookUpClass` | yes |
| `NSArray`, `NSMutableArray`, `NSDictionary`, `NSSet`, `NSEnumerator` | `objc_lookUpClass` | yes (F1b) |
| `NSProxy`, `NSBundle` | `objc_lookUpClass` | **no** |
| `-isNSString__` | sent to any object | **no** |
| `-newTaggedNSStringWithASCIIBytes_:length_:` | sent to a string class | **no** |
| `-compare:options:range:locale:` of `NSString` | message | **no** |
| `objectAtIndex:`, `getObjects:range:`, `getObjects:andKeys:count:`, `countByEnumeratingWithState:objects:count:` and the other collection methods | message | **no**; with the collections |
| `CFStringGetTypeID`, `CFGetTypeID`, `CFStringHashNSString`, `CFStringHashCString` | `dlsym` | yes |
| `NSIndirectTaggedPointerString` | class lookup | **no**; optional, the runtime tests for it |
| the `NSError` to `Error` conformances and `_getErrorDefaultUserInfo` | `dlsym` of Swift names | **no**; Foundation's Swift side |

"Yes" means that a definition is in the tree or in the export list. "No" for a method means
that a search of CoreFoundation, Foundation and objc4 found no definition.

`swift_stdlib_connectNSBaseClasses` needs `NSArray`, `NSMutableArray`, `NSDictionary`,
`NSSet`, `NSString` and `NSEnumerator` together. If one is absent it reports failure, and
Swift's collections and strings do not become `NSArray` and the like. It connects them in the
order Array, MutableArray, Dictionary, Set, String, Enumerator and stops at the first class
that is absent, so today, without `NSArray`, none is connected. The caller checks the answer
only in debug builds of the library. A release build goes on and sends the object messages
that its class does not have, which by the source ends in an unrecognised selector. This was
read, not run. (S1)

## State and formats

### Build

| Item | Value |
|---|---|
| Source | `https://github.com/swiftlang/swift`, tag `swift-6.3.2-RELEASE` |
| Commit | `cd8d8ad0019e4e291906b311e0d25d7039cddc9c` |
| Tree | `52f2dc1b910d8e80ffe8722c549bd127468a26f4` |
| Regex source | `swift-experimental-string-processing`, commit `efe8986824694c53fd5e94a4c634f20b3682baeb` |
| Later: Foundation | `swift-foundation`, commit `dbacc67779dc0a41ddc9493acbaa332d76c9fb03` |
| Compiler | `swift-6.3.2-RELEASE-ubuntu24.04.tar.gz`, 1,069,546,899 bytes |
| Compiler SHA-256 | `827b2e935b52425068729d277148f286b37886231299d71f9136bcffd7084339` |
| Signing key | `52BB7E3DE28A71BE22EC05FFEF80A866B47A981F`, signature checked once on the Mac |
| Triples | `arm64-graphyx-macosx26.5`, `x86_64-graphyx-macosx26.5` |

A small module compiled by the 6.3.2 compiler for both triples gets `os(macOS)` and
`_runtime(_ObjC)` as an `apple` triple does. (T1, on the Mac)

### Libraries

In the order of building. Every one is installed in `/usr/lib/swift` with that install name.
"Compat." is the compatibility version on macOS 26.3; claim 2 says what is open. "Built by"
is the project under `Runtimes/` in the Swift source, or our own script where upstream has
none for macOS.

| Library | Compat. | Needs | Built by | Step |
|---|---|---|---|---|
| `libswiftCore` | 0.0.0 | libSystem, libobjc, libc++ | Core | 1 |
| `libswiftSwiftOnoneSupport` | 0.0.0 | Core | Core | 1 |
| `libswift_Builtin_float` | 1.0.0 | Core | Overlay | 1 |
| `libswiftObjectiveC` | 1.0.0 | Core, libobjc | our script | 1 |
| `libswiftDarwin` | 1.0.0 | Core, `_Builtin_float` | our script | 2 |
| `libswift_Concurrency` | 1.0.0 | Core, libdispatch | Core | 2 |
| `libswift_RegexParser` | 1.0.0 | Core | Supplemental | 2 |
| `libswift_StringProcessing` | 1.0.0 | Core, `_RegexParser` | Supplemental | 2 |
| `libswiftRegexBuilder` | 1.0.0 | Core, `_StringProcessing` | Supplemental | 2 |
| `libswiftSynchronization` | 1.0.0 | Core, Darwin | Supplemental | 2 |
| `libswiftObservation` | 1.0.0 | Core, `_Concurrency`, Darwin | Supplemental | 2 |
| `libswiftDispatch` | 1.0.0 | Core, `_Concurrency`, libdispatch | our script | 2 |
| `libswiftCoreFoundation` | 1.0.0 | Core, CoreFoundation | our script | 2 |

Darwin is first in step 2 because the sources of `Synchronization` and `Observation` import
it, and upstream's build of `Synchronization` looks for `libswiftDarwin.tbd` and
`Darwin.swiftmodule` in the SDK. The compiler imports `_Concurrency` and
`_StringProcessing` into every program, but a program links them only if it uses them, so
the programs of step 1 must not (claims 6 and 7).

### Overlays

| Library | Public source |
|---|---|
| `ObjectiveC` | our pinned `Libraries/objc4/ObjectiveC/ObjectiveC.swift` |
| `Dispatch` | our pinned `Libraries/libdispatch/src/swift` |
| `_Builtin_float` | swift 6.3.2, `ClangOverlays` |
| `Darwin` | `Darwin.swift.gyb` and `MachError.swift`, last in swift 6.2.x; gone in 6.3.2 |
| `CoreFoundation` | last in swift 5.3.3 |
| `_DarwinFoundation1` to `3`, `_errno`, `_math`, `_signal`, `_stdio`, `_time`, `sys_time`, `unistd` | none found |
| `System`, `XPC`, `IOKit`, `os` | none found in the repositories that were checked |

On macOS `libswiftDarwin` re-exports `_Builtin_float` and `_DarwinFoundation1` to `3`, and
the small ones re-export `_DarwinFoundation1` (`_errno`, `_math`), `2` (`_stdio`, `_time`,
`sys_time`) or `3` (`_signal`, `unistd`). (O1) What was left out of `Darwin` in 6.3.2 is
probably in them; step 2 compares the names before it writes a design for them.

## Step plan

Each row is one pull request on `wp/swift-runtime`, merged before the next begins. "Cost"
is what it adds to one CI run on a standard runner; numbers marked "trial" come from "The
first build" and are replaced by the first CI run's.

### Step 1

| | Contains | Needs | Cost |
|---|---|---|---|
| A | This plan, ADR-564 to ADR-566, corrections to this spec | nothing | none |
| B | `<os/signpost.h>` and its four functions in `libsystem_trace`, with the socket test of ADR-557; `os_system_version_get_current_version` | A | the normal run |
| C | The pins in `VENDORS` (swift, swift-experimental-string-processing) and of CMake; `Tools/toolchain/swift` (fetch, key, build); `Manifests/swift` with the patch series; forge's target recipe (ADR-565); `stage1-swift.yml` (ADR-566). Builds Core, SwiftOnoneSupport, `_Builtin_float` and ObjectiveC for both architectures | B; the two Foundation declarations below | about 15 minutes for each architecture when the key changes (trial: 7 for Core alone), a restore otherwise; under 100 MB of cache for each architecture |
| D | The export comparison in `Tools/ci`; a Swift hello and the `values` program in the userland image on both architectures; the tests of `#available` and of the system version; a program that weakly loads an absent library | C | two more programs in the userland boot test |
| E | The 192 names (ADR-555) | D | a longer Swift compile; measured there |
| F | The tests of upstream's suites that can run in the image, each one left out with its reason; the start cost of ADR-563 and the tracing cost of ADR-557, measured | D | a boot test of its own group; measured there |

Foundation's headers must declare `NSCoder` (a forward `@class` is enough for the runtime)
and `-[NSString decomposedStringWithCanonicalMapping]` before C builds. Both are
Foundation's; its branch adds them, or C does if that branch says so.

### Step 2

One pull request for each library, in the order of "Libraries": Darwin, `_Concurrency`,
`_RegexParser` with `_StringProcessing` and `RegexBuilder`, Synchronization, Observation,
Dispatch, CoreFoundation. Each has its tests, and its names compared with the probe's
export count. The first one brings the `Darwin` module map into the SDK: no source of step 1
imports it. `_Concurrency` also has the tests of ADR-558 on 1, 2, 4 and 8 processors.
The step is eight libraries and was one row in the first design; it is split so that
each part can be reviewed and its CI cost seen alone.

### Step 3: the Swift part of Foundation

Two real programs, `xcbeautify` and `dockutil` (Homebrew's builds), bind 78 Swift names in
`Foundation.framework` itself and 49 in `libswiftFoundation.dylib`, by their bind tables;
neither was run. The step comes after `_Concurrency` and `_StringProcessing`. This work has the
Swift sources and their build, which gives one static library for each architecture. The
Foundation work has the framework, its manifest and its exports, and links that library in;
`libswiftFoundation.dylib` re-exports the framework (ADR-560). Each side is one pull request,
this one first.

These points are settled before any code:

| Point | Known now | Open |
|---|---|---|
| Sources and licences | `swift-foundation` at the commit in "Build" (`LICENSE.md`: Apache-2.0). For the bridges, `stdlib/public/Darwin/Foundation` of Swift 5.2.5 (Apache-2.0 with the runtime library exception, read from `URL.swift`) | The licence line of each file used, and `swift-collections` 1.1.6, which 25 files import |
| Which source has which name | nothing measured | A table of the 127 bindings by exact mangled name: its source, and the Objective-C classes it needs. What no public source has is written from the public documentation |
| One ICU, not two | `swift-foundation` calls 156 ICU functions, and our `libicucore`, built for arm64, exports all of them. The module it imports them from is `FoundationICU`; a module map of that name over our headers takes the place of `swift-foundation-icu` | Whether each behaves as that package's version does |
| Size and start time | nothing measured; the sources are about 108,000 lines, and every program that loads Foundation pays for them | Both, before and after, with the limit we accept |

### The proof on a Mac

Request R440 is a probe the owner runs on a Mac. It compiles small programs there with
Apple's `swiftc`, records what each links and prints, then boots a GRAPHYX image with them
and compares the output. The programs stay on the Mac (ADR-561). Without a Mac, CI can show
the same source compiled by the pinned compiler, the export names, and the install names;
it cannot show that Apple's own code generation binds to our library.

## Points from the review of the design

| Point | Answer | Affects |
|---|---|---|
| The Combine import | Only `Schedulers+DispatchQueue.swift` of the Dispatch overlay imports Combine. Combine has no public source, so that file is not built, and the names it would export are listed as missing with this reason. Real programs load Combine weakly (one of the two in step 3 binds 6 names); it stays absent, and D of step 1 tests that a weakly loaded library that is absent gives null names, as on macOS. No source of step 1 imports it | Dispatch, step 2 |
| Bridging needs more of Foundation than F1b | The table "Objective-C, CoreFoundation and Foundation" lists each class and message. Until all are there, the bridging tests are listed as not passing with the missing name as the reason (ADR-556); no test is removed and Swift gets no replacement | F of step 1, and Foundation |
| The size of step 2 | One pull request for each library, above | step 2 |
| Public sources that are missing | "Overlays" names them. Darwin and CoreFoundation get a pin of the last public source. The small re-exporting libraries and `System`, `XPC`, `IOKit`, `os` get a design before they are built, and until then they are absent, which a weak link tolerates (claim 8) | step 2 |
| Private Apple modules the standard library's build expects | Core imports `SwiftShims` only, its own C headers, and builds without any system module (T2). `_Concurrency`, Synchronization and Observation import `Darwin`; they get the module map and our Darwin overlay, both from the first pull request of step 2. The C++ side uses private headers that are in our tree; the files they did not accept are in "Headers" | step 2 |

## Tests

- The probes `swift/values`, `swift/objc` and `swift/concurrency` become the programs of the
  userland image. The image is built from source in CI, on both architectures: the gate
  parts that build the kernel also build the image, so they restore the Swift libraries
  (ADR-566).
- The goal itself needs a program that Apple's `swiftc` compiled. No compiled program is
  committed, so that check runs on a Mac with a booted image, and its command and output go
  in the report (ADR-561).
- The public suites `test/stdlib`, `test/Interpreter`, `test/Concurrency/Runtime` and the
  runtime's unit tests, with a reason for each test left out.
- A test of `#available` with a version below, equal to and above 26.5, and a call of
  `_swift_stdlib_operatingSystemVersion`.
- An export comparison in `Tools/ci`, like `foundation-exports.sh`, against
  `Swift-exports.md`.

## Open points

- Everything measured by a probe is `pending-probe` on 26.5, and natively on x86_64:
  `swift/libraries:link`, `swift/libraries:exports`, `swift/values:version`,
  and every line of `swift/objc` and `swift/concurrency`.
- Whether the libraries that the Linux compiler builds link and run. It compiles all of
  `libswiftCore` for arm64 ("The first build"); the link, x86_64 and a run are C of step 1.
- Time and disk of the build in CI. The trial's numbers are in "The first build"; the first
  CI run replaces them.
- Which library has `os_system_version_get_current_version` on macOS and what it returns:
  `libsystem/signposts:owner` and `libsystem/signposts:version` (R441).
- What a program without Foundation gets when it casts a `String` or an `Array` to
  `AnyObject`, on macOS and on GRAPHYX. No probe asks it yet.
