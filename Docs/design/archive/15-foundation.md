<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# 15 — Lane B: Foundation, and how it lands in months, not years

Doc 14 sets the lane split. This doc is lane B's plan: what Foundation has to
answer, where the code comes from, how the work is cut so that parallel agents
can own it without touching each other's files, and what each cut has to prove
before it counts as done. Every number below was measured in this tree; the
commands are given so they can be re-derived.

The plan is built on one decision that removes most of the calendar: **lane B
adopts the `darwin` branch's Foundation and Apple's published CoreFoundation
and objc4, and writes only what they do not have.** The alternative — a
clean-room reimplementation — was the months-long item in doc 14's estimate and
buys nothing, because all three components are already published under
licences ADR-43 admits.

## 1. The demand, measured

Scanner: the compat-matrix `census()` reads each installed app's `LC_SYMTAB`
and attributes every undefined symbol to the provider dylib it names. 36 apps
on this machine, 33 scannable.

| Provider | Symbols imported | Apps | Swift-mangled | C/ObjC target | Supplied by `origin/darwin` | Missing |
|---|---:|---:|---:|---:|---:|---:|
| Foundation | 1,738 | 29 | 1,362 | 376 | 209 (55.6%) | 167 |
| CoreFoundation | 839 | 28 | 0 | 839 | 700 (83.4%) | 139 |
| libobjc | 7,117 | 27 | — | — | lane A | — |

| Classes | Demanded | Upstream | Absent |
|---|---:|---:|---:|
| Foundation `@interface` | 147 | 77 | 70 |
| CoreFoundation toll-free | 33 | 26 (Foundation side) | 7 |

Two corrections this measurement makes to the earlier estimate:

- **Foundation is not a 1,738-symbol job.** 1,362 of those symbols are
  Swift-mangled (`_$s…`), the ABI surface of `libswiftCore` and the Foundation
  overlay. They belong to the Swift-runtime rung. The reachable Objective-C
  target is 376 symbols, of which 209 exist today.
- **CoreFoundation is nearly done.** 700 of 839 symbols are already in the
  tree. Of the 139 "missing", roughly 60 are compiler artefacts
  (`___CFConstantStringClassReference`, `_OBJC_EHTYPE_$_NSException`,
  `__NSArray0__`, `__NSDictionary0__`) or Foundation-side constants Apple
  happens to build into CF (`_NSURLFileSizeKey`, `_NSCalendarIdentifierGregorian`).
  The genuine CF work is 34 symbols in four families.

The fill list, ranked by app count, is in §5. The largest single clusters are
`NSXPCConnection`/`NSXPCInterface`/`NSXPCListener`, `NSURLSession`, and the
AppleScript/scripting family (15 classes), and all three need a system service
rather than a class implementation — that is why a 143,766-line Foundation
still lacks them.

## 2. The supply, measured

`origin/darwin` at `b11ffb453d`, read with `git archive`, never checked out:

| Tree | Files | Lines | Licence |
|---|---:|---:|---|
| `Frameworks/Foundation` | 764 (356 `.m`, 377 `.h`) | 143,766 | MIT |
| `Frameworks/CoreFoundation` | 173 | — | APSL-2.0 |
| `Libraries/objc4` | 380 (`.mm`, `.h`, `.s`) | 52,216 | APSL-2.0 |

In the extracted Foundation tree, 657 files carry an MIT header, 232 the Apple
APSL-2.0 block, **0 carry a copyleft licence**, and 318 carry no per-file
header (the tree's `LICENSE.txt` is MIT; this is a header-style fact, not a
licence question). Foundation has 200 `@interface` declarations and 299 names
with an interface or implementation.

Apple's upstream CoreFoundation is separately fetchable here — CF-1153.18,
154 C/H files — which matters only if the darwin copy turns out to be stale.

## 3. What adoption costs, measured

A host clang spike on the extracted Foundation, no SDK, no build system, no
linking:

- **330 of 356 `.m` files compile** with
  `clang -c -std=gnu11 -fobjc-runtime=macosx-10.15 -fblocks` plus the tree's own
  `Headers` on the include path.
- **26 fail**, in four buckets: missing headers (13), missing Objective-C entry
  points (8), genuine upstream bugs (3), type mismatches (2).
- The three real bugs are one defect repeated: `NSCFString.m`,
  `NSDarwinString.m` and `NSString_isoLatin1.m` all reference a `cfinfo` ivar
  that no header declares, inside the `CF_STRING_VARIANTS` union.
- 41 `.m` files are excluded by the upstream `Makefile` itself, so 356 is
  already the subset that tree intends to build.

Verdict, and its limits: **compiling Foundation is days-scale.** Linking it
against our `libSystem` seam is untested and is the real unknown. The verdict
for CoreFoundation and objc4 is *not established* — objc4 is built by an
Apple-private build system and must be judged by its own spike.

## 4. Three architectures from day one

The requirement is arm64, x86_64 (amd64) and riscv64 on every commit, and that
changes both the gate and the adoption cost.

**In our own code**, there is nothing to defer: frameworks are portable C11
against the `libSystem` seam, and `Tools/ci/check-arch.sh` compiles every
`Frameworks/*/src/*.c` for all three targets and reads each object's header
back — Mach-O magic and cputype for arm64/x86_64, ELF `e_machine` for
riscv64 — rather than trusting the compiler's exit code. It then goes one step
further and *links* each architecture's objects together (every framework source
plus the objc4 substrate, against a stub standing in for `libSystem`) and fails
if any undefined symbol is not a framework cross-reference — so a call to
something the seam does not name is caught on the commit that adds it, not at
first real link (ADR-46). That last detail is
not pedantry: a compiler that exits 0 having written the wrong object format
would otherwise report a passing build of nothing, and for riscv64 that is
exactly what every released compiler does (ADR-44 records the measurement:
Apple clang 17 cannot target riscv64 at all, and LLVM 18.1.8, 21.1.6 and
22.1.6 accept `-target riscv64-graphyx-darwin` (same bytes as the `apple` vendor,
ADR-45) and write **ELF**,
`7f 45 4c 46`).

So ADR-44 splits the target in two, and the gate follows the split:

- **arm64, x86_64** — real Mach-O objects from `$CC` (default Apple clang,
  overridable), validated by magic `0xfeedfacf` and the arch's cputype, one
  `mach-o ok:` line per source. The Mach-O container is not a risk on these
  targets, so the compiler provides it.
- **riscv64** — the ISA and the seam, at the object level the LLVM RISC-V
  backend has always produced: every source compiles for the bare-metal
  triple `riscv64-graphyx-elf` and each object's ELF header is read back
  (ELFCLASS64, little-endian, `e_machine` `0xf3`), one `riscv-isa ok:` line
  per source. **LLVM is never asked for a riscv64 Mach-O container** — the
  measurement above says it would write ELF, and the RISC-V Mach-O object
  writer that landed upstream in 2026 (#177446 merged 2026-01-26, #178263
  merged 2026-02-02) is not reachable through any compiler this machine can
  run. That container is written by this tree's own ELF-to-Mach-O converter
  (B-2), fed the objects this gate proves.

The RISC-V-capable compiler resolves from `$HOST_LLVM`,
`~/.cache/graphyx/*/bin/clang`, `build/toolchain/*/bin/clang` or Homebrew;
when none is found the riscv64 leg prints one `skip:` line, and
`--require-riscv64` turns that skip into a failure. `--allow-missing-backend`
is accepted for compatibility with the older spelling and changes nothing.

**In the adopted code**, the audit is finite and enumerable — there is no
riscv64 anywhere in the five trees, not even a conditional:

| Gap | Size | Reference |
|---|---|---|
| `objc4/runtime/isa.h` packed-ISA bitfield | hard `#error` for an unknown arch; ~12 lines | arm64 block beside it |
| `objc-msg-riscv64.s` | absent | `objc-msg-arm64.s`, 907 lines |
| `objc-blocktramps-riscv64.s` | absent | `objc-blocktramps-x86_64.s`, 1,097 lines |
| `Foundation/NSObject/msgSendv-riscv64.s` | absent | `msgSendv-aarch64.s`, 86 lines |
| `forwarding.m` dispatch jump | one macro: `tail _objc_msgSend` | same file, other arches |
| Makefiles selecting asm unconditionally | objc4 + Foundation, ~4 lines | `Makefile` line 16 |
| CF endian branch keyed on `CpuArch == "x86_64"` | would silently pick the wrong Unicode mapping | `Frameworks/CoreFoundation/Makefile:112` |

arm64 is the opposite case: its assembly exists in the tree but **no Makefile
references it**, so arm64 is a wiring bug while riscv64 is a source gap.
x86_64 is the only configuration the upstream Makefiles actually build.

The architecture-conditional load, measured across the five trees:
`__LP64__` 154 hits, `__x86_64__` 67, `__i386__` 55, `__arm64__` 47, `__arm__`
43, endian macros 53, `__aarch64__` 1, `__riscv` 0.

## 5. The fill list

Ordered by app count, and by what it unblocks — not by size.

**B-F1: names and constants (first commit, days).** ~60 symbols, no behaviour:
`_NSKeyedArchiveRootObjectKey` (19), `_NSDebugDescriptionErrorKey` (11),
`_NSFileImmutable` (9), `_NSEdgeInsetsZero`/`_NSEdgeInsetsEqual` (8),
`_NSStringEncodingDetectionSuggestedEncodingsKey` (8), the `_NSURLError*`
keys, `__NSDictionaryOfVariableBindings` (7),
`_NSProcessInfoThermalStateDidChangeNotification` (13), `NSStringFromProtocol`
and `NSProtocolFromString` (10, 6). One header plus one `.m` per family.

**Ordering correction, found by trying to build it.** These are not C globals:
`NSDebugDescriptionErrorKey` is an `NSString *const`, so landing it needs a
string object to point at, which means CoreFoundation's `CFString` and the
`NSString` bridge exist first — either adopted (B-V then `Foundation/CF`) or
written. Starting B-F1 before that would produce either a header with no
implementation or a symbol pointing at memory that is not an object, and an app
that compares against it would crash rather than fail to link. The real order
is therefore **B-V → CF/string substrate → B-F1**, and only `NSEdgeInsetsZero`/
`NSEdgeInsetsEqual` (a struct and a function) can land without it.

**Landed.** That pair is in the tree: `Frameworks/Foundation` holds
`include/Foundation/Foundation.h` and `src/NSEdgeInsets.c`, `NSEdgeInsetsZero` is
an exported object (`nm` reports `_NSEdgeInsetsZero` as a defined symbol, not a
header constant) and the two functions are code. `Tests/apps/ui-runtime` — an
ordinary app compiled against the public header and linked to the framework
objects — checks `NSEdgeInsetsMake`'s argument order, equality and inequality,
and that `NSEdgeInsetsZero` is four zeros, taking the suite from 25 to 29
checks. `Tools/ci/check-arch.sh` compiles the new source for arm64 and x86_64 as
Mach-O and for riscv64 at the ISA level. The remaining ~56 B-F1 symbols are
`NSString *const` objects and stay blocked behind the CF/string substrate.

**B-F2: contained classes (bulk of the fill, weeks).** `NSUUID` (23),
`NSLayoutConstraint` (22 — needs the layout engine, so it is lane D), 
`NSJSONSerialization` (22), `NSConstantIntegerNumber` /
`NSConstantDoubleNumber` / `NSConstantFloatNumber` (17/14/9 — compiler
bridging), `NSRegularExpression` (12), `NSURLComponents` and `NSURLQueryItem`
(10 each), `NSISO8601DateFormatter` and `NSByteCountFormatter` (10 each),
`NSPointerArray`/`NSHashTable`/`NSPointerFunctions` (10/10/4),
`NSBlockOperation` (9), `NSProgress` (9), `NSDateInterval` (4).

**B-F3: subsystems, each its own decision and its own doc.**
`NSXPCInterface`/`NSXPCConnection`/`NSXPCListener` (10/7/1) — a Mach-port
protocol with a server side; `NSURLSession` +
`NSURLSessionConfiguration` (9/9) — needs the network stack and TLS;
AppleScript and scripting, 15 classes including `NSAppleEventManager` (21),
`NSAppleEventDescriptor` (15), `NSAppleScript` (9) — needs an Apple Event
layer from CoreServices; formatters and units (6 classes) — needs locale data.

**B-CF: CoreFoundation's real four.** `CFNotificationCenter` (6 symbols,
16 apps), `CFStringTokenizer` (3, 12), `CFAttributedString` (19, 9),
`__CFCopySystemVersionDictionary` + the `kCFSystemVersion*` keys (6, 11).
34 symbols total.

## 6. How the work is cut for parallel agents

Six cuts, disjoint paths, no shared file. Ownership is by directory, and the
contract between cuts is the public header: a cut may add to its own headers,
never to another's.

| Cut | Owns | Depends on | Its gate |
|---|---|---|---|
| B-V | `VENDORS` pins, `Tools/fetch/`, `Vendor/cocotron/foundation/`, `Vendor/apple-oss/corefoundation/`, `Vendor/apple-oss/objc4/` | W1's resolver for pins | `forge vendors check` holds every pinned tree; the vendored paths are skipped by every gate from VENDORS, not from a hardcoded list |
| B-S | `Foundation/libSystem/` (the seam) | — | `Tests/apps/ui-runtime` still builds with `-nostdinc` |
| B-F1 | `Frameworks/Foundation/src/` | B-S, B-CF | every constant resolves in an outside link test — geometry pair **landed**, `NSDebugDescriptionErrorKey` and `NSKeyedArchiveRootObjectKey` **landed** on the CF/string substrate; the rest of the `NSString *const` set waits on `__NSCFString` |
| B-F2 | `Frameworks/Foundation/src/classes/` | B-F1, B-S | per-class behaviour test, not a symbol-exists test |
| B-F3 | `Frameworks/Foundation/src/xpc/`, `…/urlsession/`, `…/scripting/` | B-S, lane D | protocol round-trip on the host |
| B-A | `Foundation/objc4/asm/`, `Foundation/objc4/include/objc/isa.h` (the runtime proper is B-V's `upstream/`) | B-V | `check-arch.sh` assembles all three substrates and reads the entry symbol back out of each object — **landed**; `Tests/apps/objc-msgsend` executes the arm64 thunk against a hand-built cache |
| B-CF | `Frameworks/CoreFoundation/` | B-S | a real compiler's string literal is read by our CFString — **landed**, `Tests/apps/cf-string` |

### What the three landings prove

**B-CF, the string substrate.** `Frameworks/CoreFoundation/src/CFString.c` reads
the `__DATA,__cfstring` ABI both compilers emit: the 8-bit form (`0x7c8`, a byte
length) and the UTF-16 form (`0x7d0`, a 16-bit-unit length). `_Static_assert`s
pin the 32-byte layout, so a field moving is a compile error rather than a
literal read as garbage. `Frameworks/Foundation/src/NSString.c` defines
`__CFConstantStringClassReference` strongly (CoreFoundation defines it weakly),
so in a Foundation program a literal's isa is our class object with
`NSStringClass` as its superclass. `Tests/apps/cf-string` (23 checks) compiles
a real Objective-C translation unit with clang, links it against our objects
with no Apple libobjc, and asserts both literal forms, the compare/hash
behaviour, the refcount contract, and both landed keys.

**B-A, the messengers.** `Foundation/objc4/asm/` holds `objc-msg-arm64.s` and
`objc-msg-x86_64.s` (derived from objc4's `Messengers.subproj`, APSL-2.0, deltas
recorded in the file) and `objc-msg-riscv64.s`, which upstream does not have and
which we wrote for the RISC-V calling convention. `check-arch.sh` assembles each
for its triple — Mach-O for arm64/x86_64, ELF for `riscv64-graphyx-elf` — reads
the cputype or `e_machine` back from the bytes, and reads `objc_msgSend` back out
of each symbol table, so an assembler that dropped `.globl` fails the gate.

**B-V, adoption.** The three upstream trees are vendored verbatim under their
component's `upstream/` and pinned in `VENDORS` by the tree id `origin/darwin`
gives them, so `forge vendors check` proves the copy is byte-identical to upstream
without fetching it again. No gate walks a vendored path by hand: each reads
`VENDORS` through `Tools/ci/vendors.sh`.


Rules that keep parallel cuts from colliding, and that a reviewer can check:
each cut owns directories, not files; a cut that needs a seam function adds it
to `Foundation/libSystem` through B-S, never by editing another cut's header;
every cut adds its sources to its own `manifest.toml` with `state =
"incomplete"` until its gate passes; no cut may vendor a copyleft dependency
(ADR-17, ADR-43).

## 7. Milestones

| Milestone | What it proves | Gate |
|---|---|---|
| B-0 | Adoption is real, not aspirational | 330/356 Foundation `.m` compile on the host *(done)*; `check-arch.sh` green for arm64 + x86_64 Mach-O and riscv64 at the ISA/seam level *(done, strict mode, ADR-44)* |
| B-1 | The seam holds for a second consumer | adopted `Foundation` links against our `libSystem` describing only what it needs; no `E-LAYER` |
| B-2 | riscv64 is a port, not a rewrite | objc4 + Foundation build on all three triples; the tree's ELF-to-Mach-O converter feeds objects from this gate to a linked riscv64 image, and the dispatch thunk runs a message on qemu-riscv64 |
| B-3 | The fills start paying | B-F1 landed; `NSJSONSerialization` and `NSUUID` pass behaviour tests on the host |
| B-4 | A real app's Foundation needs are met | Keynote's 181 missing symbols down to the subsystem three (XPC, URLSession, Apple Events) |
| B-5 | Foundation is not the critical path | an outside `.m` app links and runs against our stack on the host |

## 8. Failure modes this plan expects

| Failure | Symptom | Response |
|---|---|---|
| Adoption compiles but will not link | undefined `_CFStringCreateWith…` from the adopted Foundation | B-S adds the seam symbols; if a symbol needs a service we own, it becomes an explicit `forge graph` edge, never a stub |
| A cut edits another cut's header | merge conflict in a shared comment | the ownership rule in §6; re-cut by directory |
| riscv64 thunk is wrong | messages dispatch on arm64 but crash on riscv64 | gate is qemu-riscv64 execution in B-2, not a compile check |
| Census grows with a new app | a fill list that is always behind | the census is re-run per release; B-F1's constants absorb most growth |
| Upstream tree is stale | missing classes Apple has since added | re-extract at a newer `darwin` commit; the census tells us which |
| riscv64 container writer is wrong | objects compile as ELF but a linked image never loads on riscv64 | the converter is B-2 work and gets its own probe; ADR-44 keeps LLVM out of that path |

## 9. What is not in this lane

Swift's ABI surface (1,362 Foundation symbols), AppKit's 181 classes, Metal,
the window server. Lane B's success is the moment Foundation stops being the
reason an app cannot start; it never makes a Mac app run on its own.

## 10. Reading 346,045 lines, and what "parity" is a number for

The adopted trees are large enough that "review the code" is not a task anyone
can complete: 346,045 inserted lines, 1,347 files across four trees. Reading
them by hand would take months and find nothing, because they are not our code —
`VENDORS` pins each tree by id, so the bytes are exactly what upstream wrote.
A defect that survives byte identity is an upstream defect, and the way to find
it is to make it run, not to read it.

So "proof-reading" here means four mechanical proofs, each of which is a gate
that either passes or names what it found:

| Proof | What it establishes | Where it stands |
|---|---|---|
| P1 identity | The 346,045 lines are byte-identical to the pinned upstream trees | done — `forge vendors check`, 5 trees match their pins |
| P2 compile wall | Every adopted source compiles for the target runtime | 330 of 356 `.m`; 26 fail in 4 buckets (§3) |
| P3 link wall | Every symbol the adopted trees need resolves to our seam or a declared cross-framework edge | not started; this is B-1 |
| P4 behaviour | The code does what it claims, not merely that it builds | not started; upstream ships its own test trees |

P2 and P4 are the only ones that can find a bug in the lines themselves, and
both are executable: a file that does not compile names its missing header or
symbol, and a test that fails names its assertion. That converts 346,045 lines
into a bounded work list measured in tens of items, not thousands.

### The vintage, measured

Measured against the SDK this machine ships
(`/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk`), Foundation side:

| | Current SDK | Adopted tree | Gap |
|---|---:|---:|---:|
| `NS*` class headers | 169 | 108 | 61 |
| Declared methods and selectors | 2,823 | 2,002 | 821 |
| `@protocol` declarations | 69 | 12 | 57 |

The adopted Foundation is the MIT reimplementation whose file headers date from
2006–2009 — a 10.6-era surface — while CoreFoundation is Apple's 2015
open-source drop and objc4 is of the same vintage. The tree is therefore not a
stale copy of a modern Foundation; it is a working 10.6-era Foundation. Parity
with a current SDK is work that has never been done, not work that has drifted.

That matters for the target. `13-toolchain-sdk.md:59` records the compatibility
claim as "macOS 10.15", and the compile spike already uses
`-fobjc-runtime=macosx-10.15`. Two different questions hide in "latest API":

- **ABI floor.** Which deployment target must an app have before our stack is
  honest about running it? 10.15 is the recorded answer, and it is the cheaper
  one: every SDK class the fills add below 10.15 is also needed above it.
- **API ceiling.** Which SDK does a developer compile against and expect to
  work? Every class added after 10.15 (61 headers above) is additional surface.

Recommendation, superseded by the owner on 2026-12-10: keep 10.15 as the ABI
floor and make the ceiling a measured curve rather than a promise — `P-1` below
emits the number each release, and §5's demand ordering decides what gets
written first. The owner has since gone further and set the **target** to the
full macOS 27.2 surface for every framework, so [08-frameworks.md]
(08-frameworks.md) §"Golden Gate parity" now carries the target: the
Objective-C surface fills to the 27.2 set — a class Apple documents for 27.2 is
in scope whether it arrived in 10.4 or 26.0 — and the Swift overlay remains the
permissive route for 27-era Swift API. 10.15 keeps one meaning only: the ABI
floor a prebuilt app may rely on. `P-1` and its gates are unchanged; they are
that plan's G-1 and G-4.

### The parallel cuts for this work

Disjoint directories, no shared file, and the same ownership rule as §6: a cut
adds to its own headers, never another's.

| Cut | Owns | Depends on | Gate |
|---|---|---|---|
| P-1 | `Tools/forge` parity command, `Docs/spec/parity/` | — | emits the class/selector/protocol table above from the live SDK and our headers; a re-run reproduces it |
| P-2 | `Frameworks/Foundation/patches/` — the 26 compile failures | P-1 for the bucket list | 356 of 356 `.m` compile; each patch names its bucket, no patch silences a diagnostic with a cast |
| P-3 | `Foundation/libSystem/` — the seam demand inventory | P-2 | adopted Foundation links; every undefined symbol is a seam function or a `forge graph` edge |
| P-4 | `Foundation/objc4/` spike and its `test/` runner | — | objc4 builds for the host triple and its own tests run under our messengers |
| P-5 | `Frameworks/CoreFoundation/src/` — the 34 symbols in §5 | P-3 | per-family behaviour test, not a symbol-exists test |
| P-6 | `Frameworks/Foundation/src/classes/` — §5's B-F2 | P-3, P-5 | per-class behaviour test; the census re-run shows the app count it unblocks |

Order: P-1 first, because it turns "parity" into a number that P-2, P-3 and P-6
can be measured against. P-2 and P-4 run together (both are compile walls, on
disjoint trees). P-3 follows P-2, since its symbol list is P-2's residue. P-5
and P-6 are independent of P-4.

None of these cuts may vendor a copyleft dependency (ADR-17, ADR-43), and none
may edit a vendored tree: deltas live in `patches/` and are applied by `patchseries`
to a build copy (`VENDORS`, lines 5–7).
