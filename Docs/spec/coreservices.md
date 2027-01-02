<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# CoreServices: file events, files, types and opening applications

`CoreServices.framework` is a library without functions of its own: it re-exports other libraries, and
programs link it to reach them. This spec says what those parts are, which of them we build, in which
order, and how the two services behind them work (`fseventsd` for file events, `lsd` for applications
and types). Apple does not publish the framework. Everything here is our own design from public
documents, xnu's published source and measurements.

**Status: C1 is built** (the umbrella, FSEvents with live events, `fseventsd`); the rest is design. The decisions are
ADR-1110 to ADR-1117, all accepted. The phases are C1 to C10.

## Sources

| Id | Source |
|---|---|
| R | `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, line `dependency … CoreServices` (probe `security/library`) and lines `link image=CoreServices` (R80, probe `cfnetwork/library`): **macOS 26.3 (25D125)** |
| K | `Kernel/xnu` of this tree: `bsd/vfs/vfs_fsevents.c`, `bsd/sys/fsevents.h`, `config/MASTER*` |
| T | this tree, by file |
| D1 | Apple's public documentation, File System Events and the File System Events Programming Guide |
| D2 | Apple's public documentation, Core Services: File Manager, Text Encoding Conversion Manager, Unicode Utilities, Launch Services, Uniform Type Identifiers, Apple Events |
| C1 | `Docs/spec/census`: Keynote, Gemini, and the Firefox seed |
| C2 | the census of Homebrew programs (ADR-1090, branch `wp/real-binaries`): arm64 for macOS 26, x86_64 for macOS 14 |
| P | probes R480 to R485 below, `Tests/probes/results/20270102T051747Z-Mac16,12-25G83-disk.txt`: **macOS 26.6.2 (25G83)**, programs built with the 26.5 SDK, arm64 and x86_64. It counts until a run on 26.5 says otherwise |

A statement marked `pending-probe` is not known. Nothing may be built on a guess of it: the phase that
needs it waits, or takes the behaviour named here as ours.

## What macOS has

### The umbrella

1. Install name `/System/Library/Frameworks/CoreServices.framework/Versions/A/CoreServices`, current
   version 1226.0.0, compatibility 1.0.0 (R, P).
2. It has 12 links. 11 are re-exports, in this order: CFNetwork, FSEvents, CarbonCore, Metadata,
   OSServices, SearchKit, CoreFoundation, AE, LaunchServices, DictionaryServices, SharedFileList (R).
   The twelfth is an ordinary link to `libSystem.B.dylib` (P). Its own exports are the two version variables and
   20 mathematics functions of libSystem, re-exported by name (P).
3. FSEvents, CarbonCore, LaunchServices, AE, Metadata, OSServices, SearchKit, DictionaryServices and
   SharedFileList are inside the umbrella, each at
   `CoreServices.framework/Versions/A/Frameworks/<Name>.framework/Versions/A/<Name>` (P). CFNetwork and CoreFoundation
   are frameworks of their own.
4. Who links it: Security (weak and upward), CFNetwork (upward), CoreGraphics, AppKit and SkyLight (R and
   file `20261229T174502Z`, which is macOS 25G83).

The umbrella is the same on 26.3 and 26.6.2. The versions of the parts are taken from the 26.5 SDK (probe R283);
until that is in, our FSEvents has the placeholder 1.0.0. Every list of built-in types or encodings says for each
row on which release it was seen, and a type that the 26.5 SDK's `UTCoreTypes` does not know stays out.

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
| `UniformTypeIdentifiers.framework` | class `UTType`; a framework of its own, not a part | here, C5, so that C functions and class have one owner |

`NSUserActivity` is in Foundation, but Gemini binds the class from CoreServices (C1). LaunchServices re-exports it
by name from Foundation (P). Foundation builds the class (its phase F8); we add the re-export.

## Census

What programs bind, all under the install name of the umbrella. Each name lives in the part that
[the table above](#who-owns-which-part) gives for it (P, lines `home`).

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

**Homebrew programs (C2)**, from their bind tables. All binds are strong and name the umbrella, never a part. Every
load command is an ordinary one with current version 1226.0.0 and compatibility 1.0.0.

| Program | Architecture | Binds |
|---|---|---|
| git 2.98.0 | arm64 | the six `FSEventStream…` functions that Gemini binds |
| trash 0.9.2 | both | `FSPathMakeRefWithOptions`, `FSOpenIterator`, `FSGetCatalogInfoBulk`, `FSCloseIterator`, `FSMoveObjectToTrashSync`, `GetMacOSStatusCommentString`, `AESendMessage`, `AEGetParamDesc` |
| duti 1.5.4 | both | `LSCopyAllHandlersForURLScheme`, `LSCopyAllRoleHandlersForContentType`, `LSCopyDefaultHandlerForURLScheme`, `LSCopyDefaultRoleHandlerForContentType`, `LSCopyDisplayNameForURL`, `LSGetApplicationForInfo`, `LSSetDefaultHandlerForURLScheme`, `LSSetDefaultRoleHandlerForContentType`; `UTTypeConformsTo`, `UTTypeCopyDeclaration`, `UTTypeCopyDescription`, `UTTypeCreateAllIdentifiersForTag`, `UTTypeCreatePreferredIdentifierForTag`; `kUTTagClassFilenameExtension`, `kUTTagClassMIMEType`, `kUTTypeArchive`, `kUTTypeContact`, `kUTTypeContent`, `kUTTypeItem`, `kUTTypeMessage` |
| curl 8.24.0 (program and library), gettext 1.0 (`libintl`) | arm64 | nothing, but they load it; git loads `libintl` |

So 34 names on arm64 and 28 on x86_64, where no git was measured. C1 alone makes git, curl and `libintl` load.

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
  LS -- "reads once" --> Snap["registry file"]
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
| For a file with several names the kernel asks the file system for the other names (`APFSIOC_NEXT_LINK`) | known gap of C1: our APFS does not answer it, so an event names only one of the names, see [Open points](#open-points) |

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
dropped give `KernelDropped` to every stream. Streams, paths and memory are limited for each
user ([the list](#limits-of-fseventsd)); over a limit `FSEventStreamStart` returns false, which is its documented failure.

**A flush is for everything that happened before it.** The kernel keeps an event for 10 ms before its reader
gets it (K: `EVENT_DELAY_IN_MS`). So the daemon asks for the time of the latest event in the kernel
(`FSEVENTS_GET_CURRENT_ID`), and sends what the stream has once it has read that far.

**Event ids** never repeat and never go back.

- A session of the daemon starts at the larger of two numbers: the end of the last reserved block, from
  disk, and the clock's seconds since 1970 times 2^20. Then it counts up by one.
- A block is 2^20 ids. Its end is on disk before its first id is used: written to a new file,
  `F_FULLFSYNC`, renamed, and the directory synchronised the same way. The next block is reserved when half of the
  current one is used, so events do not wait for the disk.
- A crash or a power cut costs the unused ids of at most two blocks. They are skipped; nothing else is lost.
- When the system volume is read-only or full, streams work as always and ids go on in memory. The next
  session still starts higher, because its clock is later. Only if the clock also went back could ids
  repeat; for such a session `FSEventsCopyUUIDForDevice` returns NULL, so that no program keeps them.
- The numbers stay below 2^53 for more than 200 years, so programs that store them as floating point
  keep them exact. A session would have to see more than a million events a second, for its whole life,
  to pass the clock.

**History** (`sinceWhen` in the past) is C2. Until then a stream that asks for it gets one event for each of its
paths with `MustScanSubDirs`, and then `HistoryDone`: "scan this yourself", which is true. History is kept
only for the system's own volumes, under `/private/var/db`, in our own format. We do not write into the
`.fseventsd` of a disk that came from a Mac, as its format is not published; for such a disk
`FSEventsCopyUUIDForDevice` returns NULL, the documented answer for "no history".

**Who sees what.** A program gets an event only if its user may look up names in the file's directory. The Mac showed
nothing that speaks against it: in ten seconds of the system's own work below `/private/var`, no event came from a folder that
the user may not enter (P, `hidden`).

- *When.* Just before a batch is sent, not when the event arrives. So a right that was taken away while
  events waited counts. Replayed history is checked at the same point.
- *Which directory.* The one that the event was in. The daemon notes for each path when it last became another
  directory or none, from the removals, renames and new directories it reads. Is such a change later than an event that waits at or below
  the path, the directory counts as gone. The notes have a fixed size (16,384 paths); what no longer fits counts as
  changed at the time of the latest one that was forgotten.
- *What the kernel knows and the daemon does not yet.* The daemon looks the directories up, and then asks the kernel for the time
  of its latest event. It sends when it has read that far. When nothing new has happened, that is at once; otherwise
  it takes the 10 ms for which the kernel holds an event. The client's own files do not wait for it. After one second without
  that event the directory counts as gone.
- *As whom.* The user and group of the audit token of the client's latest message. Each answer to a batch
  brings a new token, so a program that changed its user is judged as the new one. The daemon's own root
  rights are never used: a thread takes the client's user and group (`settid`) and looks the directory up, so
  the kernel decides, access lists included. The kernel does not know the client's further groups on such a
  thread (T: `Tests/boot/smoke-fsevents.sh`), so a directory that only such a group may look into is hidden.
- *Cache.* An answer is used for other events of the same directory in the same batch, and then forgotten.
- *Names of files.* A stream with `FileEvents` gets the name of a file only if its user may also list the
  directory, or named that path itself. Otherwise it gets `MustScanSubDirs` for the directory.
- *Rename.* The old and the new path are two events, each judged by its own directory. One may be
  sent without the other.
- *Directory is gone.* Nobody can be asked any more. The event is sent if the kernel's record says that the removed
  file belonged to the client's user. Otherwise the client gets, in its place, `MustScanSubDirs` for the nearest
  directory that exists and that it may look up. No name from the lost directory is in it.

**Library side.** The stream object, scheduling on a run loop or a dispatch queue, the three forms of the
path argument (C strings, CF strings, extended data), `FlushSync` and `FlushAsync`, exclusion paths and
`IgnoreSelf`. When the daemon ends, the library connects again and reports `MustScanSubDirs`.

- *One port for each stream.* Batches, the daemon's answer to a new connection and the kernel's word that the daemon is gone
  all come to it. A run loop, a dispatch queue and `FlushSync` take messages from it by the same code.
- *One callback at a time.* The daemon sends the next batch after the answer to the last, and the answer leaves
  when the callback has returned. A `FlushSync` from inside the callback answers that batch first, or it would wait
  for itself.
- *`FlushSync`* runs the callback on its own thread when nobody else takes the messages, so it works on the
  thread whose run loop or queue the stream is on. *`FlushAsync`* returns the number of the stream's latest event.
- *Start, stop, start.* Each start has a number that the daemon repeats in its batches, so a late batch of the
  start before is dropped. The second start goes on from the last event; without a history (C2) that is
  `MustScanSubDirs`, unless nothing happened in between.
- *Around a start.* The kernel keeps an event for up to 10 ms, so a stream may be told of a change from just before
  its start. That is one notice too many and never one too few.
- *The end of the daemon.* The daemon has the only right to send to the stream's port. When that is gone, the kernel
  says so (no senders), and the library sends its request again. launchd starts the daemon for it. No thread of the
  program waits: the answer comes to the same port.
- *Paths* are made absolute and free of symbolic links when the stream is created, because the kernel reports them so.
  The part that does not exist yet stays as it is, and its events come once it exists, as on the Mac (P, `missing-path`).
  The path of a directory ends with a slash when it is told, unless the stream is one with `FileEvents` (P).
- *Never half a promise.* `FullHistory` is not built; a stream that asks for it does not start.

**What a stream with `FileEvents` hears** (P, `slow-files`): the kind of the change and what the thing is. A change of
mode is `ItemChangeOwner`; both names of a rename have `ItemRenamed`; a directory whose files get another link has
`ItemInodeMetaMod`; both files of a clone have `ItemCloned`, which also a stream without `FileEvents` hears. Events for one path
within the latency are one event with all their flags.

Two differences, both on purpose:

- The Mac repeats flags of changes that it told before: a file that is written a second time comes again with `ItemCreated`.
  Ours has only what is new since the last callback. A program must expect flags together in any case; it gets no wrong one.
- `OwnEvent` is on an event only if all changes that were joined in it are the program's own, as programs leave such events
  out.

**`WatchRoot`** (P, `watch-root`). When the watched path or a directory above it is made, removed or renamed, the stream
hears `RootChanged` at once, whatever its latency, with the event number 0. The daemon finds these streams in its
tree of paths, and holds no file of a client open. One user may have 4096 such paths.

#### Limits of fseventsd

| Limit | Value | Over it |
|---|---|---|
| Streams in all, and of one user | 4,096 and 512 | the stream does not start |
| Paths of one user, without those inside another path of their stream | 8,192 | the stream does not start |
| Paths of one user that are watched with `WatchRoot` | 4,096 | the stream does not start |
| Memory of one user: streams, their paths, and events that wait | 32 MB | the stream does not start, or its events become `MustScanSubDirs` with `UserDropped` |
| Paths and bytes of one request | 1,024 and 128 KB | the stream does not start |
| Events that wait for one stream, and bytes of their paths | 1,024 and 48 KB | `MustScanSubDirs` with `UserDropped` |
| A batch | 64 KB, one on its way for each stream | the rest waits |
| `FlushSync` calls that wait on one stream | 8 | the library asks again |

- *Work for one event.* A path inside another path of the same stream, or equal to it, costs nothing for an event, as the outer one
  has all of its events. So an event meets each stream once at most: 512 for one user. The host test holds that number, and
  allows 250 µs for such an event; it takes about 32 µs on the build host.
- *Memory.* What waits for a stream begins at 7 KB and grows to about 120 KB. So one user may have some 270 streams full
  at the same time.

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
- **`UCKeyTranslate`** is one function over a documented table (`uchr`) that the caller passes. It takes no
  length: that is the limit of the API itself, on macOS as here, and a caller that passes a short
  table cannot be protected. Inside, one reader takes the table *with* a length. The public
  function gives it the largest extent that the table's own counts describe, at most 1 MB.
- *What its fuzz target checks*, on the inner reader with the true length of the input: no read outside the
  table for any offset, count or index; no write past the caller's buffer; an end for every chain of dead-key
  states; and an error, not a guess, for an unknown format number.

### Types (ADR-1113, C5)

- A type is a name, the types it conforms to, and tags (extension, MIME type, `OSType`). The system's own
  types are a constant table in the library. They need no service, so `UTTypeConformsTo` works in a
  command-line program and in early boot.
- **Where the table comes from:** Apple's public list of system-declared types (D2), completed by asking a Mac with
  the public calls `UTTypeCopyDeclaration` and `UTTypeCopyPreferredTagWithClass`. No file of Apple is
  read or copied. The owner agreed, see [Decisions](#decisions-of-the-owner).
- Types that applications declare come from the registry below. A system type cannot be replaced by an
  application.
- `UTType…` in LaunchServices and the class `UTType` in `UniformTypeIdentifiers.framework` are both
  ours and read the same data through one private interface.
- Names of unknown types (`dyn.…`) hold their tags in an encoded form, and programs store them. Ours
  must be equal to macOS's. The form is worked out from answers of the public calls
  (`coreservices/types:dynamic`); until that is settled those calls return NULL.

### Applications (ADR-1114, C6 to C8)

**The registry** answers: which applications exist, what they open, which URL schemes they take, which is
the default. `lsd`, one for each user, builds it from the `Info.plist` of the bundles in
`/Applications`, `/System/Applications` and `~/Applications`, and of bundles registered by
`LSRegisterURL`. It learns changes from its own file event streams.

- *Form.* One file: `lsd` writes a new one and renames it over the old one, so a crash leaves the old
  file or the new one. A query is a binary search with no lock and no message.
- *Reading.* A client reads the file once into its own memory, at its first query, and again when `lsd`
  says that there is a new one. It does not map it: any program of the same user can write or cut the
  file, and a mapping would then change under the reader or end it with `SIGBUS`.
- *Safety.* The client takes at most 64 MB, checks header, size and check value of its own copy, and
  every offset when it uses it. A bad file means "ask lsd to rebuild".
- *Size.* Not known. C6 measures it with 50, 500 and 2000 bundles before the form is fixed. If the copy turns out
  too large for small programs, `lsd` answers their queries instead; mapping the file stays excluded.
- *Choices of the user*, such as the default browser, are not cache. They are in a property list of
  their own.

**Defaults.** An application can claim any type or scheme in its `Info.plist`. A claim makes it a candidate, never
the default.

1. What the user chose stays, until the user chooses again or the application is gone.
2. Without a choice, the system's own application for the type or scheme is the default, if it has one.
3. Otherwise the application that was the default stays the default. A newly seen one never takes its place.
4. If there was none, the only candidate in `/Applications` or `/System/Applications` becomes it. With
   several, the first one that was registered there.
5. An application anywhere else, such as in `~/Applications` or `~/Downloads`, becomes the default
   only by the user's choice, or after the user has opened it once and no other candidate exists.
6. `LSSetDefaultHandlerForURLScheme` and `LSSetDefaultRoleHandlerForContentType` count as the user's choice: `duti`
   is a program for exactly that. The exceptions are `http` and `https`: until the desktop can ask the
   user, a call that would replace an existing web browser fails.
   `lsd` logs each change with the program that made it, so that the user can find out.

Rules 2 to 6 are ours. Whether macOS orders candidates in the same way is not known, and R485 shows
only the result for system applications.

| Alternative | Why not |
|---|---|
| SQLite | not in the tree (ADR-520 keeps it out of Security); a lock and a journal for data that one process writes and that can be rebuilt |
| Every query is a message to `lsd` | a dead or slow `lsd` would stop every program that asks for a type |

**Opening.** `LSOpen…` and `open(1)` send `lsd` a request. `lsd` finds the application and asks launchd to run
it as a job of `gui/<uid>` with the control protocol's `submit` (ADR-412), `RunAtLoad` and no `KeepAlive`. So each
application has a parent that reaps it, limits and a bootstrap port, and no program starts another as its own child.
Each running instance has its own label, `application.<bundle id>.<number>`, as labels are unique in a
domain. If the application is running already, it only gets the new document or URL.

**The end of an application.** launchd keeps the definition of a job until it is removed. So `lsd` watches the process
with kqueue (`NOTE_EXIT`), asks launchd for the exit status, and then sends `remove`, in this order. Two small
additions to launchd would make this one step; the launchd work has offered them: a key that removes the
job after its end, and a request that is answered once when the job has ended.

**Arguments, environment and ports.** The first two go with the submitted property list (launchd's limit is
704 KB). launchd passes no port on: the application finds `lsd` by its service name.

**Running applications.** `lsd` keeps the list: pid, bundle identifier and URL, executable, name, start time, kind
(regular, accessory, background), finished launching, hidden. The pid comes from the message's audit token;
everything else that an application says about itself is a claim and is checked where it can be. A process
that ends leaves the list by the kernel's notice, not by its own message.

**Check-in.** `NSApplication` sends bundle, kind and later changes. It gets back a token, whether an open request started
it, and the contents of that request: files, URLs, print, activate, hidden. So the first document
arrives without Apple events; when they exist (C9), the same data comes as an event.

**Boundary**, agreed with the AppKit and launchd work on 2027-01-01:

| Side | Owns |
|---|---|
| LaunchServices | registry, default choices, open with options, running list, notices of launch, end and change; requests to another application (activate, hide, quit) are asked here |
| AppKit, Dock | `NSWorkspace`, `NSRunningApplication`, `NSApplication`'s check-in, all pictures and menus, the Dock's own list |
| Window server | which application is in front; `NSWorkspace` joins that with our list |
| launchd | the process: start, limits, end |

AppKit reaches us through a small C header without Objective-C, which it can test against a stand-in. That
includes "does type A conform to type B".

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

A service has Apple's name only if software from outside the system looks it up by name.
`com.apple.FSEvents` is such a name (P, line `mach-service`): sandbox profiles of third-party programs allow it, so a
program in such a sandbox finds only that one. The job itself is `org.graphyx.fseventsd`. The names of LaunchServices are
settled the same way in C6.

## Phases

One pull request each. Every phase has host tests, a boot test on both architectures, and its numbers.

| Phase | Delivers | Needs |
|---|---|---|
| C0 | this design, then the probes R480 to R485 | the owner's word, one run on the Mac |
| C1 | umbrella, FSEvents with live events, `fseventsd` | R480, R481 |
| C2 | history and event ids over a restart | C1 |
| C3 | File Manager calls and text encodings of the census | R482, R483 |
| C4 | `UCKeyTranslate` | R483 |
| C5 | types: C functions, and `UniformTypeIdentifiers.framework` with the class `UTType` | R484 |
| C6 | `lsd`, registry, LS queries | R485, C1, C5, launchd L3 |
| C7 | `open`, `LSOpen…`, running applications | C6, AppKit boundary |
| C8 | quarantine: keys and the file attribute | C6 |
| C9 | Apple events | C7 |
| C10 | the rest by census: Metadata, SharedFileList, others | census |

C3, C4 and C5 do not depend on C1.

## Probes

Six probes, run together with one command. They
use public calls and the images' load commands and export lists. They write only in the run's own
folder, need no password, print no user name and no list of installed applications, and change no
setting.

| Request | Probe | Settles |
|---|---|---|
| R480 | `coreservices/library` | for the umbrella and the nine parts inside it: install name, versions, links with kind, exports; the home image of each census name (`home`); re-exported names; names of the services |
| R481 | `coreservices/events` | flags for create, change, rename, delete; order and ids; latency and `NoDefer`; a path that does not exist; `WatchRoot`; past `sinceWhen`; a callback that blocks; number of events below directories the user cannot read (a count only) |
| R482 | `coreservices/files` | `FSRef` after rename, move and delete; error codes; folders of `FSFindFolder` |
| R483 | `coreservices/text` | available encodings, conversion of bad input, sniffer order; `UCKeyTranslate` with a table of our own |
| R484 | `coreservices/types` | declarations of system types, tag look-ups, conformance, dynamic names |
| R485 | `coreservices/launch` | answers and error codes of the LS queries for system applications and for schemes nobody has; text of the quarantine keys; coercions, flattened form and attributes of Apple event data, without sending an event |

## Numbers to reach

Targets. C1 measured the first three; C6 records the others.

| What | Target |
|---|---|
| Event to callback, latency 0 | not slower than the Mac's median |
| 100,000 files created in a loop, one stream | no kernel drop on 4 processors |
| One stopped client | no change in the delivery time of the others |
| `UTTypeConformsTo` for system types | no message and no allocation |
| First LS query of a process | one file read, no message; time and memory recorded for three sizes |

Measured for C1. Ours is an emulated x86_64 machine (QEMU without hardware support, `Tests/boot/smoke-fsevents.sh`), so its
times say nothing about a real one yet; the counts do. The Mac's are P.

| What | Here | Mac, macOS 26.6.2 |
|---|---|---|
| A change to its message or callback, latency 0, median; 10 ms of it the kernel holds the event | 15.0 ms, without the library | 11.3 ms |
| 10,000 files in a loop, callback that does nothing | 10,000 events, nothing dropped (2 processors) | 9,362 events and `UserDropped` |
| 100,000 files in a loop, the same | 100,000 events, nothing dropped; made in 33.1 s (4 processors) | not measured |
| A client that stopped | 2 batches; another stream got all its events meanwhile | |
| One event for 512 streams of one user at `/`, kept for each | 32 µs (build host) | |
| To find the streams of one event, 1 or 10,000 of them | 0.17 µs for both (build host) | |

The readers are the target `fseventsd` of `Tests/host/fuzz-targets.txt` (ADR-881), which counts processor time: `request`,
what any program sends, with the stream that is made of it; `records`, what the kernel writes; `batch`, what fseventsd sends
to the library. Before that, `request` ran here on 2027-01-02 under ASan and UBSan, four rounds of four processes, each round
on the corpus of the one before: 7.28 billion inputs, no finding. That was 24.2 hours of running time on processors that
other work shared, so less processor time, which was not measured.

## Riskiest assumptions, first to be tried

1. Tried, and it holds: `/dev/fsevents` in our kernel delivers events and accepts our signed
   entitlement (below). The test that stays in the tree comes with C1.
2. That launchd runs an application as a submitted job of `gui/<uid>`. To be tried before C6.

What a static program saw as process 1, and a second one signed with
`com.apple.private.vfs.fsevents-watcher`, in QEMU on x86_64 (1 and 2 processors) and arm64 (1). The
kernel was the one CI built from main at `5cdb5846`, with the test key of its trust cache replaced:

- Each change on two APFS volumes came once, in order, with the path from `/`, the inode, the device,
  the mode, the owner and the pid: new file, write, `utimes`, `chmod`, `chown`, extended attribute set
  and removed, rename (also over a file, and of a directory), link, symbolic link, unlink, mkdir, rmdir.
- `chmod` is reported as `FSE_CHOWN`, like `chown`; `FSE_STAT_CHANGED` is for the other attributes. A
  link also reports `FSE_STAT_CHANGED` for its directory.
- `select` and `kevent` wake the reader, so a dispatch source can wait for it.
- A queue of 64 places and 200 new files without a read: the program with the entitlement kept the
  first 63, the other only the last 4. Both are told `FSE_EVENTS_DROPPED` *before* the events that
  were kept, even when the lost ones are later. So the event says nothing about where the
  loss is, and `fseventsd` has to tell every stream to scan. Both got new events again after reading.
- Only the program with the entitlement got the file in `.Spotlight-V100`. A ninth watcher gets `ENOSPC`;
  `open` as user 501 gets `EPERM`.

Not tried: `clonefile` (our APFS answers `ENOTSUP`), exchange, unmounting, and how many events a second it delivers.

## Decisions of the owner

All three were accepted on 2027-01-01.

1. **Types table.** We ask a Mac, by public calls, for the names and details of the system's types, and keep the
   answers in the public repository. No file of Apple is copied.
2. **Mac disks.** We never touch `.fseventsd` of a disk from a Mac. The cost: a program on the Mac, such as a
   backup tool, may miss what was changed here.
3. **Apple events without consent.** Until there is a consent prompt, one program cannot control another.
   Only open application, open file, open link and quit pass.

## Open points

- `FSMoveObjectToTrashSync` and `AESendMessage` (trash) are not probed: the first would put a file into the
  user's Trash, the second needs another program to answer.
- The two additions to launchd for the end of an application.
- Hard links on APFS (`APFSIOC_NEXT_LINK`), a known gap of C1. An event for a file with several names gives one of
  them, and every name has the same link id, the inode's. A program that watches the folder of another name is
  not told. The call needs an id for each link; which ids macOS gives, and in what order, probe R28
  (`syscall/links`) asks. The APFS work builds it from the answer.
