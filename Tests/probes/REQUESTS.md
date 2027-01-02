<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Probe requests

The queue of questions about macOS behavior that only a run on Apple hardware can
answer (SYSTEM-DESIGN 2.3). Whoever holds a Mac works through it with `run.sh`; the
results come back as files and are merged into the specs under `Docs/spec/`.

## How a request is written

A probe is `Tests/probes/<group>/<probe>/main.c`, `main.m` or `main.swift`: a small C,
Objective-C or Swift program, built with the macOS SDK's clang or Apple's swiftc, that
asks specific questions about one API and prints one line per question,
`<check> key=value ...`. A `main.m` probe is built with ARC and linked against the macOS
SDK's Foundation framework (`-framework Foundation`), for questions that need an NS class
or protocol from Apple's SDK. A `main.swift` probe is built for macOS 26.0 with `-O`. A
probe records what macOS does and does not judge it. Shared helpers are in `probe.h`.

A spec claim that waits for a probe is marked `pending-probe` and names the check line
that settles it, as `<group>/<probe>:<check>`, or `<check>` alone where the spec names
its probe once. A claim that only restates a definition in Apple's open-source code
(a call number, a constant's value) cites that code and needs no probe. A claim about
what macOS does at run time is `pending-probe` until a results file shows it, even when
the source or the manual page says the same.

The target is macOS 26.5. The head of a results file names the version it ran on. A
result from another release of macOS 26 counts until a run on 26.5 says otherwise. A
result from macOS 27 does not settle a claim about 26.5 by itself: sizes, colors, text
widths and library versions changed between the two (compare `appkit/metrics` in the
files of 2027-01-01). It counts where a macOS 26 run or the 26.5 SDK says the same; a
claim that rests on it alone stays `pending-probe` and says so.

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
  Run again in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, the same Mac and system.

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
  Run again in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, the same Mac and system.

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
  Run again in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, the same Mac and system.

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
  Run again in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, the same Mac and system.

### R14 foundation/nslog: the exact stderr line NSLog writes
- Needed by: Foundation F1 (`Docs/spec/Foundation.md`; ADR-319).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/nslog`
- Asks: the exact bytes between `nslog-begin` and `nslog-end`: one `NSLog` call
  with a fixed format and argument, capturing the date/time zone, fractional-second
  digits, process name and pid format, spacing, and trailing newline.
- State: observed in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64
  claim (Rosetta only). The date, the time and the numbers in brackets are never expected
  values.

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
- State: observed in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).
  `Docs/spec/Foundation.md` lists what differs from what F1a assumed.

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
- State: observed in `results/20261230T173430Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).
  The rows of `Docs/spec/commoncrypto.md` are settled for 26.3, and
  `Tests/host/libcommonCrypto/run.sh` holds our library to the same lines.

### R17 launchd/services: bootstrap services, check-in and vproc in the user domain
- Needed by: launchd L2 (Mach services and the bootstrap server, `Docs/spec/launchd.md`)
  and L3 (user/gui domains, vproc).
- Spec: `Docs/spec/launchd.md`, "Mach services and the bootstrap server (L2a)" and
  "vproc: `swap_integer` and `switch_session`".
- Probe: `Tests/probes/launchd-probe.sh`
- Asks: `parent` (whether `bootstrap_parent` on the system bootstrap returns the same
  port), `lookup-pid` (per-pid look-up in the system domain, with and without the flag),
  `register` (non-root error), `check-in` (an ordinary user and a system name), and
  `HideUntilCheckIn` (a look-up before the check-in, after it, and after the job was
  killed); `ResetAtClose` (what becomes of a client's old send right when the job is
  killed, with the key and without); the check-in error of a child of a job that owns
  the name. The parts before it: `launchctl` texts and exit statuses, the environment of
  a job, `ThrottleInterval` and `ExitTimeOut`.
- Run: with R26, in one command: `Tests/probes/launchd-probe.sh | tee launchd-probe.txt`
- State: open. `run.sh` cannot run it: `Tests/probes/launchd-probe.sh` starts temporary jobs in
  the login session of the user, and nobody has done that yet.

### R26 launchd/xpc: the XPC services of an application
- Needed by: launchd L2b (`xpc_main`, service bundles, a domain for each client).
- Spec: `Docs/spec/launchd.md`, "XPC services (L2b)"; ADR-257, ADR-259 to ADR-261.
- Probe: `Tests/probes/launchd-probe.sh`, which builds `Probe.app` with its services
  `org.graphyx.probe.*` in a temporary directory with the Mac's own clang.
- Asks:
  - `xpc-restart`: how soon a service that was killed, or exited, runs again for the next
    message, twelve times in a row, and whether there is a throttle.
  - `xpc-exit`: whether the client's exit ends its service with SIGTERM or SIGKILL, how soon,
    and how soon when the service ignores SIGTERM.
  - `xpc-lookup`: whether `bootstrap_look_up`, `xpc_connection_create_mach_service` and a
    look-up with the client's pid find a private service, from the client and from another
    process, and what `launchctl print pid/<client>` names.
  - `xpc-sibling`: whether a service reaches the other services of the same application.
  - `xpc-main`: what `xpc_main` prints in a program launchd did not start, and with which
    signal it ends.
  - `xpc-info`: environment, working directory, umask, session and process group of a service,
    and the time of its first answer.
  - `xpc-session`: the audit session with and without `JoinExistingSession`.
  - `xpc-key`: whether an unknown key in `XPCService` matters.
  - `xpc-identifier`: a bundle whose directory and `CFBundleIdentifier` differ, asked for by
    either name.
- Run: with R17, in one command, on a Mac, as your normal user and without `sudo`:
  `Tests/probes/launchd-probe.sh | tee launchd-probe.txt`. It needs the Command Line Tools,
  takes up to ten minutes and removes all it made when it ends. Send `launchd-probe.txt`.
- State: open.

### R95 to R99 launchd/launchctl: domains, disabled jobs and the words of `launchctl`
- Needed by: launchd L3 (domains, the control protocol, `Commands/launchctl`).
- Spec: `Docs/spec/launchd.md`, "Domains and `launchctl` (L3)"; ADR-410 to ADR-416.
- Probe: `Tests/probes/launchd-probe.sh`, the part "domains and launchctl".
- Asks:
  - R95: the text of `launchctl error` for each number from 0 to 200.
  - R96: usage, text and exit status of each command without arguments, with bad targets,
    another user's domain, a service that is not there and no rights; `setenv`, `getenv` and
    `unsetenv` of a variable that is not set; the names (not the values) that `print` shows of a
    domain, and `print` of a job of ours.
  - R97: which jobs `gui/<uid>` and `user/<uid>` take, for each `LimitLoadToSessionType`, an
    empty list, a wrong type and another case; property lists of mode 664 and 666, and a link.
  - R98: what `disable` does to a job that runs; `bootstrap`, `load` and `load -F` of a disabled
    job; mode and owner of the files that keep it. macOS keeps the label
    `org.graphyx.probe.disabled` as enabled afterwards; `launchctl` cannot take that back.
  - R99: `kickstart` of an idle and a running job, `-k` and the signal it sends, right after a
    kill; `blame`; when `bootout` returns.
- Run: with R17 and R26, in one command: `Tests/probes/launchd-probe.sh | tee launchd-probe.txt`
- State: open.

### R100 to R104 launchd/demand: times, paths, sockets and the conditions of `KeepAlive`
- Needed by: launchd L4 (`StartCalendarInterval`, `StartInterval`, `WatchPaths`,
  `QueueDirectories`, `Sockets`, `KeepAlive`, `launch_activate_socket`).
- Spec: `Docs/spec/launchd.md`, "Starting on demand (L4)"; ADR-420 to ADR-427.
- Probe: `Tests/probes/launchd-probe.sh`, the part "starting on demand".
- Asks:
  - R100: whether a calendar time or an interval that comes while the job runs starts it again
    after its exit.
  - R101: mode of a UNIX socket without and with `SockPathMode`; a file that is there already;
    what is left at the paths after the unload.
  - R102: `launch_activate_socket` for a program outside launchd, a name that is not there, one
    whose socket failed, twice for one name; the descriptors of `localhost` without `SockFamily`.
  - R103: how often a job runs for `SuccessfulExit`, `Crashed`, `AfterInitialDemand`, `PathState`
    and `OtherJobEnabled`, with and without `RunAtLoad`, for exits and for SIGTERM and SIGKILL.
    The signals of a crash are not tried: each would leave a crash report.
  - R104: which changes of a watched path start a job; what fills a queue directory.
- Run: with R17, R26 and R95 to R99, in one command:
  `Tests/probes/launchd-probe.sh | tee launchd-probe.txt`
- State: open.

### R105 to R107 launchd: whose rights open a daemon's streams; `ExitTimeOut` and `ThrottleInterval` 0
- Needed by: launchd L4 (`xpcproxy`, ADR-416) and L5 (shutdown).
- Spec: `Docs/spec/launchd.md`, the order of the proxy's steps; "Shutdown".
- Probe: not in `Tests/probes/launchd-probe.sh` yet: both need root on the Mac (a daemon in the
  system's domain), and the script runs as an ordinary user. `pending-probe`.
- Asks:
  - R105: a daemon with `UserName` and `StandardOutPath`: the owner of a file that launchd makes
    for it; whether the job starts when the path is in a directory that only root may write;
    whether a symbolic link at the path is followed, and with whose rights; what a FIFO at the
    path does; the same for `WorkingDirectory` in a directory closed to the user.
  - R106: `ExitTimeOut` 0 on a job that ignores SIGTERM: `launchd.plist(5)` says that 0 is
    infinity and can stall shutdown; whether shutdown of macOS 26.5 still waits without end.
  - R107: `ThrottleInterval` 0 and 1 with `KeepAlive` on a program that ends at once: the
    number of starts in 30 seconds. This one needs no root and goes into the script.
- State: open.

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

### R40 foundation/collections: what F1b assumes about collections, data, index sets, index paths and CFError
- Needed by: Foundation F1b (`Docs/spec/Foundation.md`, "F1b collections and data design";
  ADR-329, ADR-490 to ADR-501).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/collections`
- Asks: `class` (the class, those above it, its library and the size of its memory for each kind
  of collection and data at the sizes where the class may change), `shared` (whether two empty
  ones are one object), `literal` (the first words of constant arrays and dictionaries, no
  addresses); `rule` (which of two equal keys or objects stays, objects of an ordered set that
  are already in it, whether `-array`, `-set` and `-reversedOrderedSet` follow a change,
  `valueForKey:`); `hash` and `data-hash`; `mutation` (which ways to enumerate notice a change);
  `description` (each character that is or is not quoted, collections in collections, data and
  index sets); `mistake` (name and text of the exception for nil, for an index, a range or a
  capacity out of bounds, and for a subclass that implements nothing); `data`, `base64` and
  `base64-lines`; `index-set`, `index-path` (which paths are tagged pointers),
  `index-path-hash`, `counted-set`; `error` (a `CFErrorRef` as an `NSError`); `geometry`,
  `geometry-text`, `geometry-align` and `geometry-divide` (the functions on rectangles and their
  texts). A call that may crash runs in a child, and `signal=` says how it ended. It writes no
  file.
- State: open; no Mac result yet.

### R50 commoncrypto/publickey: numbers, DH, EC and RSA of CommonCrypto where no published text answers
- Needed by: `libcommonCrypto` Group C (ADR-350 to ADR-356).
- Spec: `Docs/spec/commoncrypto.md`, "Answers only a Mac has"
- Probe: `Tests/probes/commoncrypto/publickey`
- Asks: `library-version`; `divide-by-zero`, `modulo-zero`, `power-even`, `power-zero`,
  `power-one` (arithmetic with no answer, each in a child, since it may crash);
  `number-text`, `number-random`; `dh-public`, `dh-peer`, `ec-components`, `ec-compact`
  (whether leading zero bytes are kept, and which keys are refused); `rsa-exponent`,
  `rsa-crypt`, `rsa-decrypt-padding`, `rsa-containers`, `rsa-from-data`, `rsa-generate`;
  `checksum`. Keys are made for the run, and none is printed.
- Run: `Tests/probes/run.sh commoncrypto/publickey`. It needs no password and writes only
  into a new folder under `.scratch/probes`.
- State: observed in `results/20261231T112923Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta
  only). `number-random` ended by its alarm and settles nothing: R51. The other rows of
  `Docs/spec/commoncrypto.md` are settled for 26.3, and `Tests/host/libcommonCrypto/run.sh`
  holds our library to the same lines, less the undefined ones of `checksum` (ADR-357).

### R51 commoncrypto/publickey: what R50 left open
- Needed by: `libcommonCrypto` Group C (ADR-357).
- Spec: `Docs/spec/commoncrypto.md`, "Answers only a Mac has"
- Probe: `Tests/probes/commoncrypto/publickey`
- Asks: `number-random` (each request in a child of its own, so one that never ends takes
  only its own answer); `no-answer` (whether a division without an answer sets its result or
  leaves it, also for `CCBigNumMulMod`, `CCBigNumModI` and a negative modulus); `dh-edge`
  (peer values around the prime); `rsa-modulus` (even and short moduli); `rsa-lengths` (how
  far apart the lengths of two primes may be); `rsa-size` (the smallest key that is made).
  The other lines are those of R50 and have to come out the same.
- Run: `Tests/probes/run.sh commoncrypto/publickey`. It needs no password and writes only
  into a new folder under `.scratch/probes`.
- State: open

### R60 foundation/uuid: how NSUUID is built, parsed, printed, hashed and subclassed
- Needed by: Foundation F1c (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/uuid`
- Asks: `class`, `method` and `protocol` (the class each initializer returns, its superclass,
  size, methods and coding class); `random` (version, variant and repeats of 2000 new
  UUIDs); `parse` (good, malformed, non-ASCII, nil and wrong-class text); `bytes` (NULL in
  and out); `text` (`UUIDString`, `description`, `debugDescription`); `hash` (36 UUIDs
  against `CFHash` and the hash of `NSData` with the same bytes); `equal` (nil, strings,
  `CFUUID`, subclasses); `copy`; `compare` (each byte, order, nil and wrong class);
  `subclass` (which methods go through `getUUIDBytes:` and what inherited initializers do).
- Run: `Tests/probes/run.sh foundation/uuid`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R61 foundation/decimal: the layout and the arithmetic of NSDecimal
- Needed by: Foundation F1c (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/decimal`
- Asks: `layout` and `raw` (bit fields, error values, which bytes a function writes);
  `compact`; `compare` (23 values against each other); `round` (every mode, positive and
  negative scales, limits); `normalize`; `operands` and `operation` (add, subtract,
  multiply and divide in every rounding mode with the returned error); `alias` (the result
  in the place of an operand); `power` and `power-of-10`; `string` and `string-locale`;
  `random` and `random-more` (fixed pseudo-random operands, to check a model of the rules).
- Run: `Tests/probes/run.sh foundation/decimal`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R62 foundation/decimal-number: NSDecimalNumber, its behaviors and its place among numbers
- Needed by: Foundation F1c (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/decimal-number`
- Asks: `class`, `method`, `protocol`, `name` and `constant`; `with-mantissa`, `with-decimal`,
  `with-integer`, `class-method` and `instance-method` (every way to make one); `parse` and
  `parse-locale`; `text` and `text-locale`; `convert` and `convert-type` (every
  `...Value` method at the limits of its type); `relate`, `hash` and `bridge` (against
  `NSNumber` and `CFNumber`); `arithmetic` and `arithmetic-...` (each operation with the
  default, a nil, a raising, a silent and a recording behavior, nil and `NSNumber`
  operands, the messages a behavior gets and what its answer does); `default` (the default
  behavior, per thread); `handler-error`, `handler-setting` and `handler-object`;
  `number-decimal` (`decimalValue` of every kind of `NSNumber`, and `numberWithDouble:`);
  `copy`; `subclass`.
- Run: `Tests/probes/run.sh foundation/decimal-number`. It needs no password and writes only
  into a new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R63 foundation/affine-transform: the arithmetic, limits and texts of NSAffineTransform
- Needed by: Foundation F1c (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/affine-transform`
- Asks: `class`, `layout`, `protocol`, `method` and `appkit` (which methods exist without
  AppKit); `make`; `translate`, `degrees`, `degrees-rule`, `radians`, `radians-rule` and
  `scale` (order of application, conversion of degrees, NaN and infinity); `invert` and
  `invert-threshold` (the exception and the exact determinant at which it starts); `join`,
  `join-nil` and `join-override`; `point`; `hash`; `equal`; `description` and
  `debug-description`; `subclass`.
- Run: `Tests/probes/run.sh foundation/affine-transform`. It needs no password and writes only
  into a new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R64 foundation/invocation: method signatures, invocations and message forwarding
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/invocation`
- Asks: `class`, `instance-methods` and `class-methods`; `signature` (every type encoding, good
  and malformed: count, frame length, return type, the exception text), `signature-index`,
  `signature-equal`, `signature-description`, `signature-missing`, `signature-class`,
  `signature-copy`, `signature-new` and `signature-shared`; `return`, `return-set`,
  `return-before-invoke` and `return-nil-target` (the bytes of each return type); `arguments`,
  `argument-index-set`, `argument-index-get`, `argument-NULL`, `void-return`; `retain`,
  `retain-block`, `retain-object`, `retain-target`, `retain-result` and `retain-replace` (what
  `retainArguments` keeps); `invoke` (reuse, exceptions, wrong use); `forward` (the order of the
  forwarding methods and what an unanswered message does).
- Run: `Tests/probes/run.sh foundation/invocation`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R65 foundation/proxy: what NSProxy and NSProtocolChecker answer themselves and what they forward
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/proxy`
- Asks: `class`, `instance-methods`, `class-methods`, `protocol-methods` and `proxy-conforms`;
  `relay` (a forwarding proxy: which messages reach `forwardInvocation:`); `bare` (a proxy that
  overrides nothing: the exception texts); `class-side`; `checker` (allowed, inherited, optional
  and denied messages, returned targets, nil target and protocol, equality, lifetime).
- Run: `Tests/probes/run.sh foundation/proxy`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R66 foundation/notifications: NSNotification, its center and its queue
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/notifications`
- Asks: `class`, `instance-methods` and `class-methods`; `notification` (creation, equality, hash,
  copy, description, subclasses); `center`, `order`, `match`, `wrong`, `remove`, `add` and
  `nested` (who is called, in which order, and changes during a post); `lifetime`; `queue`
  (blocks on operation queues); `threads` and `stress` (removal while another thread posts);
  `queue-default`, `queue-style`, `queue-coalesce`, `queue-modes`, `queue-dequeue` and
  `queue-lifetime` (NSNotificationQueue).
- Run: `Tests/probes/run.sh foundation/notifications`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R67 foundation/undo: groups, stacks, names and notifications of NSUndoManager
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/undo`
- Asks: `class`, `instance-methods` and `class-methods`; `basic` (order, empty groups, the redo
  stack); `mismatch` (unbalanced calls and nil arguments with their texts); `levels`; `nested`;
  `name`; `user-info`; `remove`; `discardable`; `notification` (the order and the state at each
  one); `inside` (calls made and exceptions raised while undoing); `retain`; `prepare`
  (`prepareWithInvocationTarget:`); `event` (groups opened and closed by the run loop).
- Run: `Tests/probes/run.sh foundation/undo`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R68 foundation/kvc: how key-value coding finds, converts and combines values
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/kvc`
- Asks: `class`, `instance-methods` and `class-methods`; `get-order`, `set-order` and
  `direct-ivars` (the search for accessors and instance variables); `collection-get`,
  `array-proxy`, `set-proxy`, `mutable-array`, `mutable-set` and `mutable-ordered-set` (which
  proxy is made and which accessors it calls); `type-get`, `type-set-...` and their `-ivar`
  forms (every scalar and struct type); `getter-form`, `self`, `undefined-get`, `undefined-set`,
  `path-get`, `path-set` and `validate`; `operator-...` (collection operators on arrays, sets,
  empty and nil values); `dictionary`, `array`, `set` and `ordered-set`.
- Run: `Tests/probes/run.sh foundation/kvc`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R69 foundation/kvo: what key-value observing reports, in which order and on which class
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/kvo`
- Asks: `instance-methods` and `class-methods`; `options` and `change` (every option set and the
  change dictionary); `setter-type`; `automatic`, `manual`, `dependent` and `path`; `array`,
  `set`, `ordered-set` and `collection-observer` (to-many changes); `register` (order,
  duplicates, contexts, removal exceptions, nil arguments); `inside` (changes made in a
  callback); `class` (the generated class); `lifetime`; `threads` (the calling thread, removal
  during a call, stress); `shared` (NSKeyValueSharedObservers).
- Run: `Tests/probes/run.sh foundation/kvo`. It needs no password and writes only into a
  new folder under `.scratch/probes`.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R70 swift/libraries: which Swift libraries macOS has, what they link and what they export
- Needed by: S16 Swift (`Docs/spec/Swift.md`; ADR-550, ADR-554).
- Spec: `Docs/spec/Swift.md`
- Probe: `Tests/probes/swift/libraries`
- Asks: `link` (install name, versions, and every library loaded, loaded weakly or
  re-exported) and `exports` (how many names, how many of them re-exported, and a hash of
  the sorted list) for each library in `/usr/lib/swift` that the design names.
- State: observed in `results/20261230T181546Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64.

### R71 swift/values: what the standard library's values print
- Needed by: S16 Swift, step 1 (`Docs/spec/Swift.md`, "Tests"; ADR-561).
- Spec: `Docs/spec/Swift.md`
- Probe: `Tests/probes/swift/values`
- Asks: `version` (the runtime's own version) and one line for each case of strings,
  numbers, dictionaries, errors, casts and `Mirror`.
- State: observed in `results/20261230T181546Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5, where `version` settles which release
  macOS ships, and natively on x86_64.

### R72 swift/objc: how Swift and Objective-C values cross
- Needed by: S16 Swift, step 1 (`Docs/spec/Swift.md`, "What the runtime needs"; ADR-556).
- Spec: `Docs/spec/Swift.md`
- Probe: `Tests/probes/swift/objc`
- Asks: the class each bridged string, array, dictionary, set, number and error has, and
  calls between Swift and Objective-C classes in both directions.
- State: observed in `results/20261230T181546Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64; the same casts in a
  program without Foundation.

### R73 swift/concurrency: tasks, groups, cancellation, actors and priorities
- Needed by: S16 Swift, step 2 (`Docs/spec/Swift.md`; ADR-558).
- Spec: `Docs/spec/Swift.md`
- Probe: `Tests/probes/swift/concurrency`
- Asks: one line for each case of `async`/`await`, task groups, cancellation, actors, a
  global actor, the main actor and task priorities.
- State: observed in `results/20261230T181546Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125),
  arm64 `translated=0`. Open: the same on 26.5 and natively on x86_64.

### R74 security/library: Security's versions, links, exported names, classes and the services beside it
- Needed by: A5 runtimes, Security (`Frameworks/Security`, `Manifests/Security`).
- Spec: none yet; the measurements are for the first Security specification.
- Probe: `Tests/probes/security/library`
- Asks: `library` and `link` (install name, versions, each linked library with its kind),
  `dependency` (version, link count and re-exports of each one that is loaded), `sdk`,
  `header-class`, `export` (every exported C name that a public header mentions),
  `export-count`, `export-total`, `private-family` (the other names, as counts per prefix),
  `not-in-stub` and `stub-only` (differences from the SDK's Security.tbd), `class-count`,
  `class-family`, `service` (names and keys of thirteen launchd plists). It needs the
  command line tools for the SDK.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R75 security/keys: what a key in memory is and does
- Needed by: A5 runtimes, Security.
- Spec: none yet; `Docs/spec/commoncrypto.md` covers the primitives below it.
- Probe: `Tests/probes/security/keys`
- Asks: `type`, `key`, `external`, `attribute`, `equal`, `support` (87 algorithms, seven key
  pairs, five operations; `support-legend` explains the columns), `sign`, `sign-odd`, `verify`,
  `encrypt`, `encrypt-odd`, `decrypt`, `exchange`, `create` (good and malformed key data),
  `random-key`, `random-attribute`, `random-public`, `random-bytes`, `null`. The fixed keys are
  throwaway test vectors. No key is permanent and no keychain function is called.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R76 security/certificates: what a certificate and a policy object report
- Needed by: A5 runtimes, Security.
- Spec: none yet.
- Probe: `Tests/probes/security/certificates`
- Asks: `type`, `certificate`, `names`, `fields`, `normalized`, `values`, `value`, `select`,
  `short-description`, `equal`, `malformed` (22 forms of one certificate), `policy`,
  `policy-equal`, `policy-description`, `policy-identifier`, `policy-from-identifier`,
  `null`. Eleven certificates made for the probe; nothing is evaluated.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R77 security/trust: accepted chains with the caller's own anchors
- Needed by: A5 runtimes, Security.
- Spec: none yet.
- Probe: `Tests/probes/security/trust`
- Asks: `create`, `type`, `setting`, `evaluate` (22 accepted cases), `result`, `exceptions`,
  `async`, `threads`; `stopped` if macOS refuses a chain, after which the probe ends with
  status 1. Every evaluation has its own anchors only, a fixed date and no network. It
  talks to trustd. Refused chains are not asked: Apple's public header and published
  source say the search then includes the user's keychains, and the only switch that
  prevents it is not public.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R80 cfnetwork/library: what CFNetwork is, what it links and exports and which classes it owns
- Needed by: CFNetwork, stage A5 (the library's layout, link order and headers).
- Spec: `Docs/spec/Foundation.md` (who owns which class); a CFNetwork spec does not exist yet.
- Probe: `Tests/probes/cfnetwork/library`
- Asks: `id` (install name and versions); `link` and `link-count` (every linked library of
  CFNetwork, Foundation and CoreServices with its kind: plain, weak, upward, delayed, re-export);
  `export`, `export-count` and `export-total` (each exported name, its language and whether a
  public header names it); `reexport` and `reexport-count` (each name of CFNetwork that Foundation
  re-exports one by one, and the name it points to if that differs); `tbd` and `tbd-only`
  (against the SDK); `class`, `class-protocols`
  and `class-count` (each class, its superclass and size, public or private); `class-image`
  (which library owns `NSURL`, `NSStream`, `NSURLHandle` and others).
- Run: `Tests/probes/run.sh cfnetwork/library`. It needs no password and no network.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R81 cfnetwork/bridge: which CF networking types are toll-free bridged and how the objects compare, copy and print
- Needed by: CFNetwork, stage A5 (object model of the CF and NS halves).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/cfnetwork/bridge`
- Asks: `object` and `type` (the concrete class and CF type of each object); `cf-type-id`,
  `cf-kind` and `cf-bridge` (whether a CF type answers as an NS class or the reverse); `copy`,
  `cf-copy`, `copy-independent`, `host`, `session-configuration`, `equal` (equality and hash
  when one property differs); `archive`; `description` (without addresses).
- Run: `Tests/probes/run.sh cfnetwork/bridge`. It needs no password and no network.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R82 cfnetwork/objects: requests, responses, cookies, caches, configurations and CFHTTPMessage without a connection
- Needed by: CFNetwork, stage A5 (value types and parsers).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/cfnetwork/objects`
- Asks: `request`, `method` and `header-*` (defaults, names, bad names and values, merging);
  `content-length`, `content-type`, `status-code`, `status-text`, `filename` and `filename-url`
  (what a response makes of its headers); `cookie-parse`, `cookie-create`, `cookie-request` and
  `storage-*` (attributes, dates, limits, domains, paths, order, policies); `cache-*` (keys, the
  size limit, removal); `configuration` (defaults of the ephemeral and the default
  configuration, never the contents of its stores), `configuration-stores`; `response-keys`,
  `response-lookup` and `plain-response`; `cookie-properties`, `cookie-header-key` and
  `storage`; `message-*` (CFHTTPMessage with whole, split and malformed input).
- Run: `Tests/probes/run.sh cfnetwork/objects`. It uses only stores it makes in memory and
  reads no shared cookie, cache or credential store.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R83 cfnetwork/loading: how NSURLSession and CFReadStream behave against a small server
- Needed by: CFNetwork, stage A5 (HTTP/1.1 loader, redirects, cookies, cache,
  authentication, WebSocket, errors).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/cfnetwork/loading`
- Asks, each for the classic loader (the default) and the modern one (`usesClassicLoadingMode`
  off): `head` (request heads, reserved and invalid fields, uploads); `connection` (reuse, stale
  connections, limits); `redirect`; `cookie`; `cache` (freshness, revalidation, policies,
  statuses); `framing` (lengths, chunks, bad status lines and headers, early responses,
  `Expect`, header sizes); `encoding`; `auth`; `error` (timeouts, cancel, bad addresses);
  `resume`; `protocol` (`NSURLProtocol`); `websocket` and `websocket-frame`; `tls-hello` and
  `tls-extension` (the first TLS message; no certificate, no keychain); `tls`; `delegate-order`,
  `delegate-queue`, `delegate-completion`, `disposition`, `task`, `after-invalid`,
  `protocol-calls` and `program`; `stream-request`, `stream-auth` and `stream-auth-apply`
  (`CFReadStream`); `logged` in a line is what the program wrote to standard error; `language`.
  A modern line equal to the classic line is not printed; `modern-same` counts them.
- Run: `Tests/probes/run.sh cfnetwork/loading`. It takes about 70 seconds for each
  architecture, listens only on 127.0.0.1 and sends nothing to any other address.
- State: observed in `results/20261230T184848Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim (Rosetta only).

### R84 foundation/linked: what a program has that links CoreFoundation alone
- Needed by: CoreFoundation's upward link to Foundation and the superclasses of its classes.
- Spec: `Docs/spec/Foundation.md` (superclasses and the CoreFoundation bridge), ADR-327.
- Probe: `Tests/probes/foundation/linked`
- Asks: `foundation` (whether Foundation is there, in an initializer and in `main`); `object`
  (the class and superclasses of a string, a number, a Boolean, an error, a null, an array and a
  date that CoreFoundation makes); `message` (`hasPrefix:`, and `hasPrefix:` and `hasSuffix:`
  with an empty string); `link` (each library CoreFoundation links, and how).
- Run: `Tests/probes/run.sh foundation/linked`. It needs no password.
- State: the string, the number and the links are observed in
  `results/20261231-25D125-typed.txt`, macOS 26.3 (25D125), arm64. Open: the rest, the same on
  26.5, and every x86_64 claim.

### R90 windowserver/observe: a press held perfectly still for two seconds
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

### R91 windowserver/observe: the pointer's picture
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

### R92 windowserver/observe: menus and sheets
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

### R93 windowserver/observe: a key held while the active program changes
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

### R94 windowserver/observe: what a program can observe about secure keyboard entry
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

### R130 iokit/hid-events: which HID events there are and where their fields are
- Needed by: IOHIDFamily (ADR-622). The release that macOS 26.5 is built from does not have
  the headers of the events, and the last one that has them is older than the code.
- Spec: `Docs/spec/iohid.md`
- Probe: `Tests/probes/iokit/hid-events`
- Asks: `function` (which of IOKit's functions there are); `event` (the type numbers, their
  names and the length of the serialized event); `bytes` (a new event); `field` (the bytes
  that change when one field is set to 1, to all ones and to the real number 1.0).
- Run: `Tests/probes/run.sh iokit/hid-events`. It creates events in memory and sends none.
- State: observed in `results/20261231T105334Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`; under Rosetta the lines are the same. Open: the same on 26.5.

### R131 iokit/hid-registry: the classes and property names of input and USB devices
- Needed by: IOHIDFamily (ADR-622), whose private property keys have no published spelling, and
  the USB classes (step 3 of the input work), whose names programs see.
- Spec: `Docs/spec/iohid.md`
- Probe: `Tests/probes/iokit/hid-registry`
- Asks: `class` and `found` (the bundle and the superclasses of a class); `access` (what
  `IOHIDCheckAccess` says of a program that was granted nothing); `match` and `stack` (which
  classes stand below which); `property` (names and types of the properties).
- Run: `Tests/probes/run.sh iokit/hid-registry`. Connect a USB keyboard or mouse first if there
  is one. It opens no device and asks for no permission. It prints no serial number, address,
  location or product name, and of the drivers of other companies only how many there are.
- State: observed in `results/20261231T105334Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and the classes and properties of a
  USB keyboard or mouse, because none was connected.

### R150 security/crypto: what RSA in Security does with digests of another length and with no message
- Needed by: Security S3 and S7.
- Spec: `Docs/spec/Security.md`, ADR-644 and ADR-645.
- Probe: `Tests/probes/security/crypto`
- Asks: `digest-length` (the padded block inside signatures of digests of five lengths, PKCS #1
  v1.5 and PSS), `rejection` (whether a PKCS #1 v1.5 ciphertext without a message gives an error
  or a made-up message, whether twice the same, and which).
- State: open

### R151 security/crypto: the OpenPGP session keys that `_SecKeyCopyWrapKey` writes
- Needed by: Security S7.
- Spec: `Docs/spec/Security.md`, ADR-643.
- Probe: `Tests/probes/security/crypto`
- Asks: `pgp-names`, `pgp-wrap` (P-256 and P-521, eleven lengths; the keys are test vectors, so the
  padding inside can be read afterwards).
- State: open

### R152 security/crypto: which SEC 1 files make a key
- Needed by: Security S7.
- Spec: `Docs/spec/Security.md`, ADR-642.
- Probe: `Tests/probes/security/crypto`
- Asks: `sec1-names`, `sec1` (15 files: whole, without the point or the curve, with another point,
  another version, a long length, a short number and others).
- State: open

### R153 security/crypto: RSA keys above 4096 bits
- Needed by: Security S3 and S7.
- Spec: `Docs/spec/Security.md`, ADR-646 and ADR-648.
- Probe: `Tests/probes/security/crypto`
- Asks: `long-key` and `long-sign` (4097 and 8192 bits), `long-random` (five sizes up to 8208; this
  part may take some minutes).
- State: open

### R154 security/crypto: what CommonCrypto's old GCM calls answer to a wrong length or order
- Needed by: CommonCrypto.
- Spec: `Docs/spec/commoncrypto.md`, ADR-647.
- Probe: `Tests/probes/security/crypto`
- Asks: `gcm-final` (`CCCryptorGCMFinal` with seven tag lengths from 0 to 32, both directions: the
  result and what is in the buffer), `gcm-order` (associated data, text and tag before the IV, and
  associated data after the text).
- State: open

### R260 security/codesign: the flags of a program of the system and of a program signed ad hoc
- Needed by: the code signing policy (`Kernel/Extensions/Image4`), ADR-790.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md` section 2.
- Probe: `Tests/probes/security/codesign` (`Tests/probes/run.sh security/codesign`, as a user and
  again with `sudo`)
- Asks: `self-flags`, `launchd-flags`, `system-program-flags` (`csops` with `CS_OPS_STATUS`).
- State: open

### R261 security/codesign: what a program of the system sees of the dyld variables
- Needed by: `Libraries/libamfi`, ADR-794.
- Spec: `Docs/spec/libamfi.md`.
- Probe: `Tests/probes/security/codesign` (`Tests/probes/run.sh security/codesign`)
- Asks: `system-program-variables` (`/usr/bin/env` started with `DYLD_INSERT_LIBRARIES`: its exit
  status and whether the variable is still in its environment).
- State: open

### R262 security/codesign: task ports, a process's own validity, and MAP_JIT
- Needed by: the code signing policy, ADR-792 and ADR-795.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md` sections 3 and 6.
- Probe: `Tests/probes/security/codesign` (`Tests/probes/run.sh security/codesign`, as a user and
  again with `sudo`)
- Asks: `task-for-pid-system-program` (`task_for_pid` of `/bin/sleep`), `mark-invalid` (a child
  that calls `csops` with `CS_OPS_MARKINVALID`: how it ends), `map-jit` (`mmap` with `MAP_JIT`
  in a program without the entitlement).
- State: open

### R263 security/local-code: the flags and the memory of a program only its author signed
- Needed by: ADR-800 (the kinds of code, point 1).
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: `Tests/probes/security/local-code` (`Tests/probes/run.sh security/local-code`, as an
  ordinary user; no password, no setting changed). The Mac is Apple silicon, so the x86_64
  lines come from Rosetta and are marked so where they are used.
- Asks, for a copy as the linker wrote it (`linker`), one signed ad hoc (`adhoc`), one signed ad
  hoc with the runtime flag (`runtime`) and one with its signature removed (`unsigned`):
  `flags` (`csops` with `CS_OPS_STATUS`), `mmap-rwx`, `mmap-jit`, `mprotect-x`, `write-text`
  (its own code made writable, written, made executable, run: the last line says how far it
  came), and for each `.end` how the copy ended. On arm64 the unsigned copy is started once.
  For `adhoc` and `runtime` also `exception.*`, each for a bad access and a port the program
  sets with `task_set_exception_ports` (`.set`: what the call answered, plain and, if that was
  refused, with `EXCEPTION_IDENTITY_PROTECTED`; `.hand-on`: whether the port could be handed to
  a child): `on-itself`, `other-holds` (set by the one that faults, the
  receive right in its parent), `before-fork` (set by the parent, the child faults),
  `before-exec` (set, then exec of the same copy, which faults): whether the message arrived.
- Leaves: nothing in its work directory. A copy that macOS ends may leave a crash report in
  `~/Library/Logs/DiagnosticReports`; there are few such copies.
- State: open

### R264 security/local-code: entitlement keys of a program signed ad hoc
- Needed by: ADR-800 (points 6 and 7). No copy asks for a sandbox: it would leave a container
  directory in the user's Library, so point 3 is not asked of the Mac.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: the same run, the lines that start with `key-`.
- Asks, for a copy signed ad hoc with one key each (`com.apple.security.cs.allow-jit`,
  `com.apple.security.get-task-allow`, `com.apple.security.cs.disable-library-validation`,
  `com.apple.private.security.no-sandbox`, the made-up
  `com.apple.private.graphyx-probe`, `task_for_pid-allow`, `org.graphyx.probe.key`): `.codesign`
  (whether codesign(1) signed it), `.flags`, `.entitlements` (the length of what `csops` with
  `CS_OPS_ENTITLEMENTS_BLOB` hands out and whether the key is in it), `.end` (started or not,
  status, signal); and `key-jit.runtime.mmap-jit` (MAP_JIT under the runtime flag with the key).
- State: open

### R265 security/local-code: libraries, a set-user-ID copy and scripts
- Needed by: ADR-800 (points 2, 4 and 5).
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: the same run, the lines `*.dlopen-*`, `*.dyld-insert`, `setuid-self.*`, `setgid.*` and `script.*`. It
  compiles a one-line library with the Mac's clang.
- Asks: `dlopen-adhoc` and `dlopen-unsigned` from the `adhoc` and the `runtime` copy (opened or
  not, the flags after, how the copy ended); `dyld-insert` (whether `DYLD_INSERT_LIBRARIES`
  brought the library in); `setuid-self.dyld-insert` (mode 4700, owner the user who runs the
  probe: the kernel changes no identity, so it shows only whether the bit alone matters) and
  `setgid.dyld-insert` (mode 2700 in another group of the same user, where the group does
  change: `issetugid`, the IDs, the variable); both are for the owner alone and are removed as
  soon as they have answered, also after a signal; `script.adhoc-interpreter` and
  `script.interpreter-without-x`.
- State: open

### R266 security/local-code: whether the name of an entitlement key or its value stops the program
- Needed by: ADR-800 (the entitlements of such a program).
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: `Tests/probes/security/local-code` (the same run as R263; about ten more copies that
  macOS may end, each with a crash report)
- Asks: `value-*.flags`, for a copy signed ad hoc with one key: an invented key that is false or
  an empty string, the application identifier under both names (one also empty), the keychain
  groups, the team, an invented `com.apple.security` key, the application groups, and the four
  documented `com.apple.security.cs` keys that R264 does not ask.
- State: open

### R267 security/local-code: who receives the exception message of another program
- Needed by: ADR-799, ADR-800.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: `Tests/probes/security/local-code` (the same run as R263)
- Asks: `*.exception-of-*`, for a port set before exec of another program (`before-exec`) and one
  given to `posix_spawn` (`at-spawn`): from ad hoc to ad hoc, to one with the runtime flag, and
  between two with the runtime flag. `still-there=1` with `delivered=0` means that the program
  had not ended after two seconds; the lines of R263 now say it too.
- State: open

### R268 security/local-code: code made while it runs, and a page changed after signing
- Needed by: ADR-791, ADR-800.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: `Tests/probes/security/local-code` (the same run as R263)
- Asks: `adhoc.run-made` and `runtime.run-made` (memory written, then made executable with
  `mprotect`, then called), `changed.page` (a function whose page was changed in the file after it
  was signed ad hoc: whether it runs, and the flags after).
- State: open

### R269 security/local-code: entitlements in XML only, in DER only, and in two forms that differ
- Needed by: ADR-800.
- Spec: `Docs/design/CODESIGN-ENFORCEMENT.md`.
- Probe: `Tests/probes/security/local-code` (the same run as R263)
- Asks: `form-*` (ad hoc programs that the probe signs itself): whether each starts, its flags, and
  the entitlements the kernel hands out. `form-none` and `form-both` are as `codesign` makes them;
  `form-xml` and `form-der` have one form, with a key anyone may sign with; the `-other` ones have
  a key that is not; in the `form-differ-*` ones the two forms name other keys or values.
- State: open

### R270 iokit/chosen-properties: the names and sizes of the properties under /chosen
- Needed by: the verified boot chain, stage 4.
- Spec: `Docs/design/BOOT-TRUST.md` section 8.
- Probe: `Tests/probes/iokit/chosen-properties`
- Asks: `chosen`, `asmb`, `boot-policy`, `manifest-properties` (for each node: whether it is there,
  and for each property its name, type and length; no value is printed). Wanted from one Apple
  silicon Mac and, if one is at hand, one Intel Mac.
- State: open

### R370 appkit/classes: AppKit's image, the classes it defines, and who owns the classes its headers declare
- Needed by: S25 AppKit, every phase (`Docs/spec/AppKit.md`, "What Apple ships"; ADR-990).
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/classes`
- Asks: `image` (the path AppKit's classes are loaded from, with its version letter), `owner`
  (the image of 31 classes that AppKit's headers declare and another library may define),
  `class` (each class of AppKit's image whose name has no leading underscore: superclass, the
  superclass's image, instance size), `class-count`, `loaded` (the system libraries in a
  process that uses AppKit). Names from the runtime's public functions only.
- State: observed in `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt` (macOS 26.3; 26.5 open)

### R371 appkit/metrics: the geometry of standard controls and the fonts they choose
- Needed by: S25 AppKit, phase A4 (`Docs/spec/AppKit.md`, "The look"; ADR-992, ADR-1001).
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/metrics`
- Asks: for each control size, `control` (intrinsic and fitting size, alignment rectangle
  insets, baselines of 11 button styles, checkbox, radio, label, text, secure, search and combo
  fields, date picker, colour well, level indicator, stepper, switch, sliders, pop-up and
  pull-down buttons, a segmented control, progress indicators), `fit`, `cell` (drawing, title
  and image rectangles), `width` (five titles of different length: the text's width beside the
  widths of a push button, checkbox, label, pop-up and one segment; added after the first run),
  `font` (point size and line metrics of the fonts the system chooses;
  no face name, no glyph), `text-style`, `font-size`, `scroller`. Nothing is drawn.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures), and on 26.3 in
  `results/20270101T193152Z-Mac15,6-25D125-disk.txt`.

### R372 appkit/colors: the system colours as numbers, for each appearance
- Needed by: S25 AppKit, phases A1 and A4 (`Docs/spec/AppKit.md`, "The look"; ADR-992).
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/colors`
- Asks: `setting` (which accent is chosen on the Mac that ran it; `accent-set`, whether one is
  set at all, was added after the first run), `system` (sRGB components of
  57 colours of `NSColor` and the alternating row colours, under aqua, dark aqua and their
  high-contrast forms), `derived` (the accent colour's highlight, shadow, pressed, deep
  pressed, disabled and rollover forms).
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures), and on 26.3 in
  `results/20270101T193152Z-Mac15,6-25D125-disk.txt`.

### R373 appkit/frames: window frames, title bar buttons, levels and screens
- Needed by: S25 AppKit, phases A1 and A3 (`Docs/spec/AppKit.md`, "Windows and screens").
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/frames`
- Asks: `frame` (what eight style masks add on each side of the content, and the least width
  for a title), `window` (frame, layout rectangle, content view, least sizes, shadow, whether it
  can be key or main, level), `button` (the standard buttons' rectangles in the window),
  `cascade`, `level` (the numbers of the public levels), `screen` (frame, visible frame, scale,
  safe area), `menu-bar` (the status bar's thickness). No window is ordered in.
- State: observed in `Tests/probes/results/20270101T193152Z-Mac15,6-25D125-disk.txt` (macOS 26.3; 26.5 open)

### R374 appkit/menus: the geometry of menus, from the sizes they ask for
- Needed by: S25 AppKit, phase A5 (`Docs/spec/AppKit.md`, "Menus"; ADR-998, ADR-1001).
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/menus`
- Asks: `height` (the size of a menu with no item, with one to eight equal items, with one and
  two separators, a separator alone, a section header: item and separator heights and the
  padding follow by difference), `width` (titles of four lengths beside the text's own width;
  what a key equivalent with one and with all modifiers, a submenu, a state mark, no state
  column, three indentation levels, images of 16 and 32 points and a minimum width add),
  `font`, `bar` (the menu bar's height asked of a loose menu, of the same menu as this
  program's main menu, and as what the main screen keeps free at its top; the status bar's
  thickness), `pop-up` (a pop-up button's menu for each control size). No menu is opened.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures).

### R375 appkit/render: the drawn edge, corner radius and fill colours of standard controls
- Needed by: S25 AppKit, phase A4 (`Docs/spec/AppKit.md`, "The look"; ADR-992, ADR-1001).
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/render`
- Asks: for aqua, dark aqua and their high-contrast forms, and for 21 controls and states (push
  button plain, highlighted, disabled, default and with an accent bezel; other button styles;
  checkbox, radio, text field, pop-up, segmented, slider, switch, progress bar, stepper, box):
  `drawn` (the drawing path used, the scale, the share of pixels that are not transparent),
  `hash` (SHA-256 of the pixels), `edge` (the drawn box against the frame), `corner` (the radius
  fitted to the top left corner, with its error), `colour` (sRGB at seven fixed places);
  `accent` (the accent colour and two controls in a process started with each accent number in
  its own argument domain). The control is drawn into a bitmap in memory, with empty titles, in
  a window that is never ordered in: no picture, no pixel and no file leaves the process, no
  screen is captured and no setting is changed.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures), but for the accent setting -1
  (graphite): its argument was not taken. Changed after that run; open for that one value.

### R376 appkit/fontbridge: the class of a CTFont before and after AppKit is loaded, and of NSFont's objects
- Needed by: S25 AppKit phase A2 and CoreText (`Docs/spec/AppKit.md`, "Drawing"; ADR-1005; the
  bridge between `NSFont` and `CTFont`).
- Spec: `Docs/spec/AppKit.md`, `Docs/spec/CoreText.md`
- Probe: `Tests/probes/appkit/fontbridge`
- Asks: `image` (whether AppKit, UIFoundation and CoreText are loaded, before and after the probe
  loads AppKit), `type-id`, `class` (the class chain with images, the type ID, and whether it is
  an `NSFont` or `NSFontDescriptor`, of a `CTFont`, a `CTFontDescriptor` and a UI font made
  before the load, of the same objects after it, of ones made after it, and of `NSFont`'s own
  system and named fonts and a descriptor), `cast` (CoreText's calls on an `NSFont`), `size`,
  `subclass` (asked for by CoreText: a subclass of `NSFont` made in the probe whose `pointSize`
  and `ascender` answer 77.25 and 33.5; its class chain, and what `CTFontGetSize` and
  `CTFontGetAscent` return for it, and `CTFontGetGlyphsForCharacters` and
  `CTFontCopyPostScriptName` since the second version, with the count of calls each override saw, each in a process
  of its own with that process's exit status and signal).
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures) up to `systemFontOfSize:`, which ends the
  program when CoreText made a font before AppKit was loaded. `NSFont` and `cast` are now asked in
  a child that loads AppKit first (`appkit-first`): open.

### R377 appkit/imports: the AppKit names that installed programs import, and what AppKit re-exports
- Needed by: S25 AppKit, the order of classes in every phase (`Docs/spec/AppKit.md`, "Phases";
  `Docs/spec/census/appkit-demand.md`; ADR-991, ADR-997, ADR-1005).
- Spec: `Docs/spec/census/appkit-demand.md`, `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/imports`
- Asks: `appkit`, `link` and `link-count` (the libraries AppKit's loaded image links, and which
  it re-exports, from its load commands by public dyld calls), `handed-on` (which loaded
  image re-exports `UIFoundation`, `CoreAutoLayout` and `CollectionViewCore`; added after the
  first run), `tool` (whether the Mac has
  `nm`), `scanned` (how many programs under `/Applications` and `/System/Applications` were
  read and how many import from AppKit), `class` and `symbol` (each imported name with the
  number of programs that import it, most used first), `total`. It reads each program's own
  list of undefined symbols through the Mac's `nm` and names no program and no path. It may run
  for some minutes.
- Run: `Tests/probes/run.sh appkit/imports`
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures).

### R378 appkit/exceptions: what an application does with an exception raised inside its event loop
- Needed by: S25 AppKit, phase A1 (`Docs/spec/AppKit.md`, "Application and the event loop";
  ADR-1006), and QuartzCore's commit observer.
- Spec: `Docs/spec/AppKit.md`
- Probe: `Tests/probes/appkit/exceptions`
- Asks: for an exception raised from `sendEvent:`, a timer, a repeating timer, a delayed
  perform, an action, a view's `layout`, a block on the main queue and a run loop observer,
  each in a process of its own, once as the Mac is set and once with
  `NSApplicationCrashOnExceptions` as YES in the child's own arguments (nothing is written to
  any defaults file): `start` (the `NSApplicationCrashOnExceptions` setting),
  `report` (whether `reportException:` was called), `case` (whether the loop went on, and
  whether the raising timer, layout or observer was called again), `child` (exit status and
  signal). The layout case orders in one borderless, fully transparent window of 120 by 80
  points for a second; nothing else is shown and no setting is changed. It needs a session
  with a window server and takes about half a minute; a child ends by itself after eight
  seconds. A child takes its own fatal signals, so no crash report is expected; eighteen at
  the very most.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, both
  architectures). The case `layout-control` (the same
  window and pass, nothing raised) was added after that run: open.

### R379 appkit/layoutlink: how Foundation and CoreAutoLayout name each other, and when the second is loaded
- Needed by: S25 AppKit phase A7 and Foundation, which hands out the layout classes (ADR-1005).
- Spec: `Docs/spec/AppKit.md`, `Docs/spec/Foundation.md`
- Probe: `Tests/probes/appkit/layoutlink`
- Asks: in a program that links Foundation alone: `loaded` (whether `CoreAutoLayout`, `UIFoundation`
  and AppKit are loaded in `main`, after the classes are asked for by name, and after their symbols
  are looked up), `link` and `link-count` (the kind and flags of the load command by which
  Foundation names `CoreAutoLayout`, and the other way), `class` (the image of the three layout
  classes), `symbol` (whether Foundation gives their symbols). Nothing is shown or changed.
- State: open

### R350 quartzcore/census: what QuartzCore exports, and which classes it has
- Needed by: S24 Core Animation, phase 1 (`Docs/spec/QuartzCore.md`, "Census"): the export
  list of the framework's stub, and the class table.
- Spec: `Docs/spec/QuartzCore.md`, "Census" (marked not measured).
- Probe: `Tests/probes/quartzcore/census`.
- Asks: `link` and `link-count` (the libraries it links); `export` and `export-count` (every
  exported name); `class` and `class-count` (the classes its image registers, with
  superclasses); `public-class` (image and instance size of each documented class);
  `constant` (the text of every public string constant).
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R351 quartzcore/values: defaults, transform bits, key paths and hit testing
- Needed by: S24 Core Animation, phase 1: the expected values of the host suites
  `quartzcore_transform` and `quartzcore_model`.
- Spec: `Docs/spec/QuartzCore.md`, claims 11, 18, 20, 22, 23 and 27 (`pending-probe`).
- Probe: `Tests/probes/quartzcore/values` (opens no window).
- Asks: `default` (every property of a new layer, of each animation class and of a
  transaction); `timing-function` (control points of the five named functions);
  `transform` (each entry of what the `CATransform3D` functions give, as hexadecimal
  doubles); `key-path` and `key-path-transform` (reading and setting fields of points,
  sizes, rectangles and transforms); `frame`; `hit-test`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R352 quartzcore/animation: implicit actions
- Needed by: S24 Core Animation, phase 1 (`Docs/spec/QuartzCore.md`, "Actions and implicit
  animation").
- Spec: `Docs/spec/QuartzCore.md`, claims 4, 30 and 31 (`pending-probe`).
- Probe: `Tests/probes/quartzcore/animation` (opens one small window of its own).
- Asks: `implicit` (the action for each key, in a window and outside, its class, key path,
  values, fill mode and timing function; the search order with a delegate, `actions` and
  `style`); `keys` (the order of `animationKeys`, and whether an added animation can be
  changed); `default-duration`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R353 quartzcore/animation: time, and the curve of a timing function
- Needed by: S24 Core Animation, phase 1: the expected values of `quartzcore_timing`.
- Spec: `Docs/spec/QuartzCore.md`, claims 5, 8 and 13 (`pending-probe`); ADR-963.
- Probe: `Tests/probes/quartzcore/animation`.
- Asks: `timing` (a ramp from 0 to 1 read at 18 times for each fill mode, for repeats,
  autoreverse, `timeOffset`, speeds 2, 0.5, 0 and -1, groups, additive and cumulative);
  `timing-function-values` (17 inputs for each named function and seven others);
  `basic` (the seven ways to give from, to and by); `begin-time`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R354 quartzcore/animation: how each type of value is mixed
- Needed by: S24 Core Animation, phase 1: `quartzcore_animation`; ADR-964 for transforms.
- Spec: `Docs/spec/QuartzCore.md`, claims 35, 38 and 39 (`pending-probe`).
- Probe: `Tests/probes/quartzcore/animation`.
- Asks: `interpolate` (colors of different alpha and color space, transforms a quarter, half,
  three quarters and a full turn apart, with scale, mirror, shear and perspective, rectangles,
  points, paths, `contents`, booleans, strings, a key of the program's own); `keyframe`
  (each calculation mode for numbers, points and a path, with key times, segment timing
  functions, tension, continuity and bias, rotation modes, and the value functions).
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R355 quartzcore/animation: springs
- Needed by: S24 Core Animation, phase 1: `quartzcore_animation`.
- Spec: `Docs/spec/QuartzCore.md`, claim 36 (`pending-probe`).
- Probe: `Tests/probes/quartzcore/animation`.
- Asks: `spring` (`settlingDuration` for 14 sets of mass, stiffness, damping and velocity;
  the curve of each at 33 times; whether a duration cuts or stretches the curve; what a
  perceptual duration and a bounce give as mass, stiffness and damping).
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R356 quartzcore/animation: presentation layers, delegates and completion blocks
- Needed by: S24 Core Animation, phases 1 and 2 (`Docs/spec/QuartzCore.md`, "The three
  trees", "Transactions").
- Spec: `Docs/spec/QuartzCore.md`, claims 25, 32, 44 and 45 (`pending-probe`).
- Probe: `Tests/probes/quartzcore/animation`.
- Asks: `presentation` (for a layer in no window, before and after a commit; the same
  object twice or not); `delegate` (thread and time of did-start and did-stop, and
  `finished` for a removed animation); `completion` (nested transactions, an animation
  removed early, a block set twice, a commit from a second thread); `transaction-values`
  (what a nested transaction reads, and what is left after a commit).
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R357 quartzcore/speed: the program's side of Core Animation on a Mac
- Needed by: S24 Core Animation, the goals of `Docs/spec/QuartzCore.md`, "Performance".
- Spec: `Docs/spec/QuartzCore.md`, "Performance" (marked not measured).
- Probe: `Tests/probes/quartzcore/speed` (opens one small window of its own).
- Asks: `speed` lines, least, median, 95th percentile and worst of 30 runs over 1,000
  layers: making a layer, setting a property with and without an implicit animation,
  reading one, adding an animation, a presentation layer, a hit test, and whole commits.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 and x86_64 under Rosetta.

### R358 quartzcore/rules: when an overdamped spring rests
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claim 36, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `spring-rest` (the settling time of springs made from 8 durations and 20 bounces from -0.9 to
  0.9, and of 4 stiffnesses with 12 damping ratios, with overdamping allowed and not, some with a
  velocity); `spring-curve` (the value at the 8 tenths of a second before that time and 2 after).
- State: open.

### R359 quartzcore/rules: angles and mirrors
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claims 23 and 39, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `angles` (the three angles and scales read from turns by 18 angles about 9 axes, and from 6
  turns about x, y and z); `mirrors` (the identity and 8 mirrored matrices mixed, also turned).
- State: open.

### R360 quartzcore/rules: limits of key frames
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claim 35, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `path-length` (a paced walk that tells the length of a cubic of 4 sizes and 12 bends);
  `path-steps` (65 places along one cubic); `key-time` (values at 16 distances around a key time,
  for two durations and two sizes of value).
- State: open.

### R361 quartzcore/rules: short axes and frames of turned layers
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claims 18 and 19, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `short-axis` (`CATransform3DMakeRotation` about axes of length 1e-12 to 0.5); `turned-frame`
  (`setFrame:` for 5 anchor points and 5 turns, also scaled).
- State: open.

### R362 quartzcore/rules: actions outside a window and of the tree
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claims 28 and 30, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `asked` (which of the layer, its delegate and its class are asked for which event when a
  property, the sublayers or the mask change, in a window and in none); `alone` (whether an
  animation of a layer in no window begins, ends and runs its completion block).
- State: open.

### R363 quartzcore/rules: other threads and exceptions during layout
- Needed by: S24 Core Animation (`Docs/spec/QuartzCore.md`, claim 46, marked not measured).
- Probe: `Tests/probes/quartzcore/rules` (opens one small window of its own).
- Asks: `asked` (whether another thread can change a layer while `layoutSublayers` or `display`
  runs); `layout-throws` (who gets an exception from `layoutSublayers`, and what is laid out after
  it).
- State: open.
### R300 coregraphics/library: what CoreGraphics links and exports, which headers it has and which image owns a function
- Needed by: CoreGraphics, all phases; the export list (`Docs/spec/CoreGraphics-exports.md`) and ADR-891.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/library`
- Asks: `library`, `link`, `dependency` (install name, versions, linked libraries and what they
  re-export); `owner` (the image of sixteen public functions, among them displays, windows,
  events and the two image file functions); `sdk`, `header`, `type-home` (which header defines
  the base types); `export`, `export-count`, `export-total`, `private-family`, `swift-count`,
  `not-in-stub`, `stub-only`. It needs the command line tools for the SDK.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R301 coregraphics/types: layouts, enum values, constants and how the objects behave as Core Foundation types
- Needed by: CoreGraphics, phase 1, before the headers merge (ADR-310).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/types`
- Asks: `layout`, `enum`, `constant`, `type-id`, `description`, `equal-hash`, `retain`, `null`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R302 coregraphics/geometry: what every rectangle and transform function answers, also for NaN, infinity and null
- Needed by: CoreGraphics, phase 1.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/geometry`
- Asks: `make`; `rect-get`, `rect-standardize`, `rect-is`, `rect-integral`, `rect-inset`,
  `rect-offset`, `rect-union`, `rect-intersection`, `rect-intersects`, `rect-contains-rect`,
  `rect-equal`, `rect-contains-point`, `rect-divide`; `point-equal`, `size-equal`;
  `dictionary`; `transform-make`, `transform-op`, `transform-invert`, `transform-is`,
  `transform-apply`, `transform-decompose`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R303 coregraphics/path: the elements that every path function makes, boxes, hit tests and copies
- Needed by: CoreGraphics, phase 1.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/path`
- Asks: `build`, `arc`, `transform`, `box`, `is-rect`, `contains`, `equal`, `copy`, `dash`,
  `stroke`, `flatten`, `nan`, `current`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R304 coregraphics/color: colour spaces, converted values and what an 8-bit context stores for a colour
- Needed by: CoreGraphics, phase 1 and phase 6 (ADR-898).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/color`
- Asks: `space-made`, `space`, `space-flags`, `space-icc` (a length, never the bytes); `color`;
  `match`; `ramp`; `draw8`; `intent`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R305 coregraphics/bitmap: which pixel formats a bitmap context accepts and how it lays them out
- Needed by: CoreGraphics, phase 1 and phase 5.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/bitmap`
- Asks: `format`, `format-count`, `row`, `row-given`, `size`, `initial`, `getters`, `defaults`,
  `image`, `orientation`, `with-data`, `pixel-formats`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R306 coregraphics/fill: the coverage of filled shapes, pixel by pixel
- Needed by: CoreGraphics, phase 1 (ADR-894).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/fill`
- Asks: `sweep-x`, `sweep-y`, `sweep-fine`, `sweep-width`, `diagonal`, `overlap`, `rule`,
  `aliased`, `circle`, `tiny`, `alpha`, `quantize`, `clear`, `ctm`, `mode`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R307 coregraphics/stroke: the pixels of strokes: caps, joins, dashes, thin lines and degenerate subpaths
- Needed by: CoreGraphics, phase 1 (ADR-897).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/stroke`
- Asks: `line`, `cap`, `join`, `closed`, `degenerate`, `dash`, `scale`, `curve`, `rect`,
  `segments`, `replace`, `alpha`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R308 coregraphics/blend: the arithmetic of source-over and of every blend mode
- Needed by: CoreGraphics, phases 1 and 4 (ADR-895).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/blend`
- Asks: `over-gray`, `over-rgba`, `over-table`, `mode`, `mode-gray`, `space`, `deep`,
  `global-alpha`, `cover-alpha`, `copy-clear`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R309 coregraphics/clip: the edges of clips, how clips combine, and clip masks
- Needed by: CoreGraphics, phases 1 and 5 (ADR-896).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/clip`
- Asks: `rect`, `product`, `path`, `rects`, `nest`, `box`, `empty`, `mask`, `mask-alpha`, `ctm`.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2, and in
  `results/20270101T203131Z-Mac15,6-26C91-disk.txt`, macOS 27.3.1

### R310 coregraphics/gstate: what the graphics state holds and what painting does to the path
- Needed by: CoreGraphics, phase 1.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/gstate`
- Asks: `ctm`, `save`, `path`, `no-point`, `fill-empty`, `colors`, `alpha`, `flush`, `type`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R311 coregraphics/image: which images can be made and the pixels that drawing them stores
- Needed by: CoreGraphics, phases 1 and 5.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/image`
- Asks: `create`, `create-count`, `provider-short`, `draw-exact`, `decode`, `mask`, `crop`, `copy`,
  `scale-up`, `scale-down`, `subpixel`, `edge`, `rotate`, `alpha`, `tiled`, `colorspace`,
  `from-context`, `getters`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R312 coregraphics/data: when data providers and consumers call their callbacks
- Needed by: CoreGraphics, phase 1.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/data`
- Asks: `sequential`, `direct`, `with-data`, `cfdata`, `file`, `info`, `consumer`, `typeid`.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R313 coregraphics/hairline: strokes at most one pixel wide, and the stroke of a curve with a cusp or a loop
- Needed by: CoreGraphics, phase 1 (ADR-897).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/hairline`
- Asks: `width` (0.001 to 1.5), `slope`, `offset`, `ends`, `join`, `meet` (lines that share pixels,
  in one subpath, two subpaths and two strokes), `aliased`, `matrix`, `dash`, `curve`; `turn` (a flat
  line that meets a steep one), `parts` (one line or bend in 1 to 16 parts), `arc` (pieces of a circle
  through 45 degrees); `cusp` (the elements of CGPathCreateCopyByStrokingPath and the pixels, for
  curves that pass through a cusp).
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2

### R318 coregraphics/speed: how long Apple's software renderer takes for fixed scenes
- Needed by: CoreGraphics, the benchmark comparison (ADR-902).
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/speed`
- Asks: `machine`; `scene` (35 scenes, of which `pattern` and `pattern-turned` are new and open: best time, pixels and a checksum of the picture). Run it on
  an idle machine on mains power; the times differ from run to run.
- State: observed in `results/20270101T193152Z-Mac15,6-25D125-disk.txt`, macOS 26.3

### R319 coregraphics/gradient: how gradients and shadings become pixels
- Needed by: CoreGraphics, phase 2.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/gradient`
- Asks: `steps` (how finely the place is divided), `stops` (out of order, twice at one place, beyond 0
  to 1, alone), `ends` (the options, and ends between pixels), `alpha`, `space` and `colors` (what is
  mixed where), `circles` (two circles in 13 positions), `conic`, `matrix`, `state` (alpha, blend mode,
  clip), `function` (when a CGFunction is called and with what), `wrong` (arguments that are not valid).
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2

### R314 coregraphics/table: how large the table of a gradient is, and which space is generic
- Needed by: CoreGraphics, phase 2.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/table`
- Asks: `size` (how often a shading calls its function, for 14 lengths under 14 matrices), `again` (one
  shading drawn with several scales), `generic` (gradients without a colour space beside those in
  named ones).
- State: open

### R315 coregraphics/outline: what the probes `stroke` and `hairline` left open
- Needed by: CoreGraphics, phase 2.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/outline`
- Asks: `outline` (the elements of stroked curves that go from gentle to a cusp, a loop or a way back),
  `short` (lines shorter than a pixel), `points` (several points, and points beside lines), `fine`
  (dashes from 1/100 pixel to two).
- State: open

### R316 coregraphics/enlarge: how images are enlarged
- Needed by: CoreGraphics, phases 3 (masks) and 5.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/enlarge`
- Asks: `seen` (why the images of `coregraphics/image:scale-up` left nothing: size, format and data one at
  a time), `filter` (a pixel, an edge and a ramp by seven factors and every quality), `moved`, `direct`
  (an image whose provider only reads at a position).
- State: open

### R317 coregraphics/partial: pixels that a shape covers in part
- Needed by: CoreGraphics, phases 1 and 2.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/partial`
- Asks: `color` and `gradient` (16 coverages in five formats, three modes, over four destinations), `clear`
  (`CGContextClearRect` through a clip inside a pixel).
- State: open

### R320 coregraphics/pattern: how patterns become pixels
- Needed by: CoreGraphics, phase 3.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/pattern`
- Asks: `create` (steps, bounds and callbacks that are not valid), `space` and `color` (pattern spaces
  and the colours in them), `set` (spaces, patterns and numbers that do not belong together), `called`
  (how often the code of a cell runs, and in what context), `nested` (a pattern in a pattern),
  `matrix` (in which space cells and phase lie), `tiling` (the three tilings with steps that are not
  whole, moved cells, gaps and overlaps), `turned`, `stencil`, `painted` (alpha, blend modes, shapes),
  `formats` (gray and alpha alone).
- State: open

### R329 coregraphics/dashes: what one stroke with very many dashes paints, and how long it takes
- Needed by: CoreGraphics, phase 2.
- Spec: `Docs/spec/CoreGraphics.md`
- Probe: `Tests/probes/coregraphics/dashes`
- Asks: `stroke` with 10^5, 10^6 and 10^7 dashes: `fine` (each far below a pixel), `fine-round` (the
  same with round caps), `folded` (dashes of a pixel, all in the picture), `long` (a line that leaves
  the picture); `copy` (how many dashes a dashed copy has). Each case has its own process and 20
  seconds, and prints `out-of-time` when that is not enough; the whole probe takes at most 5
  minutes for each processor. Run it on an idle machine.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2

The ten `coretext` probes ask macOS about a small font of ours that `coretext/testfont.h` builds
in memory (ADR-945), so their numbers can be compared exactly. No table, outline or metric of an
Apple font is printed. All ten: `Tests/probes/run.sh coretext/library coretext/font coretext/outline
coretext/line coretext/typesetter coretext/frame coretext/descriptor coretext/cascade
coretext/manager coretext/speed`.

### R330 coretext/library: what CoreText exports, loads and which class a `CTFont` has
- Needed by: CoreText phase 1, AppKit (`NSFont`), ADR-930.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/library`
- Asks: `version`, `type`, `class` (the Objective-C class and CF type of one object of each kind), `image`
  (the font and text libraries that are loaded), `export` (every documented name, and the image that
  has it), `constant` (values of the exported constants).
- State: open

### R331 coretext/font: the numbers, names and traits `CTFont` gives for a font whose tables are known
- Needed by: CoreText phase 1 and ADR-934.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/font`
- Asks: `metrics`, `bounding-box`, `matrix`, `name`, `name-key`, `traits` (weight and width classes to
  trait values), `glyphs-for-characters`, `advance`, `bounding-rect`, `optical-bounds`,
  `vertical-translation`, `ligature-carets`, `tables`, `character-set`, `features`,
  `variation-axes`, `descriptor-from-data` (bytes that are no font), and copies of a font.
- State: open

### R332 coretext/outline: the shape of a glyph's path, and whether anything is fitted to the pixel grid
- Needed by: CoreText phase 1 and ADR-934, CoreGraphics' glyph drawing.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/outline`
- Asks: `path`, `path-bounds`, `element` (every path element of our own font's glyphs at three sizes),
  `render` and `row` (one glyph drawn at quarter pixels with each text setting of the context).
- State: open

### R333 coretext/line: what `CTLine` measures, and how it maps positions to characters
- Needed by: CoreText phase 2.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/line`
- Asks: `line`, `line-run`, `bounds`, `image-bounds`, `offsets`, `hits`, `carets`, `flush`, `justified`,
  `truncated`, each for 35 strings.
- State: open

### R334 coretext/typesetter: where lines break, what tabs do, and the order of bidirectional runs
- Needed by: CoreText phase 3 and ADR-939.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/typesetter`
- Asks: `whole`, `rest`, `break`, `break-offset`, `wrap`, `offsets`, `hits`.
- State: open

### R335 coretext/frame: where a frame puts its lines, for each paragraph setting and path
- Needed by: CoreText phase 3.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/frame`
- Asks: `frame`, `frame-line`, `style-value`, `suggest`, `delegate`, `attachment-line`, `vertical-line`.
- State: open

### R336 coretext/descriptor: how descriptors match, in which order, and what a missing font becomes
- Needed by: CoreText phase 4 and ADR-937.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/descriptor`
- Asks: `unmatched-attributes`, `attribute`, `localized`, `match-all`, `match-one`, `match-size`,
  `descriptor-copy`, `create-with-descriptor`, `create-with-name`, `create-with-options`,
  `font-copy-traits`, `font-copy-family`, `collection`, `collection-sorted`, `available-...`,
  `system-name`, `ui-font`.
- Note: registers nine fonts of ours in process scope only. Of Apple's fonts it prints names,
  traits and paths.
- State: open

### R337 coretext/cascade: which font shows a character the chosen font lacks
- Needed by: CoreText phase 4 and ADR-941.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/cascade`
- Asks: `base`, `cascade-list`, `for-string`, `line-runs`, `for-string-language`, `line-language`,
  `last-resort`.
- Note: prints names of Apple's fonts only.
- State: open

### R338 coretext/manager: registration in process scope, its errors and its notification
- Needed by: CoreText phase 4 and ADR-940.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/manager`
- Asks: `constant`, `constant-string`, `supported`, `scope`, `descriptors-from-url`,
  `descriptors-from-data`, `data-only`, `lists`, `register`, `unregister`, `lookup`, `held-font`,
  `notification`, `register-graphics-font`, `register-urls`, `register-descriptors`,
  `auto-activation`, `group`, `stopped`.
- Note: each group of questions runs in a process of its own, because the first run (macOS 26.3)
  ended with signal 6 part of the way; `stopped` names the group, the signal and the call.
  Process scope only; the Mac's own fonts and settings are not changed. Temporary files are
  removed at the end.
- State: open

### R339 coretext/speed: how long the calls of our benchmark plan take on a Mac
- Needed by: CoreText's benchmark floors, ADR-942.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/speed`
- Asks: `speed` (one line a row of the plan, nanoseconds for one unit), `speed-frame`, `speed-breaks`.
- Run: on a Mac that is otherwise idle; its rows under Rosetta settle nothing.
- State: open

### R340 coretext/widths: how wide the characters of the system font are
- Needed by: the system font, ADR-936 and ADR-946 (the user's decision of 2027-01-01).
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/widths`
- Asks: `font` (what each way to ask for a weight gives), `set` (one number over all widths of a
  set), `widths` (the advances, sixteen characters a line): ASCII from 6 to 40 points and at larger
  sizes in two weights, and Latin, Greek, Cyrillic and signs at nine weights and four sizes. It asks
  CTFont for advances only; it opens no font file and reads no table.
- Run: `Tests/probes/run.sh coretext/widths`. It is not one of the ten above.
- State: open

### R341 coretext/encodings: which character map of a font is used when it has several
- Needed by: the order in `PrivateFrameworks/FontServices/src/cmap.c`. HarfBuzz takes a symbol map
  (3.0) before the Unicode ones; we take it after them.
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/encodings`
- Asks: `map` (56 lines: each of nine encodings alone, each pair, and all), the glyphs of U+0061 and
  U+F061.
- Run: `Tests/probes/run.sh coretext/encodings`. It is not one of the ten above. It uses fonts of
  ours from memory only and registers none.
- State: open

The next requests are for the names and versions that software looks up (ADR-840).

### R342 coretext/marks: how far above a letter a mark without an anchor is set
- Needed by: CoreText phase 2, "How it is used".
- Spec: `Docs/spec/CoreText.md`
- Probe: `Tests/probes/coretext/marks`
- Asks: `font`, `mark`, `mark-run`: eleven short texts in ten variants of the test font, each of which
  differs in one number (em, x-height, cap height, ascent, descent, line gap, underline, a `GPOS`).
- Run: `Tests/probes/run.sh coretext/marks`. It uses fonts of ours from memory only and registers none.
- State: open. Until it is answered the gap is a sixteenth of the em.

### R280 kernel/kexts: the identity of the kexts that GRAPHYX has its own code for
- Needed by: ADR-840 and `Tools/ci/mac-kext-ids.txt`. Our `Image4`, `tmpfs`, `ACPIPlatform` and
  `IO82574L` keep an identifier of ours until a Mac shows the one macOS has, and every kext of
  ours has version `1.0.0` until a Mac shows Apple's. xnu loads early only identifiers under
  `com.apple.kec.`; Apple's Image4 is not under it, and no public source says how it is loaded
  before the trust caches.
- Spec: `Docs/spec/mac-names.md`
- Probe: `Tests/probes/kernel/kexts`
- Asks: `disk` (how many kexts `/System/Library/Extensions` has); `kext` (identifier, bundle,
  versions, `OSBundleRequired`, whether it is a kernel external component or a security
  extension); `needs` (its `OSBundleLibraries`); `user` (every kext of Apple that names Image4 or
  AMFI as a library); `loaded` (the order in which the running kernel loaded its first sixty
  kexts and ours, with versions and dependencies).
- Run: `Tests/probes/run.sh kernel/kexts`, on each Mac, and on an Intel Mac if there is one (the
  ACPI and Intel network kexts are only there). It reads `Info.plist` files and asks IOKit for the
  list of loaded kexts. It prints only kexts whose identifier is under `com.apple.`, loads and
  changes nothing, and needs no permission.
- State: done; observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2)

### R281 libsystem/dylib-ids: the versions macOS's dynamic libraries state about themselves
- Needed by: ADR-840 and the host suite `manifest_versions`, which compares each manifest with the
  `kind=id` lines of the results. Most of the 45 libraries we build have no such line yet; what
  the results have comes from load commands of other programs. This reads each library's own
  `LC_ID_DYLIB` and prints it in that form.
- Spec: `Docs/spec/mac-names.md`
- Probe: `Tests/probes/libsystem/dylib-ids`
- Asks: `link kind=id` (for each install name: current and compatibility version, or
  `loaded=no` when macOS has no such library).
- Run: `Tests/probes/run.sh libsystem/dylib-ids`. Most wanted on macOS 26.5, which no result so
  far is from; 26.3 and 26.6.2 differ for CoreFoundation and libc++.
- State: done for 26.5 by R283: the SDK's stubs state the versions

### R282 system/version: what macOS says its version is
- Needed by: ADR-841. `SystemVersionCompat.plist` is not in our images, because public sources
  disagree on its version (`10.16` in Apple's `compat(5)`, `16.0` in reports from the macOS 26
  beta), and `iOSSupportVersion` is not in `SystemVersion.plist`, because no source here has it.
- Spec: `Docs/spec/mac-names.md`
- Probe: `Tests/probes/system/version`
- Asks: `file` (the keys of `SystemVersion.plist` and `SystemVersionCompat.plist`); `sysctl`
  (`kern.osproductversion`, `kern.osproductversioncompat`, `kern.osversion`,
  `kern.osreleasetype`, `kern.iossupportversion`, `kern.osrelease`); `compat-file` and
  `compat-sysctl` (the same, as a program sees them that has `SYSTEM_VERSION_COMPAT=1`).
- Run: `Tests/probes/run.sh system/version`. Most wanted on macOS 26.5. It only reads; Apple's
  copyright line and the build's identifier are reported as present and not copied.
- State: done; observed in `results/20270102T053538Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, SDK 26.5)

### R283 sdk/tbd: what the macOS 26.5 SDK says about single libraries and symbols
- Needed by: ADR-840 (install names and versions), AppKit's imports, and the programs that ask for
  `___chkstk_darwin`. The Mac that runs the probes has macOS 27 now and still has the 26.5 SDK,
  whose text stubs state what a program built for 26.5 links against.
- Spec: `Docs/spec/mac-names.md`
- Probe: `Tests/probes/sdk/tbd`
- Asks: `sdk` (its version and build, and whether it is 26.5); `library` (current and compatibility
  version, or that it is not in the SDK); `reexport` (the libraries it re-exports); `symbol`
  (whether the SDK lists it, in which library, whether the library has it itself or re-exports it,
  and for which targets). Only what the two lists in the probe name; add lines there.
- Run: `Tests/probes/run.sh --arch arm64 sdk/tbd`. The answer is the same for both architectures.
  It reads the SDK's files and asks `xcrun` where they are, and changes nothing.
- State: done; observed in `results/20270102T053538Z-Mac16,12-25G83-disk.txt` (macOS 26.6.2, SDK 26.5);
  the CoreServices entries were added after that run and are open

### R290 vfs/tmpfs-limit: what macOS's tmpfs does with a hole at the limit of a volume
- Needed by: tmpfs, ADR-860.
- Spec: `Docs/spec/tmpfs.md`, Behavior 9.
- Probe: `Tests/probes/vfs/tmpfs-limit`
- Asks: `volume` (what `statfs` says of a 4 MiB volume), `hole-made` and `hole-made-space` (a hole
  twice the volume), `hole-read-call`, `hole-read-map` and `hole-read-map-space` (what reading it
  costs, and whether a read through a mapping is ever refused), `hole-write-map`,
  `hole-write-map-space` and `hole-write-map-kept` (how a writer through a mapping is told that
  there is no room, and which pages stay), `full-write`, `full-hole-read-map`,
  `full-hole-write-map` (the same on a volume that `write(2)` filled), `end-space`.
- Run: the probe runs as the normal user, and macOS mounts tmpfs for root only, so the volume is
  made first and removed afterwards:

  ```
  mnt="$(mktemp -d)"
  sudo mount_tmpfs -s 4m "$mnt"
  sudo chmod 1777 "$mnt"
  Tests/probes/run.sh --workdir "$mnt" vfs/tmpfs-limit
  sudo umount "$mnt"
  ```

  In a directory that is not on a tmpfs volume of 1 to 8 MiB the probe prints `refused` with
  what it found, and asks nothing.
- State: open

### R27 syscall/files: a name that is there, in a spelling that is too long for a new one
- Needed by: APFS (`Docs/design/apfs/probes.md`, section P).
- Spec: `Docs/spec/syscall/files.md`
- Probe: `Tests/probes/syscall/files`, on APFS.
- Asks: `long-apart-absent`, `long-apart-stat`, `long-apart-create`, `long-apart-mkdir`,
  `long-apart-unlink`.
- State: open

### R460 libsystem/stack-probe: which library holds the stack probe clang calls
- Needed by: programs built by Apple's clang, whose large frames call it (ADR-1090).
- Spec: `Docs/spec/real-binaries.md`, "The stack probe".
- Probe: `Tests/probes/libsystem/stack-probe`
- Asks: `___chkstk_darwin`, `____chkstk_darwin` and `_thread_chkstk_darwin`: the image that
  holds each, and the nearest symbol there.
- State: observed in `results/20270102T054741Z-Mac16,12-25G83-disk.txt`, macOS 26.6.2, and
  `results/20270101T203131Z-Mac15,6-26C91-disk.txt`, macOS 27.3.1: all three are in
  `libsystem_pthread.dylib`, at one address.

### R28 syscall/links: the ids of a file's hard links, and the way from one to the next
- Needed by: APFS (`APFSIOC_NEXT_LINK`, which xnu's file events ask for) and CoreServices.
- Spec: `Docs/design/apfs/xnu-integration.md`
- Probe: `Tests/probes/syscall/links`, on APFS. `Tools/apfs/probe-tools.sh` runs it in CI too.
- Asks: `single`, `single-next`, `first`, `second`, `third`, `first-again`, `path-first`,
  `path-second`, `path-third`, `path-file`, `next-from-first`, `next-from-second`,
  `next-from-third`, `next-from-file`, `next-from-directory`, `next-from-nothing`,
  `path-removed`, `next-from-removed`, `path-file-after`, `second-after`, `last`,
  `next-from-last`.
- State: answered on 15.8.3 by CI, as a user and as root (`Docs/design/apfs/probes.md`, Q.6). Open
  on 26.x.

### R480 coreservices/library: what the umbrella and its parts are, and where each name lives
- Needed by: CoreServices C1, and the order of all phases.
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/library`
- Asks: `id`, `link` and `link-count` (CoreServices and every part inside it); `export`, `reexport` and
  `export-total` (their export lists); `home` (the image of each name that measured programs bind);
  `service` and `mach-service` (the jobs of macOS that belong to it).
- State: open

### R481 coreservices/events: what FSEventStream reports, and what a slow client gets
- Needed by: CoreServices C1 and C2 (ADR-1111).
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/events`
- Asks: `event` and `events` by case (each kind of change slowly and at once, with and without `NoDefer`, in
  three path forms; a missing path; `WatchRoot`; past and future ids; `IgnoreSelf`, `MarkSelf`, an
  excluded folder); `current-id`, `latest-id`, `device-uuid`; `delivery-time`; `burst` (10,000 files,
  also with a callback that stands still); `hidden` (counts only, no path).
- State: open

### R482 coreservices/files: what an FSRef follows, and the errors of the File Manager calls
- Needed by: CoreServices C3 (ADR-1112).
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/files`
- Asks: `make`, `path`, `compare`, `bytes`, `small-buffer` (rename, move, delete, links, damaged references);
  `make-options`, `iterator-open`, `iterator-bulk`, `iterator-close`, `status-comment`;
  `folder` (15 folder types in five domains; nothing is created).
- State: open

### R483 coreservices/text: encodings, conversion, sniffing, and UCKeyTranslate
- Needed by: CoreServices C3 and C4 (ADR-1112).
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/text`
- Asks: `encoding`, `encoding-list`; `convert`, `convert-flush` (19 inputs, with bad and cut ones); `sniff`,
  `sniff-rank`; `key` (a keyboard table built by the probe: modifiers, dead keys, sequences).
- State: open

### R484 coreservices/types: the types macOS declares, and which type a tag gives
- Needed by: CoreServices C5 (ADR-1113).
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/types`
- Asks: `type`, `conforms`, `tag`, `preferred-tag` for each type that a bundle under `/System/` declares;
  `for-tag`, `all-for-tag`; `dynamic` (names for tags that no type has); `compare`, `ostype-string`, `time`.
  A type that another application declares is never named.
- State: open

### R485 coreservices/launch: answers of the Launch Services queries, and Apple event data
- Needed by: CoreServices C6, C8 and C9 (ADR-1114, ADR-1115).
- Spec: `Docs/spec/coreservices.md`
- Probe: `Tests/probes/coreservices/launch`
- Asks: `by-identifier`, `default-for-url`, `all-for-url`, `default-for-type`, `handler`, `role-handlers`,
  `scheme-handlers`, `display-name`, `time`; `constant`
  (quarantine keys); `flatten`, `unflatten`, `coerce`, `attribute`, `permission`. Applications that are
  not part of macOS are never named.
- State: open

### R160 windowserver/drawing: what makes a surface "in use"
- Needed by: WS-21 (`Docs/design/IOSURFACE.md`, "State").
- Spec: `Docs/spec/windowserver.md`, claim 30 (`pending-probe`).
- Probe: to write, in `Tests/probes/windowserver/drawing`.
- Asks: `IOSurfaceIsInUse` in the maker after each of these steps alone: a Mach port is made; that
  right is deallocated; another process has looked the surface up and has no count; that process
  raises its count; it lowers it; it raises it again and is killed. Also whether
  `IOSurfaceDecrementUseCount` below 0 changes anything.
- State: pending-probe. GRAPHYX says in use while any process has a count or a right exists.

### R161 windowserver/drawing: IOSurface's keys, limits and components
- Needed by: WS-21 (`Docs/design/IOSURFACE.md`, "The framework").
- Spec: `Docs/spec/windowserver.md`, claims to write when the results come (`pending-probe`).
- Probe: to write, in `Tests/probes/windowserver/drawing`.
- Asks: the string of every public `kIOSurface...` key; `IOSurfaceGetPropertyMaximum` and
  `IOSurfaceGetPropertyAlignment` for each; for surfaces of BGRA, 420v and an unknown format, made with
  and without component information, what the functions about components and subsampling answer;
  whether two lookups of one surface give one object; whether a value over 64 KiB is kept; what
  `IOSurfaceGetWidthOfPlane` gives for plane 0 of a surface without planes, and for one too high.
- State: pending-probe. The key strings here are the names without the leading k.

### R441 libsystem/signposts: who owns the signpost and system-version functions, and what they return
- Needed by: S16 Swift, step 1 (`Docs/spec/Swift.md`; ADR-557).
- Spec: `Docs/spec/os-signpost.md`, `Docs/spec/libsystem_darwin.md`
- Probe: `Tests/probes/libsystem/signposts`
- Asks: `owner` (the library of each of the five functions), `version` (the result and numbers of
  `os_system_version_get_current_version` beside `kern.osproductversion`), `identifiers` (what
  the identifier functions give for a created, the default and a disabled log), `privacy` and
  `privacy-count` (how the log shows a text and a number that are unmarked, `{public}` and
  `{private}`, in a signpost and in a message, read back by the process that wrote them).
- State: open

### R200 foundation/difference: NSOrderedCollectionDifference, NSOrderedCollectionChange and the difference methods
- Needed by: Foundation F1d (`Docs/spec/Foundation.md`, "F1d ordered differences").
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/difference`
- Asks: `diff` (plain, infer moves, omit inserted/removed, duplicates, custom equivalence,
  numbers, same identity, descriptions), `shape` (classes, copying, coding, fast
  enumeration, inverse, transform, hasChanges, instance size), `manual` (initWithChanges:,
  index sets and objects in other orders, mismatched counts, additional changes),
  `apply` and `omit-apply` (out of range, wrong or nil object, wrong order, mutable apply),
  `set` (ordered-set difference and apply, duplicate member, invalid apply).
- State: observed in `results/20261231T154718Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim.

### R201 foundation/purgeable: NSPurgeableData and NSDiscardableContent
- Needed by: Foundation F1d (`Docs/spec/Foundation.md`, "NSPurgeableData").
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/purgeable`
- Asks: `class` and `protocol` (superclass, size, method types, conformance), `create`
  and `responds`, `counts` (access counts, discard while held or after the last end),
  `discard` (fresh discard, copies, after discard, append, mutate without access), `proxy`
  (`autoContentAccessingProxy` class, `isProxy`, calls before and after discard, plain
  `NSObject`), `big` (sizes up to 16 MiB, discard, bytes).
- State: observed in `results/20261231T155234Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim.

### R202 foundation/simple-string: NSSimpleCString's existence and behaviour on macOS
- Needed by: Foundation F1d (`Docs/spec/Foundation.md`, "NSSimpleCString").
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/simple-string`
- Asks: `make` (the class returned by each string constructor with a short plain string
  and operations on it), `alloc init` (the class of an empty alloc/init).
- State: observed in `results/20261231T155408Z-Mac15,6-25D125-disk.txt`, macOS 26.3
  (25D125), arm64 `translated=0`. Open: the same on 26.5, and every x86_64 claim.

### R240 foundation/invocation-frame: the frame of a method signature on x86_64
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`, `NSMethodSignature`; ADR-722).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/invocation-frame`
- Asks: `processor`; `frame` (for each type string: `frameLength`, `methodReturnLength`,
  or the exception) and `layout` (each row of `debugDescription`), run as x86_64
  (`arch -x86_64` under Rosetta, and a native x86_64 Mac if there is one) and as arm64:
  `Tests/probes/run.sh foundation/invocation-frame`.
- State: open. The x86_64 offsets in `MethodFrame.c` are this project's own until then.

### R241 foundation/invocation-frame: what an invocation holds after -retainArguments
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`, `NSInvocation`; ADR-722).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/invocation-frame`
- Asks: `retain` (retain counts after each step: arguments set, retained, an argument
  replaced, the target replaced, invoked, the return value set, invoked three times).
  Settles whether a replaced argument and target are released, whether `setTarget:`
  retains once arguments are retained, and whether results pile up.
- State: open. The code retains the target like an argument and holds one reference for
  each argument and the result.

### R242 foundation/hot-paths: what the hot paths of the runtime services cost on macOS
- Needed by: Foundation F2, the rule that speed claims are measured.
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/hot-paths` (`paths.h` is the work, and is also built into
  the `foundation` image program, which prints the same lines for GRAPHYX)
- Asks: `hot-path` (nanoseconds for one round of: a post with no observer, with one, with
  one among 1001; adding and removing an observer; key-value get and set of an object and
  of a `long`, and a key path; a signature for a type string; an invocation invoked, and
  made and invoked; a message forwarded to a target, and through `forwardInvocation:`).
  Run natively on arm64 and as x86_64: `Tests/probes/run.sh foundation/hot-paths`.
- State: open. No speed of these paths is claimed until a Mac and GRAPHYX have run it on
  the same hardware.

### R243 foundation/purgeable-zero: NSPurgeableData at access count 0, its memory and its proxy
- Needed by: Foundation F1d (`Docs/spec/Foundation.md`, "NSPurgeableData").
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/purgeable-zero`
- Asks: `memory` (for sizes 16 B to 16 MiB: the purgeable state of `[data bytes]` at count 1,
  at count 0 and after the kernel's purge, `isContentDiscarded`, the result of
  `beginContentAccess` and `length` after a refused begin); `zero` (`setLength:` above
  LONG_MAX; at count 0: `isContentDiscarded`, the exception of `length`, `bytes`,
  `mutableBytes`, `setLength:`, `appendBytes:length:` and `endContentAccess`, what
  `discardContentIfPossible` does and `beginContentAccess` and `length` after it); `proxy`
  (what the proxy answers itself: `isEqual:`, `hash`, `description`, `class`,
  `isMemberOfClass:`; `length` through it once the owner's count is 0 and after it is gone;
  the proxy of discarded content; the proxy and the access count of a program's own class).
  Every case runs in a child process: `Tests/probes/run.sh foundation/purgeable-zero`.
- State: open. The code raises NSGenericException for data methods at count 0, refuses a
  length above LONG_MAX, keeps all sizes in purgeable memory and answers nil for the proxy of
  discarded content, as the documentation reads, until then.

### R244 foundation/difference-open: differences that do not fit, -hash, and the time for unlike arrays
- Needed by: Foundation F1d (`Docs/spec/Foundation.md`, "F1d ordered differences").
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/difference-open`
- Asks: `init` (plain `-init`; `initWithChanges:` with an element that is not a change, two
  insertions or two removals at one index, a move without its partner; a change with an
  unknown type); `hash` (whether `differenceFromArray:` calls `-hash`, and what it does with
  objects that are equal with different hashes); `time` (milliseconds for two arrays of 12500
  to 100000 objects with nothing in common: linear or quadratic); `apply` (for a removal or an
  insertion past the end, at the end, with a nil or a wrong object, of a member, and two
  changes of one kind at one index: the result or the exception of
  `arrayByApplyingDifference:`, `-[NSMutableArray applyDifference:]`,
  `orderedSetByApplyingDifference:` and `-[NSMutableOrderedSet applyDifference:]`, and the
  mutable receiver after an exception). Every case runs in a child process:
  `Tests/probes/run.sh foundation/difference-open`.
- State: open. The code follows R200 where it measured and takes objects with different
  hashes as different, until then.

### R245 foundation/notifications-open: the block token, odd observers and the edges of the queue
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/notifications-open`
- Asks: `token-protocol` (class and superclass of the block token, whether it conforms to
  `NSObject`); `post-name-funnel` (whether a post by name sends `-postNotification:` to self,
  also with no observer); `unweak-observer` and `unweak-observer-own-count` (an observer whose
  class refuses weak references, without and with its own `-retain` and `-release`: registered
  and called?); `add-in-dealloc` (adding and removing the observer from its own `-dealloc`);
  `queue-reenqueue-forever` (an ASAP observer that enqueues again: posts and run loop passes
  before a pending timer fires); `queue-exception` (an observer raises during a queued post:
  does it leave the run loop, is the next notification posted, does the queue still work);
  `queue-thread-exit` (a thread enqueues and ends: is the notification's object released);
  `queue-released-after-post` (after which run loop pass a released queue is deallocated);
  `default-queue-subclass` (the class of `[Sub defaultQueue]` on a fresh thread). Every check
  runs in a child process: `Tests/probes/run.sh foundation/notifications-open`.
- State: open. The code keeps an unretained reference to an observer that refuses weak
  references, as the 10.11 release notes say, frees a released queue in the pass after the one
  that posted, and always answers an NSNotificationQueue as default queue, until then.

### R246 foundation/signature-open: type strings at the edge of what NSMethodSignature takes
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`, `NSMethodSignature`; ADR-722).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/signature-open`
- Asks: `depth` (255 to 100000 nested pointers, structs and arrays: a limit, the exception
  or a signal); `struct-size` (a struct whose size wraps or does not fit: the exception, or
  `methodReturnLength`); `array-size` (a pointer to an array too large to exist, and its row
  in `debugDescription`); `name-at-end` (a member name as the last thing in the string);
  `qualifiers` (nine qualifiers: `isOneway`, `methodReturnType`, equality with and without a
  class name); `not-utf8` (the same object for the same bytes that are not UTF-8);
  `bitfield-invoke` (invoking a method with a bit-field struct before a `long`: raised, or
  the value received); `description-size` (length and lines of the `debugDescription` of
  `^[300[300c]]`). Every case runs in a child process, on arm64 and as x86_64:
  `Tests/probes/run.sh foundation/signature-open`.
- State: open. The code raises NSInvalidArgumentException past 256 levels and for a struct
  that is too large or not closed, keeps every qualifier, and prints every element of a
  nested array up to 2^18 types, until then.

### R247 foundation/undo-open: nested groups, groups by event and calls from inside an action
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/undo-open`
- Asks: `count`; `attributes-nested` and `attributes-closed-below-open` (name, user info and
  discardability with nested open groups); `remove-nested`; `description`; `modes-changed`;
  `redo-cleared`; `by-event-unasked` and `canRedo-by-event` (which call posts each
  Checkpoint when the run loop groups); `begin-by-event`, `begin-while-undoing` and `undo-redo-by-event` (the
  notifications posted); `attributes-by-event`; `nil-target-undone`;
  `undo-in-undo-by-event`; `nested-empty-open` and `undoNestedGroup-in-undo`;
  `clear-in-undo`; `redo-in-redo`; `switched-on-late` and `switched-off-late`;
  `redo-by-event-open`; `disabled-by-event`; `levels-redo`; `recorded-with-result`;
  `handler-both-nil` and `handler-nil-while-disabled`; `raise-or-checkpoint-first`. Each
  line lists what happened in order and the state of the manager. Every case runs in a child
  process: `Tests/probes/run.sh foundation/undo-open`.
- State: open. The code does what the comment at each of these words in `NSUndoManager.m`
  says (every nested group counts, the outermost open group answers for the attributes, an
  action with a nil target or a NULL selector does nothing) until then.

### R248 foundation/kvc-open: late methods, values of another size and the mutable proxies at their edges
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/kvc-open`
- Asks: `cache-invalidation` (a method added or exchanged after the first use of its key);
  `struct-size` (an NSValue smaller or larger than the property); `validate-empty-key`;
  `void-getter-called`; `operator-by-category` (`@mine` from a category on NSArray);
  `at-name-without-path` (`@lastObject`, `@anyObject`, `@description` as a key);
  `empty-bounds-text` (the reason of a remove, insert and replace on an empty Fast proxy);
  `ordered-counts` (accessor calls of the many-object methods of a Fast ordered-set proxy);
  `ivar-proxy-weak`; `ivar-proxy-with-getter`; `slow-set-read`; `slow-nil-value`;
  `proxy-owner-freed`. Each line gives the value or the exception and the accessors called.
  Every question runs in a child process: `Tests/probes/run.sh foundation/kvc-open`.
- State: open. The code does what the comment at each of these words in `NSKeyValueCoding.m`
  and `NSKeyValueProxy.m` says (a key found once keeps what was found, a larger value raises
  and stores nothing, a mutable proxy keeps its object alive) until then.

### R249 foundation/invocation-odd: a structure where the receiver is, a struct without a name and with floats, a disposed class
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`, ADR-722).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/invocation-odd`
- Asks: `word-slots` (for type strings whose argument 0 or 1 is a structure or a double: what
  `target`, `selector`, `setTarget:`, `setSelector:` and `invoke` do, step by step, and
  whether memory beside the variable is written); `nameless-float` (`{dd}` and `{if}` written
  without a name: the signature's description and the values the method receives);
  `class-disposed` (key-value coding for a class made again at the address of a disposed
  one). Every case runs in a child process: `Tests/probes/run.sh foundation/invocation-odd`.
- State: open. Until then `target`, `selector` and their setters raise
  NSInvalidArgumentException when the slot is not one pointer in a general register, a struct
  without a name is called only when no floating type is among its characters, and the
  entries key-value coding keeps for a class go when the class is disposed of.

### R250 foundation/string-number: the numbers NSString reads from its start
- Needed by: Foundation F2 (`Docs/spec/Foundation.md`): key-value coding asks a string for
  `intValue` and the like (R68, type-set-string).
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/string-number`
- Asks: `values` (for each text, given as its UTF-16 units: `intValue`, `integerValue`,
  `longLongValue`, `floatValue`, `doubleValue` and `boolValue`; the texts cover which
  characters are skipped as white space, signs, digits that are not ASCII, hexadecimal, `inf`
  and `nan`, the ends of each width, underflow, and what `boolValue` takes for yes).
  `Tests/probes/run.sh foundation/string-number`.
- State: open. Until then the documented behaviour is implemented: the white space set is
  skipped (not line breaks), one sign, ASCII digits, a full stop as the decimal separator, an
  exponent; no hexadecimal, `inf` or `nan`; a width's end beyond it, HUGE_VAL on overflow and
  0 on underflow; `boolValue` is YES for Y, y, T, t or 1 to 9 after a sign and zeros.

### R251 foundation/normal-forms: the four normal forms of NSString
- Needed by: Foundation (`Docs/spec/Foundation.md`): the Swift runtime asks a string for its
  normal forms.
- Spec: `Docs/spec/Foundation.md`
- Probe: `Tests/probes/foundation/normal-forms`
- Asks: `normal-already` (for a constant, an empty, a made, a tagged and a mutable string that
  is normal in every form: the result, its class, and whether it is the same object);
  `normal-in-some` (the same for strings normal in only some forms); `surrogates` (a
  surrogate that stands alone, in the middle, alone, and a pair the wrong way round); `data`
  (with `NORMALIZATION_TEST` naming Unicode's `NormalizationTest.txt`, here
  `Libraries/ICU/icu/icu4c/source/data/unidata/NormalizationTest.txt`: the lines whose result
  is not the file's, which tells the Unicode version macOS normalises by, and the same through
  `CFStringNormalize`, as `cf-differs`); `timing` (microseconds to take 10,000, 100,000 and
  1,000,000 composed letters apart, by the method and by `CFStringNormalize`).
  `NORMALIZATION_TEST=<file> Tests/probes/run.sh foundation/normal-forms`.
- State: open. Until then the documented behaviour is implemented: the results are Unicode's
  four normal forms; a surrogate that stands alone is kept as it is; nothing is promised or
  tested about the identity of the result.

### R500 windowserver/settings: what a user who changed nothing has for keys and pointer
- Needed by: WS-23 (`Docs/design/WINDOWSERVER.md`, "Input": the settings of the user).
- Spec: `Docs/spec/windowserver.md`, claim 47, and claims to write when the results come
  (`pending-probe`).
- Probe: `Tests/probes/windowserver/settings`, which changes nothing. One run with
  `WS_INTERACTIVE=1` answers this and R501 for the settings as they are; the defaults need a user
  account that is new. What changes when a slider moves needs `WS_INTERACTIVE=change`, where the
  person moves it: only in an account made for this.
- Asks (`setting`): for the global domain the value, or that there is none, of `KeyRepeat`,
  `InitialKeyRepeat`, `ApplePressAndHoldEnabled`, `com.apple.mouse.scaling`,
  `com.apple.scrollwheel.scaling`, `com.apple.trackpad.scaling`, `com.apple.swipescrolldirection`
  and `com.apple.keyboard.fnState`; beside them `HIDParameters` of `IOHIDSystem` and what
  `NSEvent.keyRepeatDelay`, `NSEvent.keyRepeatInterval` and `NSEvent.doubleClickInterval` say.
  Then the same after each slider of the Keyboard and Mouse settings was moved to each of its
  ends, and whether a program that runs already sees the change.
- State: pending-probe; the probe has not been built on a Mac yet. That the two repeat keys count
  in steps of 15 ms is an assumption.

### R501 windowserver/settings: the curve of pointer acceleration
- Needed by: WS-23 (`Docs/design/WINDOWSERVER.md`, "Later": pointer acceleration).
- Spec: `Docs/spec/windowserver.md`, claims to write when the results come (`pending-probe`).
- Probe: `Tests/probes/windowserver/settings`, by a person with a wired mouse and
  `WS_INTERACTIVE=1` for the speed that is set, or `WS_INTERACTIVE=change` for all speeds.
- Asks (`moved`, `pointer`): for each pointer event over the probe's own window the time, `deltaX`
  and `deltaY`, the place, and the fields `kCGEventUnacceleratedPointerMovementX` and `Y` of its
  `CGEvent`: 30 s from very slow to very fast, at the lowest, the default and the highest speed of
  the settings, and with pointer acceleration switched off. Also the mouse's resolution and report
  rate in the registry (`HIDPointerResolution`, `ReportInterval`).
- State: pending-probe; the probe has not been built on a Mac yet. GRAPHYX has one point for each
  count until then.

### R502 windowserver/observe: a tablet and several displays
- Needed by: WS-23 (ADR-665).
- Spec: `Docs/spec/windowserver.md`, claims to write when the results come (`pending-probe`).
- Probe: `Tests/probes/windowserver/observe`, its `event` lines, in a virtual machine of QEMU with
  `-device usb-tablet`, or with a graphics tablet and two displays.
- Asks: the pointer's place when the tablet says each corner and the middle, and which display
  that is on when there are two.
- State: pending-probe. GRAPHYX takes the main display.
