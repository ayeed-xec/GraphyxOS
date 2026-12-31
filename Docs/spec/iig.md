<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Kernel: the `iig` interface generator

What `Tools/iig` accepts, what it writes and which name in the kernel each emitted
declaration answers. It is the contract between the tool (ADR-61), the vendored
`Kernel/xnu` tree and `Tests/iig/`.

## Sources

| Id | Source |
|---|---|
| M | `Kernel/xnu/iokit/DriverKit/Makefile:41-62` (inputs, flags, the `iig` invocation) |
| T | `Kernel/xnu/iokit/Tests/TestServices/Makefile:36` (the nineteenth input) |
| U | `Kernel/xnu/iokit/Kernel/IOUserServer.cpp` (what the kernel expects) |
| P | `Kernel/xnu/iokit/DriverKit/IORPC.h` (the message layout) |
| K | `Kernel/xnu/libkern/libkern/c++/OSMetaClass.h:1832-1856` (the method macros) |
| O | `Kernel/xnu/iokit/DriverKit/OSObject.iig:59-110` (the attribute vocabulary) |
| S | `Kernel/xnu/iokit/conf/files:13-30,114` (the `.iig.cpp` units the kernel compiles) |

## Command line

1. `iig --def <file>.iig --header <file>.h --impl <file>.iig.cpp --framework-name <Name>
   [options] -- <clang flags>` (M). `--def` is required and is the only input; `--header`
   and `--impl` each name one output and may be omitted; `--framework-name` names the
   framework the input belongs to and is recorded, not used for paths (M).
2. Every argument after the first `--` is handed to clang unchanged (M). Flags before
   the `--` that this tool does not know are accepted and ignored, so the kernel make
   line may grow without breaking the generator (M).
3. `--dump-model` writes the parsed model as text instead of generating anything; it is
   the input to the snapshots in `Tests/iig/model/`.
4. Exit status is 0 only when the input parsed with no clang error and every requested
   output was written. A clang error is fatal and leaves outputs untouched.

## Inputs

5. The 19 inputs are the 18 `Kernel/xnu/iokit/DriverKit/*.iig` (M) and
   `Tests/TestServices/TestDextRematch.iig` (T). They are parsed with the flags the
   makefile passes: `-x c++ -std=gnu++2b -D__IIG=1 -DDRIVERKIT_PRIVATE=1` and the
   include path (M).
6. The attributes that matter are the ones `OSObject.iig:59-110` defines: `KERNEL`,
   `NATIVE`, `LOCAL`, `LOCALONLY`, `REMOTE`, `LOCALHOST`, `INVOKEREPLY`, `REPLY`,
   `PORTMAKESEND`, `PORTCOPYSEND`, `TARGET`, `TYPE(C::M)`, `EXTENDS(C)`, `QUEUENAME(x)`
   and `NAME(x)` (O). They arrive in the AST as `annotate(...)` attributes, which is why
   the generator reads the AST rather than the tokens (ADR-61). A `TYPE` that names no
   message, in its own class or in an included one, is an error.
7. A `/*! @iig implementation ... @iig end */` block is copied verbatim into the
   `.iig.cpp`, after the header include, in file order (U).
8. `#define NAME value` in the input is carried to the header unchanged (O).

## Generated names

Each row is a name the generator emits and the line that needs it. `C` is the class
name and `M` the method name.

| Name | Kind | Needed by |
|---|---|---|
| `C_Methods` | macro, the public method declarations (`virtual M(args)`, `static M(args)`) | `OSMetaClass.h:1835`, pasted into the class body of every class in the set: the kernel's own code calls these names internally (`IOUserServer.cpp:343 UpdateReport`, `:181 Start`) and a kext overrides them |
| `C_KernelMethods` | macro, `_Impl`/`_Invoke`/`Dispatch` declarations | `OSMetaClass.h:1836` |
| `C_M_Args` | macro, the parameter list with names | `IOUserServer.cpp:263` via `DEFN`, `OSObject.iig:310`; not emitted for a `LOCALONLY` method |
| `C::M_Impl` | member function, under the parameters the kernel .cpp spells out | `IOUserServer.cpp:242` (`SetName_Impl(const char *)`), `:272`, `IOExtensiblePaniclog.cpp:149`; a `LOCALONLY` method is declared under its own name and implemented by the kernel (`IOUserServer.cpp:2422`, `:2074`); one of a class that a kext declares itself (a framework other than DriverKit) is not declared in the kernel |
| `C::M` | member function, forwards to `M_Impl` | the public name a kernel .cpp calls; kernel-to-dext marshalling is a later stage |
| `C::M_Invoke` | member function, unmarshals and calls `M_Impl` | the `Dispatch` this tool emits; not emitted for a `LOCALONLY` method |
| `C_M_ID` | `inline constexpr uint64_t` | `IOUserServer.cpp:3159` (dispatch by `msgid`); not emitted for a `LOCALONLY` method, which has no message |
| `C_Instantiate_ID` | not generated | `IOUserServer.h:56` supplies `OSObject_Instantiate_ID`; a second definition cannot coexist |
| `C_M_Msg`, `C_M_Rpl` | structs, `mach` + content | `IOUserServer.h:80-99` (the pattern), `P:184-191` |
| `C_M_Msg_Content`, `C_M_Rpl_Content` | structs | same |
| `C::Dispatch` | virtual member, `IORPC` switch | `IOUserServer.cpp:3159`, declared by `K:1830` |
| `struct C_IVars` | forward declaration only | `IOUserServer.cpp:195`, `:204`, `:216`, `:222` |
| `C::ivars` | `C_IVars *` member | `IOUserServer.cpp:1271`, `:1300` |
| `OSClassDescription_C` | table, `!KERNEL` only | `IORPC.h:237-268` |
| `OSAction` subclass per `TYPE(C::M)` | class | `IOUserServer.cpp:1271` (`getSuperClass() == OSTypeID(OSAction)`) |
| `C::CreateActionM` | member function | OSAction.h: an action whose message is the one `TYPE(C::M)` names and whose target is this method (`IOUserServer.cpp:3185`); xnu's `KERNEL` methods, and every `TYPE` method of a family's class |
| `OSDefineMetaClassAndStructors(C, Base)` | metaclass definition | `IOUserServer.cpp:1271` (`OSTypeID(OSAction)`) |

## Message IDs

9. A message ID is `iig::message_id("<C>::<M>")`: 64-bit FNV-1a of the signature, in
   one `constexpr` function behind one include guard (`#ifndef _IIG_MESSAGE_ID_H`), so a
   later stage can replace that function with a lookup in Apple's table without touching
   any other generated line. IDs are ours: not wire-compatible with Apple-built dexts
   (ADR-61).
10. The high half is not reserved. Dispatch matches the exact value, so a table swap
    changes both sites at once.

## Header layout (`--header`)

11. Order: the SPDX lines, the generated-by line, the guard, `<stdint.h>`, `<stddef.h>`,
    `<DriverKit/IOReturn.h>`, `<DriverKit/IORPC.h>`, the `.iig` includes of the input,
    an include of the header that defines each base class the input does not declare
    itself (`IODataQueueDispatchSource.iig:267` derives from `IODispatchSource` and
    includes only its own dependencies), the input's `#define`s, the input's own
    structs, typedefs, enums and constants, then a forward declaration for every class
    in the set. A `#define` comes before the decls because an enum is spelled with one
    (`IOUserClient.iig:71`).
12. `#if KERNEL`: for each class, `C_Methods` (the public declarations, pasted by
    `C_KernelMethods`' host class body and called by the kernel's own code),
    `C_KernelMethods` (`M_Impl`, `M_Invoke`,
    `virtual kern_return_t Dispatch(const IORPC rpc) APPLE_KEXT_OVERRIDE` for a class
    the kernel owns, whose header pastes this macro into the class body, `struct
    C_IVars;` and `C_IVars * ivars;`), and, for a class the kernel does not own, the
    class body
    itself built on `OSDeclareDefaultStructorsWithDispatch(C)`, with `C_Methods` and
    `C_KernelMethods` pasted inside it and `typedef <base> super;` (the kernel's own
    blocks spell the base that way, `IODataQueueDispatchSourceShared.h:37`). The half
    opens with `<libkern/c++/OSObject.h>` (the base of every class in the set) and then
    the kernel headers the input names in an `#if KERNEL` block or an `@iig
    implementation` body; a `DriverKit/` include the input names there is left to the
    `.iig.cpp`, because pulling a DriverKit header into this half re-enters
    `libkern/c++/OSObject.h:40` before it has declared `class OSObject`.
    A method in `C_Methods` that overrides a virtual of a base class (libclang's
    overridden cursors; `override=1` in the model dump) is declared with
    `APPLE_KEXT_OVERRIDE`, and so is every `Dispatch`: the kernel compiles these
    bodies with `-Winconsistent-missing-override` as an error, and the kernel's own
    declarations in the same class bodies carry the keyword. In the class body this
    tool writes, `C_IVars * ivars;` sits between `#pragma clang diagnostic`
    `push`/`ignored "-Wshadow-field"`/`pop`: each class in a chain has its own
    `ivars` by design (U:1271), which is what that warning reports.
13. `#else`: the user half — the class with its virtual methods, then `C_M_Args`, the
    `Msg`/`Rpl` structs, the IDs and, `!defined(KERNEL)` only, `OSClassDescription_C`.
14. The header is a single pass over the model: the same model always gives the same
    bytes, in input order, with no timestamps or paths (ADR-61).

## Impl layout (`--impl`)

15. The file is wrapped in `#if KERNEL`, includes `<DriverKit/<stem>.h>` and the
    `@iig implementation` blocks, then per class: the metaclass definition (only for a
    class the kernel does not own), `Dispatch`, `M_Invoke` for each method, and the
    public `M` for each method that is not `LOCALONLY`, which forwards to `M_Impl`.
16. `Dispatch` switches on `msgid` and calls `M_Invoke`; an unknown ID is passed to
    `super::Dispatch` (U:3159). `M_Invoke` reads the arguments from the message,
    calls `M_Impl` with the parameters the `.iig` declares (`SetName_Impl(const
    char *)`), and writes the result to the reply (P:184-191). `M_Impl` is declared in
    `C_KernelMethods` under the same parameter list, because that is the signature the
    kernel's own `.cpp` defines it with; a `C_M_Args` argument would not match.
17. Marshalling is scalar-only in this stage: every argument occupies one 8-byte slot,
    in declaration order, and out-arguments are written back in the same order. A
    pointer, a port name and an integer share the slot width; objects and strings are
    carried as their kernel pointers. This is ours, documented here, and replaced when
    Apple's IDs and layout land (ADR-61). A method returning `void` calls `M_Impl`
    without taking a result and writes no `__result`. An argument declared as a
    fixed-size array (`const char reason[1024]`, `IOUserServer.iig:67`) keeps its
    dimension on the name in `C_M_Args` and is cast to its element pointer when the
    slot is read, because C++ allows the dimension only there.
18. A class the input gives no base (`OSMetaClassBase`, which `OSObject.iig`
    declares) gets neither a `Dispatch` declaration in `C_KernelMethods` nor a
    definition: the kernel defines `OSMetaClassBase::Dispatch` itself
    (`IOUserServer.cpp:2431`) and its class body already declares it
    (`OSMetaClass.h`). Every other class's `Dispatch` ends in its base's
    `Dispatch` (`OSObject::Dispatch` in `OSMetaClassBase::Dispatch(rpc)`).

## Determinism

19. Same input, same flags, same bytes: no clock, no absolute path in an output, no map
    iteration order. `Tests/iig/golden.sh` regenerates all 38 files, diffs them against
    `Tests/iig/golden/` and runs the generation twice to prove it. The two runs are
    compared before formatting; the checked-in copies are the tool's output passed
    through the repository's `.clang-format`, so they pass
    `Tools/ci/check-format.sh` like any other header we own. The 19 `--dump-model`
    snapshots under `Tests/iig/model/` carry the same three header lines and are
    regenerated the same way.
