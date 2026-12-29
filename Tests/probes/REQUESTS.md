<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Probe requests

The queue of questions about macOS behavior that only a run on Apple hardware can
answer (SYSTEM-DESIGN 2.3). Whoever holds a Mac works through it with `run.sh`; the
results come back as files and are merged into the specs under `Docs/spec/`.

## How a request is written

A probe is `Tests/probes/<group>/<probe>/main.c`: a small C program, built with the
macOS SDK's clang, that asks specific questions about one API and prints one line per
question, `<check> key=value ...`. It records what macOS does and does not judge it.
Shared helpers are in `probe.h`.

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
   then `cd graphyx`.
3. Run every probe on the Mac's own disk: `Tests/probes/run.sh`
   It prints `results: <path>`. That file is the result of the run.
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
the commit, macOS product, version and build, `uname` without the host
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

### R10 launchd/services: bootstrap services, check-in and vproc in the user domain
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
