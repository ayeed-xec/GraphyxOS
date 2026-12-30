<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Probe requests

The queue of questions about macOS behavior that only a run on Apple hardware can
answer (SYSTEM-DESIGN 2.3). Whoever holds a Mac works through it with `run.sh`; the
results come back as files and are merged into the specs under `Docs/spec/`.

## How a request is written

A probe is `Tests/probes/<group>/<probe>/main.c` or `main.m`: a small C or Objective-C
program, built with the macOS SDK's clang, that asks specific questions about one API
and prints one line per question, `<check> key=value ...`. A `main.m` probe is built
with ARC and linked against the macOS SDK's Foundation framework (`-framework
Foundation`), for questions that need an NS class or protocol from Apple's SDK. It
records what macOS does and does not judge it. Shared helpers are in `probe.h`.

A spec claim that waits for a probe is marked `pending-probe` and names the check line
that settles it, as `<group>/<probe>:<check>`, or `<check>` alone where the spec names
its probe once. A claim that only restates a definition in Apple's open-source code
(a call number, a constant's value) cites that code and needs no probe. A claim about
what macOS does at run time is `pending-probe` until a results file shows it, even when
the source or the manual page says the same.

Each request is one entry below:

```
### R<n> <group>/<probe>: <what it settles>
- Needed by: <tier or subsystem, and the design text that needs it>
- Spec: <Docs/spec/... file>
- Probe: <Tests/probes/... directory>
- Asks: <the questions, by check name>
- State: open | observed in <results file> | done
```

A new request adds the probe, the spec claims marked `pending-probe`, and an entry
here, in one change. `run.sh` finds every probe on its own.

## Running the queue on a Mac

On a Mac running macOS on Apple hardware, as your normal user (not root, not `sudo`):

1. If `xcrun clang --version` fails, install the Command Line Tools:
   `xcode-select --install`
2. Get the tree (the probes need nothing else built):
   `git clone --depth 1 --branch main https://github.com/ayeed-xec/GraphyxOS.git`
   then `cd GraphyxOS`.
3. Run every probe on the Mac's own disk: `Tests/probes/run.sh`
   It prints `results: <path>`. That file is the result of the run. To run only
   some probes, name them: `Tests/probes/run.sh foundation/classes foundation/values
   foundation/errors foundation/archives`.
4. Run the path probe again on an HFS+ volume, the file system the T1 image uses. These
   commands use fresh temporary paths, so they can be repeated:

   ```
   img="$(mktemp -d)/bootprobe.dmg"
   mnt="$(mktemp -d)"
   hdiutil create -size 64m -fs HFS+ -volname bootprobe -o "$img"
   hdiutil attach -nobrowse -mountpoint "$mnt" "$img"
   Tests/probes/run.sh --workdir "$mnt" syscall/files
   hdiutil detach "$mnt"
   ```

5. Send back both results files exactly as written, unedited. If `run.sh` exited
   non-zero, send its terminal output too.

`run.sh` refuses to run as root, because the reboot probe asks for a halt and only an
ordinary user is refused. On Apple silicon it also runs every probe as x86_64 under
Rosetta when Rosetta is installed; it does not install Rosetta. Everything it writes
goes into a new directory, `.scratch/probes/<UTC time>/`, in the checkout. The results
file is named `<UTC time>-<hw.model>-<macOS build>-<disk|workdir>.txt` and records
the commit, macOS product, version and build, the target version `26.5` and whether the
running version matches it (`macos.target-match: yes|no`), `uname` without the host
name, hardware model, processor, memory, page size, SDK version and build, and clang
version, whether the hardware is arm64, and whether `run.sh` itself ran under Rosetta.
Each probe run is labelled `translated=1` when it is an x86_64 run on arm64 hardware.
It records no host name, user name or serial number: compiler messages and probe
output have the checkout, output directory and home directory replaced by
placeholders.

## Merging a results file

1. Commit the file unchanged as `Tests/probes/results/<its name>` (`probes:` scope).
2. In each spec whose probe appears in it, add a row to the Sources table: `O<n> |
   probe Tests/probes/<group>/<probe>, macOS <version> (<build>), <hw.model>, <arch>,
   output Tests/probes/results/<file>`.
3. For every `pending-probe` claim whose check line is in the file: if the line shows
   what the claim says, replace `pending-probe ...` with `O<n>`; if it shows something
   else, rewrite the claim to what was observed, cite `O<n>`, and say which source it
   differs from. Claims that depend on the architecture need a line from that
   architecture with `translated=0`; a Rosetta line is cited as such and does not
   settle an x86_64 claim. Claims that depend on the file system cite the run whose
   `filesystem` line matches.
4. A probe whose section ends in `build-failed`, `setup-failed` or a non-zero `== exit`
   settles nothing; its claims stay `pending-probe` and the request says why.
5. Set the request's State, and update the WP0.10 entry in `Docs/STATUS.md`.

## Requests

The first requests cover the system calls T0 and T1 make. T0 is freestanding and makes
raw calls: it opens `/dev/console`, writes its report, and halts with `reboot(RB_HALT)`
(SYSTEM-DESIGN 5.2), and its exit status is what the boot tests read (5.1, S06, S07).
T1 is a dynamic program (5.2, S15): dyld loads its libraries from disk with no shared
cache (S14 stage a), and its `NSData`, `NSFileManager`, `NSLog` and `stdout` checks
create, read, list and remove files under `/tmp` and print, then it exits with its
status.

### R1 syscall/trap: the raw system-call convention
- Needed by: T0 (SYSTEM-DESIGN 5.2: raw `syscall` with `0x2000000 | n` on x86_64,
  `svc #0x80` with the number in `x16` on arm64).
- Spec: `Docs/spec/syscall/trap.md`
- Probe: `Tests/probes/syscall/trap`
- Asks: `write-ok`, `write-ok-bytes`, `pipe-two-results`,
  `pipe-two-results-connected`, `pread-4-args`, `pread-4-args-bytes`, `write-ebadf`,
  `write-efault`, `absent`, `absent-sigsys`.
- State: observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`: done for arm64
  (every check, `translated=0`). Open for x86_64: claims 1 and 2 and the x86_64 halves
  of claims 4 to 7 need a run with `translated=0` on an Intel Mac; the file's Rosetta
  section is recorded in the spec and settles none of them, and its `absent` line
  differs from the spec (`rax` keeps the call number instead of `ENOSYS`).

### R2 syscall/exit: exit status as the parent sees it
- Needed by: T1 (S15: exits 0 only if all checks pass). T0 halts instead of exiting
  (5.2); the spec says how that differs.
- Spec: `Docs/spec/syscall/exit.md`
- Probe: `Tests/probes/syscall/exit`
- Asks: `libc-0`, `libc-42`, `libc-255`, `libc-256`, `libc-minus-1`, `trap-0`,
  `trap-42`, `trap-0x1234`, `trap-minus-1`.
- State: done; observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`, arm64
  `translated=0`.

### R3 syscall/reboot: reboot refused to an ordinary user
- Needed by: T0 and T1 (5.2: both halt with `reboot(RB_HALT)`).
- Spec: `Docs/spec/syscall/reboot.md`
- Probe: `Tests/probes/syscall/reboot`
- Asks: `halt-as-user`.
- State: done; observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`, arm64
  `translated=0`.

### R4 syscall/open-close: opening and closing
- Needed by: T0 (5.2: opens `/dev/console`), T1 (S15 file checks, S14 dyld).
- Spec: `Docs/spec/syscall/open-close.md`
- Probe: `Tests/probes/syscall/open-close`
- Asks: `create-mode`, `lowest-free`, `missing`, `empty-path`, `excl-exists`,
  `file-as-dir-component`, `o-directory-on-file`, `dir-wronly`, `dir-rdwr`,
  `dir-rdonly`, `name-256`, `trunc`, `cloexec`, `close-once`, `close-again`,
  `close-minus-1`, `console-node`, `console-open-user`.
- State: done; observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`, arm64
  `translated=0`, on APFS.

### R5 syscall/read-write: transferring bytes
- Needed by: T0 (5.2: writes its report), T1 (S15 `NSData`, `NSLog`, `stdout`; S14).
- Spec: `Docs/spec/syscall/read-write.md`
- Probe: `Tests/probes/syscall/read-write`
- Asks: `write-5`, `write-0`, `read-short`, `read-at-eof`, `read-0`, `write-efault`,
  `read-efault`, `write-on-rdonly`, `read-on-wronly`, `append`, `read-on-dir`,
  `read-minus-1`, `write-closed`.
- State: done; observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`, arm64
  `translated=0`.

### R6 syscall/files: path operations, on APFS and on HFS+
- Needed by: T1 (S15 `NSFileManager` and `NSData writeToFile:atomically:`, on the S19
  HFS+ root).
- Spec: `Docs/spec/syscall/files.md`
- Probe: `Tests/probes/syscall/files`, run twice: default and `--workdir` on HFS+.
- Asks: `filesystem`, `mkdir`, `mkdir-mode`, `empty-dir-nlink`, `empty-dir-listing`,
  `mkdir-exists`, `mkdir-missing-parent`, `stat-file`, `stat-missing`,
  `stat-through-file`, `mkdir-over-file`, `one-file-listing`, `stat-other-case`,
  `rmdir-not-empty`, `rmdir-on-file`, `unlink-on-dir`, `unlink-missing`,
  `rename-over-file`, `rename-over-file-content`, `rename-missing`,
  `rename-file-over-dir`, `rename-dir-over-file`, `rename-dir-over-non-empty-dir`,
  `unlink`, `rmdir`, `rmdir-dot`.
- State: done; observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt` (APFS) and
  `results/20261130T085437Z-Mac15,6-25D125-workdir.txt` (HFS+), arm64 `translated=0`.

### R7 syscall/mmap: mapping memory and files
- Needed by: T1 (S14 stage a: dyld maps every library from disk; S13 allocator).
- Spec: `Docs/spec/syscall/mmap.md`
- Probe: `Tests/probes/syscall/mmap`
- Asks: `page-size`, `anon`, `munmap-unaligned`, `munmap`, `fixed`, `len-0`,
  `neither-private-nor-shared`, `file-bad-fd`, `unaligned-offset`, `file-private`,
  `file-private-write`, `file-shared-write`, `shared-write-on-rdonly-fd`,
  `private-write-on-rdonly-fd`.
- State: observed in `results/20261130T085423Z-Mac15,6-25D125-disk.txt`: done for every
  check on arm64 (`translated=0`). Open for x86_64: `page-size` needs a run with
  `translated=0` on an Intel Mac; the Rosetta section shows 4096, as the spec says, but
  does not settle it.

The next request is about a libSystem member, not a system call. Apple's keymgr source
is GPL, so GRAPHYX writes its own from the names in Apple's open-source order files and
from what this probe sees (ADR-48, ADR-117). The probe calls keymgr only in child
processes with a time limit: a check that blocks or ends in a signal prints
`outcome=timeout` or `outcome=signal:<name>(<number>)`, and that is its answer.

### R8 keymgr/api: the names libkeymgr exports on macOS 26 and what each does
- Needed by: S13 libSystem, `libkeymgr.dylib`. Executables built for the oldest macOS
  targets call `__keymgr_dwarf2_register_sections` before `main` (Csu-88 `crt.c:198`).
- Spec: `Docs/spec/keymgr.md`
- Probe: `Tests/probes/keymgr/api`
- Asks: `library`; `dlsym-<name>` for each of 25 names and for `_os_alloc_once_table`;
  `pw-key-4660`, `pw-key-0`, `pw-key-302`, `pw-key-minus-1`, `pw-key-int-min`,
  `pw-key-int-max`, `pw-scan`, `pw-excludes`, `pw-contended`, `pw-relock`,
  `pw-relock-set`, `pw-unlock-unheld`, `pw-unlock-others`, `pw-set-unlocked`,
  `pw-set-others`; `pw-2-value`, `pw-2-key-<label>` for the same six
  keys, `pw-2-relock`, `pw-2-null-out`; `pw-lock-count`, `pw-lockmode-0` to
  `pw-lockmode-3`; `td-scan`, `td-key-<label>` for the six keys, `td-separate`,
  `td-exit-<key>` for up to ten keys, `cross-pw-first`, `cross-td-first`,
  `td-while-pw-held`; `dwarf2-first`, `dwarf2-late`, `initializer-first`,
  `initializer-late`, `init-keymgr-first`, `init-keymgr-late`; `fork-held-by-other`,
  `fork-held-by-self`; `once-slot-pw-first`, `once-slot-td-first`. A check whose
  function `dlsym` did not find prints `skipped=missing-symbol`. The checks other than
  the look-ups and the two `once-slot` ones are in `checks.h`, which the host test
  `Tests/host/libkeymgr_behaviour` compiles against our library too.
- State: open

### R9 libsystem/members: which libSystem members a process loads
- Needed by: the libSystem umbrella and its member plan (`Docs/spec/libSystem-members.md`);
  the loaded set decides which member dylibs the umbrella must provide and in what order.
- Spec: `Docs/spec/libSystem-members.md`
- Probe: `Tests/probes/libsystem/members`
- Asks: `image-count`, `image`, `member-loaded`, `member-version`.
- State: open

The next requests are for Foundation F0 (`Docs/spec/Foundation.md`). They are
Objective-C probes (`main.m`) built against the macOS SDK's Foundation, because they
observe the classes, values, errors and archives that Apple's Foundation produces. A
check named `class` prints `found=yes image=<library>` and a class the SDK does not
have prints `class-missing name=<name> found=no`; a missing class is a result and
must not end the section. A results file from a macOS version other than 26.5 is
recorded as such and marked in the spec where it settles a 26.5 claim.

### R10 foundation/classes: which library owns each Foundation class and how clusters and tagged pointers look
- Needed by: Foundation F0/F1 (`Docs/spec/Foundation.md`, class and library table;
  ADR-290, ADR-292, ADR-294, ADR-296).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/classes`
- Asks: `class-count`, `protocol-count`, `protocol-error`, `image-class`,
  `image-protocol`, `class` (one per Objective-C class name in the 27.x index) and
  `class-missing` for any name the SDK does not define, `root`, `cluster` for each of
  `nsstring-empty`, `nsstring-format`, `nsmutablestring`, `nsarray-empty`,
  `nsarray-one`, `nsmutarray`, `nsdict-empty`, `nsdict-one`, `nsmutdict`,
  `nsset-one`, `nsmutset`, `nsdata`, `nsnumber-int`, `nsindexpath`, and `tagged` for
  each of `number-int`, `number-yes`, `number-double`, `string`, `string-empty`
  (literals, which the compiler makes constant objects), `date`, and the objects made
  at run time `runtime-number-int`, `runtime-number-longlong-small`,
  `runtime-number-longlong-large`, `runtime-number-double`, `runtime-number-bool`,
  `runtime-string-short`, `runtime-string-long`, `runtime-string-non-ascii`,
  `runtime-date` and `runtime-indexpath`. `image-class` lists the classes in the Foundation, CoreFoundation and
  libobjc images. `image-protocol` lists the protocols whose name string is in one of
  those images or starts with `NS`; `name-image` is the image holding that string,
  which can differ from the image that defines the protocol. `root` names the NSObject and
  NSProxy superclasses and images. `tagged` says whether the pointer is tagged;
  `framework-version` gives the install name and the current and compatibility
  versions of Foundation and CoreFoundation.
- State: observed in `results/20261229T085442Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`, and again with the run-time samples in
  `results/20261229T085920Z-Mac15,6-25D125-disk.txt`. Settled for now (ADR-290): the
  library of all 274 classes, the roots, the clusters and which samples are tagged.
  Open: the same on 26.5; every x86_64 claim, because those sections ran under
  Rosetta (`translated=1`); the library that defines each protocol, which `name-image`
  does not prove; where tagging stops.

### R11 foundation/values: hashes, descriptions, equality, rounding, locale output and formatting of fixed values
- Needed by: Foundation F1 and F3 (`Docs/spec/Foundation.md`; ADR-290, ADR-296,
  ADR-308).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/values`
- Asks: `hash` for each fixed value in the probe; `desc` (description and class);
  `equal` (number type encodings, comparisons, `copy` identity for immutable
  collections, decimal vs number, string compare options); `round` (`NSDecimalRound`
  in `plain`, `down`, `up`, `bankers` modes at 2 and -1 places, decimal number
  handler add and divide results, NaN and divide by zero); `locale` (fixed locale
  identifiers only, never the user's current locale); `format` (`NSNumberFormatter`
  decimal, currency, percent, scientific and spell-out styles and parsing in fixed
  locales, `NSByteCountFormatter`); `date` (fixed dates, `NSDateFormatter`, ISO 8601,
  calendar components). No line contains the clock, host name, user name or home path.
- State: observed in `results/20261229T085442Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5, and every
  x86_64 claim (Rosetta only). The hash of `NSNull` and of the `NSValue` range, and
  the pointers in the `NSIndexPath` descriptions, are never expected values.

### R12 foundation/errors: exception names and reasons and NSError domains and codes for fixed failures
- Needed by: Foundation F1, F4 and F5 (`Docs/spec/Foundation.md`; ADR-299,
  ADR-300, ADR-308).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/errors`
- Asks: `exception` (class, raised exception name, reason and user-info count for
  adding nil, out-of-range array access and replacement, nil dictionary key,
  `rangeOfString:nil`, out-of-range string delete; explicitly raised
  `NSInvalidArgumentException`, `NSGenericException`,
  `NSInternalInconsistencyException`, `NSMallocException`; a copied exception),
  `nserror` (domain, code, user-info keys and classes, description,
  localized description, failure reason, recovery suggestion, equality and copy),
  `file-missing` (contents, write, data and remove of a relative missing path),
  `json` (truncated input, fragments with and without
  `NSJSONReadingFragmentsAllowed`, valid parse and write), `plist` (garbage,
  truncated XML, XML and binary write; the first eight bytes of the binary plist),
  `unarchive` (garbage, empty data, `initForReadingFromData:` with empty data and a
  catch of any raised exception).
- State: observed in `results/20261229T085442Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5, and every
  x86_64 claim (Rosetta only). The pointers printed for `NSUnderlyingError` are never
  expected values.

### R13 foundation/archives: NSSecureCoding archives of fixed objects and the bytes a Mac reads and writes
- Needed by: Foundation F5 (`Docs/spec/Foundation.md`; ADR-300, ADR-308).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/archives`
- Asks: `conforms` (whether the listed classes conform to `NSSecureCoding` and
  `NSCoding`, and the probe's own minimal `ProbeBox` class); `archive` (keyed archives
  under secure and non-secure coding, base64 bytes and length for a small array, a
  mixed dictionary and `ProbeBox`, and whether the two dictionary archives are equal);
  `unarchive` (decode with the allow list, class names, number `objCType`, date
  interval, descriptions and equality); `custom-archive` (an application-style
  `NSSecureCoding` class round-trips); `allow-list` (rejecting a class not in the
  allow list, and an archive with an unknown class name); `malformed` (truncated,
  header-only, empty, text, and an empty allow list). Errors print domain, code and
  localized description.
- State: observed in `results/20261229T085442Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5; every x86_64
  claim (Rosetta only); and which classes decode without being in the allow list,
  since an empty list still decoded an `NSString`.

### R14 foundation/nslog: the exact stderr line NSLog writes
- Needed by: Foundation F1 (`Docs/spec/Foundation.md`; ADR-319).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/nslog`
- Asks: the exact bytes between `nslog-begin` and `nslog-end`: one `NSLog` call
  with a fixed format and argument, capturing the date/time zone, fractional-second
  digits, process name and pid format, spacing, and trailing newline.
- State: open; no Mac result yet. The probe records the line on macOS 26.5.

### R15 foundation/f1a: what F1a assumes about numbers, values, ranges, strings and subclasses
- Needed by: Foundation F1a (`Docs/spec/Foundation.md`; ADR-321 to ADR-326).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/f1a`
- Asks: `number` and `number-init` (class, `objCType`, `CFNumberType`, description,
  hash and conversions of every `numberWith...` and `initWith...` method at the limits of
  its type); `equal` and `hash` (25 numbers of mixed types against each other: `isEqual:`,
  `isEqualToNumber:`, `compare:`, `CFEqual`, equal hashes); `number-nil`; `range`
  (`NSRangeFromString` on good, empty and malformed text); `encoding`
  (`NSGetSizeAndAlignment`), `value`, `value-description`, `value-size`, `value-nil` and
  `value-equal` (`NSValue` with good and bad encodings and wrong sizes, with the texts of
  the exceptions); `subclass` (an initializer of a cluster sent to a subclass without
  it); `string-bounds`, `string-nil`, `string-empty`, `string-replace` and `string-lines`;
  `mark` (a byte order mark in `initWithBytes:length:encoding:`); `assertion` (the reason of
  the exception and the logged line of `NSAssertionHandler`);
  `log` (whether the number in an `NSLog` line is the thread's id). A call that may crash
  runs in a child, and `signal=` says how it ended.
- Run: `Tests/probes/run.sh foundation/f1a`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: open; no Mac result yet. Every value marked "assumed" in
  `Tests/images/userland/foundation*.m` waits for it.

### R16 commoncrypto/modes: CommonCrypto where neither a standard nor a published test answers
- Needed by: `libcommonCrypto` Group B (ADR-341).
- Spec: `Docs/spec/commoncrypto.md`, "Answers only a Mac has"
- Probe: `Tests/probes/commoncrypto/modes`
- Asks: `ctr-wrap-<cipher>` (how wide the counter is, with an IV of all ones) and
  `ctr-no-option-<cipher>` (the same without `kCCModeOptionCTR_BE`); `cfb-pieces-<cipher>`,
  `cfb8-pieces-<cipher>` and `ofb-pieces-<cipher>` (five bytes at a time, ending inside a
  block); `cbc-partial-<cipher>` (the status for a message that is not whole blocks), each
  for `aes`, `des`, `3des`, `cast`, `rc2` and `blowfish`; `equal-keys-3des`, `weak-key-des`,
  `key-256-rc4`, `key-512-rc4`, `key-5-rc2`, `key-128-rc2` and `key-17-aes`.
- State: open

### R17 launchd/services: bootstrap services, check-in and vproc in the user domain
- Needed by: launchd L2 (Mach services and the bootstrap server, `Docs/spec/launchd.md`)
  and L3 (user/gui domains, vproc).
- Spec: `Docs/spec/launchd.md`, "Mach services and the bootstrap server (L2a)" and
  "vproc: `swap_integer` and `switch_session`".
- Probe: `Tests/probes/launchd-probe.sh`
- Asks: `parent` (whether `bootstrap_parent` on the system bootstrap returns the same
  port), `lookup-pid` (per-pid look-up error in the system domain), `register`
  (non-root error), `checkin-once` (ordinary user checking in a system name), and
  `lookup` around a `HideUntilCheckIn` job before check-in, after check-in and after
  exit; `print` around a `ResetAtClose` job as the last look-up send right closes; the
  check-in error of a child of a job that owns the name.
- State: open

The window system (R18 to R25). The design is `Docs/design/WINDOWSERVER.md`, and the
answers so far are explained in `Tests/probes/windowserver/windowserver-study.md`. All
eight ran on macOS 26.6.2 (25G83), a Mac16,12 with one 60 Hz display at 2x, on battery;
that is not the target release, so no answer is settled for 26.5. The probes look only at
windows they open themselves, take no picture and ask for no permission.

### R18 windowserver/structure: what WindowServer is made of, which services it owns and what it links
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Processes and
  components"; ADR-07, ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/structure`
- Asks: `server-file` (path, owner, mode), `server-process` and `server-process-count`
  (user numbers, parent), `launchd-plist`, `launchd-key` and `launchd-mach-service` (the
  job's file, its keys and services), `related-service` (services of the Dock and
  WindowManager jobs), `server-slice`, `image`, `link` and `link-count` (libraries linked
  by WindowServer, SkyLight, QuartzCore, CoreGraphics, AppKit and IOSurface, and whether
  a link is upward).
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; what
  starts the server and what happens when it dies, which the job's file does not say and
  which may not be tried on a Mac in use.

### R19 windowserver/interface: the names SkyLight and CoreGraphics export and which of them are public
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "SkyLight's exported
  functions"; ADR-07, ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/interface`
- Asks: `sdk-headers`, `export` (one per exported name, with its language, whether a
  public header has the name, and the library it is re-exported from), `export-count`,
  `export-total`, `reexport-count`, `family` (names by prefix), `class` and `class-count`
  (Objective-C classes).
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; whether
  Swift and C++ names are public, which a search of the headers cannot tell. What a name
  does is not asked: a name alone is no specification.

### R20 windowserver/windows: numbers, order, levels, places, cover, minimising and full screen of our own windows
- Needed by: S22 graphics and S25 AppKit, wave 4 (`Docs/design/WINDOWSERVER.md`, "The
  scene"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/windows`
- Asks: `create`, `info-key` and `info-name` (what the window list says of a window),
  `ordering`, `level-key`, `level-set`, `coordinates`, `move`, `geometry`,
  `geometry-info`, `titled`, `transparency`, `shadow`, `sharing`, `occlusion`,
  `minimise`, `hide-app`, `full-screen`. Each action is read back at once and again after
  the run loop has turned.
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; what is
  really on the glass for shadows, transparency and very high levels, since no picture is
  taken; Spaces, tabs, sheets and menus, which are not asked.

### R21 windowserver/drawing: sharing of surfaces, buffer layout, pixel formats and when a transaction commits
- Needed by: S22 graphics, S23 CoreGraphics and S24 CoreAnimation, wave 4
  (`Docs/design/WINDOWSERVER.md`, "Surfaces"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/drawing`
- Asks: `seed`, `in-use` and `share` (IOSurface counters, locks and lifetime across two
  processes), `row`, `row-align` and `row-asked` (row lengths and limits), `raw-format`
  and `format` (pixel formats IOSurface and CoreVideo take), `draw-context`,
  `window-colour`, `transaction` (where CATransaction commits in the run loop, nesting,
  flush, threads), `server-hold` (when a replaced surface becomes free).
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; whether
  deeper windows change the stored pixels; whether the port or the use count kept a
  surface in use.

### R22 windowserver/displays: display sizes, modes, colour and the timing of display links
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Displays and
  frame timing"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/displays`
- Asks: `display-count`, `display`, `display-colour`, `mode-count`, `mode`, `screen`,
  `screen-edr`, `display-link` (interval, lateness, asked rates, hidden and off-screen
  windows), `cv-link`.
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; 120 Hz and
  variable rates, several displays, mixed scales, mode changes and displays coming and
  going, none of which this Mac could show.

### R23 windowserver/failure: what happens to a window when its program dies, stops or is busy
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Failure"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/failure`
- Asks: `death` (exit, `_exit`, signals, abort and a bad access, and the time until the
  window is gone), `exec`, `stopped`, `busy`, `uncommitted`. The probe kills only children
  it started. macOS writes crash reports for two of them, which stay on the Mac.
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; the
  server's own death, which would log the user out.

### R24 windowserver/speed: how long windows, commits and frames take and what a window costs in memory
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Budgets"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/speed`
- Asks: `conditions` (power, heat and display rate during the run), `speed` (create, show,
  move, resize and close, 100 runs each, as the call and as seen at the server), `frame`
  (commit to presented), `memory` (the program's own footprint for each window).
- State: observed in `results/20261229T174502Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2
  (25G83), arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64, on mains
  power and at 120 Hz; the server's own memory and processor time, which need root. The
  numbers are measurements of one Mac and never expected values.

### R25 windowserver/events: the path, order, content and age of input events, and focus
- Needed by: S22 graphics and S25 AppKit, wave 4 (`Docs/design/WINDOWSERVER.md`,
  "Input"; ADR-400).
- Spec: `Docs/spec/windowserver.md`
- Probe: `Tests/probes/windowserver/events`
- Asks: `permission` (which event permissions the probe has; it asks for none), `part` and
  `step`, `event`, `notification`, `focus`, `frozen` (what a program that slept through
  its input gets afterwards). Needs a person who clicks and types:
  `WS_INTERACTIVE=1 Tests/probes/run.sh windowserver/events`, or `WS_INTERACTIVE=rest`
  for steps 5 to 10. Alone it asks only what it can do to its own windows.
- State: observed on macOS 26.6.2 (25G83), arm64 `translated=0`: alone in
  `results/20261229T181039Z-Mac16,12-25G83-disk.txt`; with a person, steps 1 to 4 in
  `results/20261229T180538Z-Mac16,12-25G83-disk.txt` (made by an earlier source, whose
  later steps are not used) and steps 5 to 10 in
  `results/20261229T181144Z-Mac16,12-25G83-disk.txt`. Open: the same on 26.5 and natively
  on x86_64; dragging the title bar of a frozen window; a real click on an inactive
  program's window; momentum after a flick; event taps and made-up input, which need a
  permission.

### R22 windowserver/observe: a press held perfectly still for two seconds
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Input"; the design's
  pacer and router budgets assume clicks are not drags that waited).
- Spec: `Docs/spec/windowserver.md`, claim 41 (`pending-probe`, check
  `windowserver/observe:hold-still`).
- Probe: `Tests/probes/windowserver/observe` (needs a person, `WS_INTERACTIVE=1`).
- Asks: `event` lines for one press held still for two full seconds, then released
  without moving: `clicks`, `age-ms`, whether any `moved` or `dragged` event arrives
  while the press is still, and `hold-still done downs ups`.
- State: pending-probe. Open points asks whether claim 41's zero comes from the
  movement or from the time held; every press that moved was also held 284 ms or more.

### R23 windowserver/observe: the pointer's picture
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Cursors": the
  server draws the cursor for the whole screen).
- Spec: `Docs/spec/windowserver.md`, cursor claims (`pending-probe`, check
  `windowserver/observe:cursor`).
- Probe: `Tests/probes/windowserver/observe` (no person needed for the arrow and
  I-beam lines).
- Asks: `cursor` lines: size, hotspot, checksum and frame count of the arrow, the
  I-beam, and the cursor that is current over the probe's view. The image itself is
  never saved; the checksum only tells two cursors apart.
- State: pending-probe. Open points asks what is on the glass; this settles what the
  server must be able to draw for a cursor and at what sizes (1x and 2x).

### R24 windowserver/observe: menus and sheets
- Needed by: S22 graphics and S25 AppKit, wave 4 (`Docs/design/WINDOWSERVER.md`,
  "Window levels" and "Input"; WS-10 and WS-26 meet menus and sheets first).
- Spec: `Docs/spec/windowserver.md`, level and key-window claims (`pending-probe`,
  checks `windowserver/observe:menu`, `windowserver/observe:sheet`).
- Probe: `Tests/probes/windowserver/observe` (menu needs a person; the sheet lines
  alone run without one).
- Asks: the level a tracking menu's window sits at, whether the program's
  `sendEvent:` is called while the menu tracks (`tracking-ticks`), the sheet's level,
  whether the sheet is the key window while up, and the code and timing of its end.
- State: pending-probe. Open points asks how menus and sheets sit above the windows
  of their own program.

### R25 windowserver/observe: a key held while the active program changes
- Needed by: S22 graphics, wave 4 (`Docs/design/WINDOWSERVER.md`, "Input": what the
  server owes a program whose key is still down when focus moves).
- Spec: `Docs/spec/windowserver.md`, claim 44 and the key-release rules
  (`pending-probe`, check `windowserver/observe:key-away`).
- Probe: `Tests/probes/windowserver/observe` (needs a person, `WS_INTERACTIVE=1`).
- Asks: with A held across the moment another program becomes active: whether this
  program's `key-up` arrives after `key-away`, its `age-ms`, and what flags events
  come with. Settles which program the server gives a release to, and whether one
  program can hold a key through another's whole active time.
- State: pending-probe. Open points asks "keys pressed while a program is frozen
  (claim 44)" and "which program becomes active when the active one ends".

### R26 windowserver/observe: what a program can observe about secure keyboard entry
- Needed by: S22 graphics (`Docs/design/WINDOWSERVER.md`, "Security": the server
  decides what a program sees of another program's typing).
- Spec: `Docs/spec/windowserver.md`, a new claim to write when the results come
  (`pending-probe`, checks `windowserver/observe:secure`).
- Probe: `Tests/probes/windowserver/observe` (needs a person only to type abc in the
  probe's own field; `WS_INTERACTIVE=1`).
- Asks: `secure-before`, `enabled`, `typed-length`, `secure-still`, `after` — the
  public EnableSecureEventInput and IsSecureEventInputEnabled round trip, whether the
  program that owns the field still receives its keys whole while secure input is on,
  and which event permissions a program has without asking for any.
- State: pending-probe. The design's Security section must say what the server hides
  when a program turns secure input on; nothing in the spec says today what is
  observable.
