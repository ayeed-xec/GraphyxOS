<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreServices: file events, files, types and opening applications

`CoreServices.framework` is a library without functions of its own: it re-exports other libraries, and
programs link it to reach them. This spec says what those parts are, which of them we build, in which
order, and how the two services behind them work (`fseventsd` for file events, `lsd` for applications
and types). Apple does not publish the framework. Everything here is our own design from public
documents, xnu's published source and measurements.

**Status: design, nothing built.** The decisions are ADR-1110 to ADR-1117, all proposed. The phases are
C1 to C10.

## Sources

| Id | Source |
|---|---|
| R | `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, line `dependency … CoreServices` (probe `security/library`) and lines `link image=CoreServices` (R80, probe `cfnetwork/library`): **macOS 26.3 (25D125)** |
| K | `Kernel/xnu` of this tree: `bsd/vfs/vfs_fsevents.c`, `bsd/sys/fsevents.h`, `config/MASTER*` |
| T | this tree, by file |
| D1 | Apple's public documentation, File System Events and the File System Events Programming Guide |
| D2 | Apple's public documentation, Core Services: File Manager, Text Encoding Conversion Manager, Unicode Utilities, Launch Services, Uniform Type Identifiers, Apple Events |
| C1 | `Docs/spec/census`: Keynote, Gemini, and the Firefox seed |
| C2 | the census of Homebrew programs (ADR-1090, branch `wp/real-binaries`); totals only, see [Census](#census) |
| P | probes R480 to R485 below; **not written and not run yet** |

A statement marked `pending-probe` is not known. Nothing may be built on a guess of it: the phase that
needs it waits, or takes the behaviour named here as ours.

## What macOS has

### The umbrella

1. Install name `/System/Library/Frameworks/CoreServices.framework/Versions/A/CoreServices`, current
   version 1226.0.0, compatibility 1.0.0 (R).
2. It has 12 links. 11 are re-exports, in this order: CFNetwork, FSEvents, CarbonCore, Metadata,
   OSServices, SearchKit, CoreFoundation, AE, LaunchServices, DictionaryServices, SharedFileList (R).
   The twelfth is not named in the results: pending-probe `coreservices/library:link`.
3. LaunchServices is inside the umbrella, at
   `CoreServices.framework/Versions/A/Frameworks/LaunchServices.framework/Versions/A/LaunchServices`
   (`image-protocol name=NSDiscardableContent`, file `20261230T173430Z`). CarbonCore is beside it: the
   published CoreFoundation opens it by that path (T `CFUtilities.c`, `__CFLookupCarbonCoreFunction`).
   CFNetwork and CoreFoundation are frameworks of their own. The full paths of the other seven, and the
   version numbers of all nine, are pending-probe `coreservices/library:id`.
4. Who links it: Security (weak and upward), CFNetwork (upward), CoreGraphics, AppKit and SkyLight (R and
   file `20261229T174502Z`, which is macOS 25G83).

All of this is macOS 26.3 or another build, not the 26.5 target, and is measured again with R480.

### Who owns which part

| Part | What is in it (D2) | Who builds it |
|---|---|---|
| CFNetwork | HTTP, sessions | the CFNetwork work (ADR-530). The umbrella gets the re-export when the library exists |
| CoreFoundation | | in the tree |
| FSEvents | `FSEventStream…` | here, C1 and C2 |
| CarbonCore | File Manager, text encodings, `UCKeyTranslate`, Gestalt, handles | here, C3 and C4, by census |
| LaunchServices | `LS…`, `UTType…` (C), quarantine keys | here, C5 to C8 |
| AE | `AE…` | here, C9 |
| Metadata | `MDItem…`, `MDQuery…` | here, C10, by census. Nobody builds an index (Spotlight) now |
| OSServices, SearchKit, DictionaryServices, SharedFileList | | here, C10, by census |
| `UniformTypeIdentifiers.framework` | class `UTType`; a framework of its own, not a part | the class with AppKit or here: to agree. Its data is ours |

`NSUserActivity` is in Foundation on macOS 26.3 (file `20261230T173430Z`, `image-class`), but Gemini binds
the class from CoreServices (C1). So some part re-exports a class of Foundation: which one is
pending-probe `coreservices/library:reexport`. Foundation builds the class (its phase F8); we add the
re-export.

## Census

What programs bind, all under the install name of the umbrella. The image that macOS takes each from is
pending-probe `coreservices/library:home`.

| Group | Names | Program (C1) |
|---|---|---|
| File events | `FSEventStreamCreate`, `SetDispatchQueue`, `Start`, `Stop`, `Invalidate`, `Release` | Gemini |
| Types | `UTTypeConformsTo`, `UTTypeCopyPreferredTagWithClass`, `UTTypeCreatePreferredIdentifierForTag`, `UTTypeCreateAllIdentifiersForTag`, `UTTypeEqual`, `UTTypeIsDynamic`, `UTCreateStringForOSType`, `kUTTagClassOSType`, `kUTTypeJPEG` | Keynote; four of them Firefox |
| Text encodings | `TECCreateConverter`, `TECConvertText`, `TECCreateSniffer`, `TECSniffTextEncoding`, `TECDisposeSniffer`, `TECClearSnifferContextInfo`, `TECCountAvailableTextEncodings`, `TECGetAvailableTextEncodings` | Keynote |
| Keyboard | `UCKeyTranslate` | Gemini, Firefox |
| Files | `FSFindFolder`, `FSPathMakeRef`, `FSRefMakePath`, `FSCompareFSRefs` | Firefox |
| Applications | `LSCopyApplicationURLsForURL`, `LSOpenFromURLSpec`; `LSCopyDefaultApplicationURLForURL`, `LSCopyDefaultHandlerForURLScheme`, `LSSetDefaultHandlerForURLScheme` | Keynote; Firefox |
| Quarantine | seven `kLSQuarantine…` constants | Gemini |
| Apple events | `AEGetAttributePtr`; `AEDeterminePermissionToAutomateTarget` | Keynote; Gemini |
| Recent documents, metadata | `LSSharedFileList…`, `MDItemCreate`, `MDItemCopyAttribute` | Firefox |

**Homebrew programs (C2):** on arm64 6 images bind 34 symbols, on x86_64 2 images bind 28. The list by
symbol and program is requested from that work and replaces the order below where it disagrees.

## Design

### Shape (ADR-1110)

```mermaid
flowchart TB
  App["Program"] --> U["CoreServices: no code, re-exports"]
  U --> FSE["FSEvents"]
  U --> CC["CarbonCore"]
  U --> LS["LaunchServices"]
  U --> AE["AE"]
  U -. "when built" .-> Net["CFNetwork"]
  U --> CF["CoreFoundation"]
  FSE <-- "Mach messages" --> D["fseventsd, root"]
  D --> Dev["/dev/fsevents"]
  LS -- "maps, read only" --> Snap["registry snapshot"]
  LS <-- "Mach messages" --> Lsd["lsd, one for each user"]
  Lsd -- "writes" --> Snap
  Lsd -- "control protocol" --> L["launchd"]
```

- Each part is one component and one dylib at its macOS path, in `Frameworks/CoreServices/<part>`. forge
  already stages a framework inside another: it takes the directory from the install name (T `ninja.rs`,
  `framework_dir`).
- The umbrella re-exports a part once the part exists. A part that does not exist is not linked, and no
  empty library stands in for it.
- **A function exists when it works.** Otherwise the name is missing, and dyld stops the program with the
  name, as it does for any unknown symbol. One exception: a function whose documented error is the true
  answer here may exist before the rest. An example is `AEDeterminePermissionToAutomateTarget`, which
  says `procNotFound` when the target does not run. Each such case is a row of the export list.
- The names that are missing are in `Docs/spec/<part>-exports.md`, as for every other library.
  `Manifests/known-gaps.toml` has another meaning: names that *our* libraries import and nobody exports.

### File events (ADR-1111, C1 and C2)

**The kernel has what we need.** `config_fse` is in `FILESYS_BASE` of `MASTER.x86_64` and
`MASTER.arm64.MacOSX`, so our kernels compile `/dev/fsevents` (K; read in the source, not yet tried in
a boot). Facts that shape the design:

| Fact (K) | What follows |
|---|---|
| Only root may open the device (`fseventsopen`) | one daemon reads it for everybody |
| At most 8 readers (`MAX_WATCHERS`) | programs never read it themselves |
| 4096 events are held at most (`DEFAULT_MAX_KFS_EVENTS`); then all readers are told that events were dropped | the reader thread does nothing but read |
| A reader without the entitlement `com.apple.private.vfs.fsevents-watcher` loses its whole queue when it is 3/4 full, and gets no events of some directories | `fseventsd` is signed with it |
| Events are made in the VFS layer, for every file system | APFS and tmpfs need nothing for them |
| For a file with several names the kernel asks the file system for the other names (`APFSIOC_NEXT_LINK`) | our APFS does not answer it, so an event names one link only. Gap, to be closed in APFS |

**fseventsd** is a launchd service of the system domain, started on demand by its Mach service. Three
parts, each with a fixed amount of memory:

1. *Reader thread.* Reads the device into a ring. When the ring is full, it records "dropped" and keeps
   reading.
2. *Router.* Gives each event a 64-bit id, puts it into each stream whose paths contain it, and joins
   events of one directory within the stream's latency. Stream paths are in a tree by path component, so
   the cost depends on the depth of the path and not on the number of streams.
3. *Sender.* One batch is in flight for each stream. The next goes out when the client has answered that
   one. Sends never wait (time-out 0).

**A slow or stopped client costs only itself.** Its stream holds a fixed number of events. Over that, the
events are replaced by one for the watched directory with `MustScanSubDirs` and `UserDropped`. The
documentation defines these flags for exactly this case (D1), so a correct program rescans. Events that the kernel
dropped give `KernelDropped` to every stream. Streams, paths for a stream and memory are limited for each
user; over a limit `FSEventStreamStart` returns false, which is its documented failure.

**Event ids** never repeat and never go back, also after a crash or a power cut: the daemon writes the
end of a block of ids to disk before it uses the first one of the block.

**History** (`sinceWhen` in the past) is C2. Until then a stream that asks for it gets one event for each of its
paths with `MustScanSubDirs`, and then `HistoryDone`: "scan this yourself", which is true. History is kept
only for the system's own volumes, under `/private/var/db`, in our own format. We do not write into the
`.fseventsd` of a disk that came from a Mac, as its format is not published; for such a disk
`FSEventsCopyUUIDForDevice` returns NULL, the documented answer for "no history".

**Who sees what.** A program gets an event only if its user may look up the file's directory. What macOS
does is pending-probe `coreservices/events:hidden`; until then this strict rule holds.

**Library side.** The stream object, scheduling on a run loop or a dispatch queue, the three forms of the
path argument (C strings, CF strings, extended data), `FlushSync` and `FlushAsync`, exclusion paths and
`IgnoreSelf`/`MarkSelf`. When the daemon ends, the library connects again and reports `MustScanSubDirs`.

### Files and text (ADR-1112, C3 and C4)

- **`FSRef`** is 80 opaque bytes. Ours holds a file system id, a file id and a check value, and is turned into a path by
  `fsgetpath(2)`. So it follows a file that is renamed or moved, as the real one is documented to. APFS
  has the look-up by number (T `apfs_vfs_vget`). An `FSRef` is input like any other: a wrong one gives
  an error code.
- Only the File Manager calls that the census names, with documented `OSStatus` values from
  `MacErrors.h`, which is in the tree. No resource forks, no volume parameter blocks.
- **Text Encoding Converter** over ICU's converters, which the tree builds already, and CoreFoundation's
  table of encodings. Sniffers rank by decoding errors. Order and scores of macOS are pending-probe
  `coreservices/text:sniff`.
- **`UCKeyTranslate`** is one function over a documented table (`uchr`) that the caller passes. The table
  is untrusted: every offset is checked against the table's own sizes, and it gets a fuzz target. The
  function has no length argument, so this is as far as a check can go.

### Types (ADR-1113, C5)

- A type is a name, the types it conforms to, and tags (extension, MIME type, `OSType`). The system's own
  types are a constant table in the library. They need no service, so `UTTypeConformsTo` works in a
  command-line program and in early boot.
- **Where the table comes from:** Apple's public list of system-declared types (D2), completed by asking a Mac with
  the public calls `UTTypeCopyDeclaration` and `UTTypeCopyPreferredTagWithClass`. No file of Apple is
  read or copied. This needs the owner's word, see [Decisions](#decisions-for-the-owner).
- Types that applications declare come from the registry below. A system type cannot be replaced by an
  application.
- `UTType…` in LaunchServices and the class `UTType` read the same data through one private interface.
- Names of unknown types (`dyn.…`) hold their tags in an encoded form, and programs store them. Ours
  must be equal to macOS's. The form is worked out from answers of the public calls
  (`coreservices/types:dynamic`); until that is settled those calls return NULL.

### Applications (ADR-1114, C6 to C8)

**The registry** answers: which applications exist, what they open, which URL schemes they take, which is
the default. `lsd`, one for each user, builds it from the `Info.plist` of the bundles in
`/Applications`, `/System/Applications` and `~/Applications`, and of bundles registered by
`LSRegisterURL`. It learns changes from its own file event streams.

- *Form.* One file that is never changed: `lsd` writes a new one and renames it over the old one. Clients
  map it and read it without a message. A query is a binary search with no lock. A crash leaves the old
  file or the new one.
- *Safety.* It is a cache and can always be built again from the bundles. A client checks header, size
  and check value once, and every offset when it uses it; a bad file means "ask lsd to rebuild".
- *Choices of the user*, such as the default browser, are not cache. They are in a property list of
  their own.

| Alternative | Why not |
|---|---|
| SQLite | not in the tree (ADR-520 keeps it out of Security); a lock and a journal for data that one process writes and that can be rebuilt |
| Every query is a message to `lsd` | a dead or slow `lsd` would stop every program that asks for a type |

**Opening.** `LSOpen…` and `open(1)` send `lsd` a request. `lsd` finds the application, and asks launchd to run
it as a job of `gui/<uid>` with the control protocol's `submit` (ADR-412). So each application has a
parent that reaps it, limits and a bootstrap port, and no program starts another as its own child. Then the document or URL
goes to it as an Apple event (C9). If the application is running already, only the event is sent.

**Running applications.** `lsd` keeps the list (pid, bundle, state) for `LSCopy…`, the Dock and
`NSWorkspace`, from launchd's word and the process's own check-in. A process that ends leaves the list by
a kernel notice, not by its own message.

**Proposed boundary**, to be agreed with the two sessions before C6:

| Side | Owns |
|---|---|
| LaunchServices | registry, default choices, open, list of running applications, notices of launch and end |
| AppKit, Dock | `NSWorkspace`, `NSRunningApplication`, `NSApplication`'s check-in, all pictures and menus |
| Window server | which application is in front |
| launchd | the process: start, limits, end. We need `submit` in `gui/<uid>` and a notice of the job's end |

### Apple events (ADR-1115, C9)

First the data (`AEDesc`, lists, records, coercions), which needs no other process: flat, bounded, with a
fuzz target for `AEUnflattenDesc`. Then sending and receiving over Mach ports that `lsd` knows. First
the four events every application gets: open application, open documents, open URL, quit. Scripting
(OSA) is not part of this work.

Consent ("may this program control that one?") needs a service that does not exist. Until then only the
four events above, sent by `lsd`, and events of a program to itself are delivered; others fail with
`errAEEventNotPermitted`.

### Rules for every parser and service (ADR-1116)

1. Input is bounded before memory is taken for it: message size, number of entries, depth, string length.
2. Each parser is plain C without CoreFoundation, in a file of its own, so that the same file runs on
   Linux under a fuzzer with ASan and UBSan.
3. Who a client is comes from the audit token of the message, never from its content.
4. A service never waits for a client, and a client's share of memory, ports and work is fixed.
5. A service that crashes loses no promise: streams rescan, the registry is rebuilt, ids do not repeat.

### Service names

`com.apple.FSEvents` and the names of LaunchServices are used if the probe shows them
(`coreservices/library:service`, from `launchctl print system`), as sandbox profiles of third-party programs
list services by name. Otherwise they are `org.graphyx.…`, as `CONTRIBUTING.md` asks.

## Phases

One pull request each. Every phase has host tests, a boot test on both architectures, and its numbers.

| Phase | Delivers | Needs |
|---|---|---|
| C0 | this design, then the probes R480 to R485 | the owner's word, one run on the Mac |
| C1 | umbrella, FSEvents with live events, `fseventsd` | R480, R481 |
| C2 | history and event ids over a restart | C1 |
| C3 | File Manager calls and text encodings of the census | R482, R483 |
| C4 | `UCKeyTranslate` | R483 |
| C5 | types: C functions and data for the class `UTType` | R484 |
| C6 | `lsd`, registry, LS queries | R485, C1, C5, launchd L3 |
| C7 | `open`, `LSOpen…`, running applications | C6, AppKit boundary |
| C8 | quarantine: keys and the file attribute | C6 |
| C9 | Apple events | C7 |
| C10 | the rest by census: Metadata, SharedFileList, others | census |

C3, C4 and C5 do not depend on C1 and can change places when the Homebrew list says so.

## Probes

Six probes, run together with one command. They use public calls and the images' load commands and
export lists. They write only in the run's own folder, need no password, print no user name and no list
of installed applications, and change no setting.

| Request | Probe | Settles |
|---|---|---|
| R480 | `coreservices/library` | for the umbrella and the nine parts inside it: install name, versions, links with kind, exports; the home image of each census name (`home`); re-exported names; names of the services |
| R481 | `coreservices/events` | flags for create, change, rename, delete; order and ids; latency and `NoDefer`; a path that does not exist; `WatchRoot`; past `sinceWhen`; a callback that blocks; number of events below directories the user cannot read (a count only) |
| R482 | `coreservices/files` | `FSRef` after rename, move and delete; error codes; folders of `FSFindFolder` |
| R483 | `coreservices/text` | available encodings, conversion of bad input, sniffer order; `UCKeyTranslate` with tables of our own |
| R484 | `coreservices/types` | declarations of system types, tag look-ups, conformance, dynamic names |
| R485 | `coreservices/launch` | answers and error codes of the LS queries for system applications and for schemes nobody has |

## Numbers to reach

Targets, **not measurements**. R481 gives the Mac's values for the first two, and C1 and C6 record ours.

| What | Target |
|---|---|
| Event to callback, latency 0 | not slower than the Mac's median |
| 100,000 files created in a loop, one stream | no kernel drop on 4 processors |
| One stopped client | no change in the delivery time of the others |
| `UTTypeConformsTo` for system types | no message and no allocation |
| First LS query of a process | one `open` and one `mmap`, no message |

## Riskiest assumptions, first to be tried

1. That `/dev/fsevents` in our kernel delivers events, and accepts our signed entitlement. A small
   program in the userland image shows it, before anything of C1 is written.
2. That launchd runs an application as a submitted job of `gui/<uid>`. To be tried before C6.

## Decisions for the owner

1. **Types table.** May we ask a Mac, by public calls, for the names and tags of the system's types, and keep the
   answers in the repository? Recommended: yes. Without it, types outside Apple's documentation are missing.
2. **Mac disks.** We leave `.fseventsd` of a disk from a Mac alone. A program on the Mac then does not learn
   from the Mac's history what was changed here. Recommended: accept, as with any other system that writes to the disk.
3. **Apple events without consent.** Until there is a consent service, one program cannot control another.
   Recommended: refuse, as above.

## Open points

- The Homebrew list (C2), and with it the order of C2 to C5.
- The boundaries with AppKit, the Dock and launchd are proposed and not yet agreed.
- All measured values are from 26.3; R480 is to run on the Mac as it is then, and says which version it was.
- Hard links on APFS (`APFSIOC_NEXT_LINK`).
