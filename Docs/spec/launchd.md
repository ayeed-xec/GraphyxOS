<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# launchd: service manager and process 1

This is the specification of `/sbin/launchd` and `/bin/launchctl` on GRAPHYX
(ADR-250). launchd is process 1: the kernel starts it, it owns the bootstrap
namespace, and it starts, watches, stops and reaps every service.

## Status and sources

- Sources of behaviour: Apple's published `launchd` source, tag
  `launchd-842.92.1` (Apache-2.0, reference only, no code copied), its manual
  pages `launchd(8)`, `launchd.plist(5)`, `launchctl(1)`, the public XPC and
  `launch(3)`/`vproc(3)` documentation, and observed behaviour on a Mac.
- Anything about macOS runtime behaviour that the published sources and manual
  pages do not answer is `pending-probe` and names a check of
  `Tests/probes/launchd-probe.sh` (results come back from the user's Mac; see
  `Tests/probes/REQUESTS.md` R10). The probe is read-only for the system: it
  creates only labels `com.graphyx.probe.*` in the caller's own `gui/<uid>`
  domain, removes them and its temporary directory on exit, needs no sudo, and
  never prints the serial number, user name or app list.
- No code from Apple is copied. If it ever is, it is a separate file with its
  Apache-2.0 header and is recorded in ADR-250.
- The bootstrap protocol is the one in
  `Libraries/libxpc/src/bootstrap_protocol.defs` (MIG subsystem 400). launchd's
  server side is generated from that same file by MIG, never a forked copy.

## Checklist

- [x] L0 design: this spec, ADR-250, state table, threat model, plist key
      table, probe script for the Mac.
- [ ] L1 core and process 1: kernel-free core with host tests (state machine,
      plist, throttle, OOM, fuzzing, ASan/UBSan), `/sbin/launchd` as process 1
      on GRAPHYX: console, signals, reaping every orphan, `kern.initproc_spawned`,
      loading `/System/Library/LaunchDaemons` and `/Library/LaunchDaemons` with
      owner and mode checks, `posix_spawn` and its attributes, L1 keys below,
      the old test init runs as a job, `Tests/images/launchd` and
      `Tests/boot/smoke-launchd.sh`.
- [ ] L2 Mach and XPC services: the bootstrap server for every routine in the
      protocol file, `MachServices`, first-message start, `check_in` handover
      and return on exit, `ResetAtClose`, `HideUntilCheckIn`, per-process and
      privileged lookups, `xpc_main` for a named service, XPC service bundles
      and their per-process domain, 10,000 start/stop cycles with no port leak
      or lost notification.
- [ ] L3 domains and `launchctl`: `system`, `user/<uid>`, `gui/<uid>`,
      `pid/<pid>`, lookups to the parent, our own XPC control interface and
      `launchctl` commands (`bootstrap`, `bootout`, `enable`, `disable`,
      `kickstart -k/-p`, `kill`, `print`, `print-disabled`, `blame`, `list`,
      `setenv`, `getenv`, `unsetenv`, `limit`, `reboot`, `error`, `help`, and
      the older `load`, `unload`, `start`, `stop`, `remove`, `submit`),
      enabled/disabled state in a file.
- [ ] L4 starting on demand: sockets with `launch_activate_socket`,
      `StartInterval`, `StartCalendarInterval` (clock changes, sleep, DST,
      missed times), `WatchPaths`, `QueueDirectories`, `StartOnMount`,
      dictionary `KeepAlive` (`SuccessfulExit`, `Crashed`, `PathState`,
      `OtherJobEnabled`), `xpc_activity`.
- [ ] L5 clean exit and shutdown: transactions (`EnableTransactions`,
      `os_transaction`, idle exit, SIGKILL only when clean), a resource
      coalition per service, exit reasons and crash counts, ordered shutdown
      and restart with a deadline, unmounting, then `reboot(2)`; `shutdown`,
      `reboot`, `halt` from `Commands/system_cmds`.
- [ ] L6 first real services: `notifyd` (`Services/Libnotify`), a log daemon
      for `libsystem_asl`/`libsystem_trace`, getty and login (after
      `wp/job-control` is merged), configd and mDNSResponder as far as the
      missing network allows. Each service has its own pull request and tests.

## Design rules and where they live

1. One serial event loop owns all state. No lock guards service state and no
   blocking call runs on the loop: no `waitpid` wait, no blocking file read, no
   synchronous message to another service. Signals wake the loop
   (`EVFILT_SIGNAL` or a self-pipe); children are reaped with `WNOHANG`; files
   are read before a job is loaded or through the loop's non-blocking step.
2. Every service is the explicit state machine below. An event that the table
   does not name for the current state is logged once (rate-limited) and
   ignored, never fatal.
3. Never abort on bad input. Every message, property list and file is
   untrusted; every allocation has a failure path that leaves the existing
   state unchanged and answers or logs the one request that failed.
4. The core is free of system calls: state machines, plist parsing, throttle
   and calendar arithmetic, and domains call a small platform interface
   (`spawn`, `clock`, `ports`, `kqueue`, `files`). The same core runs in host
   tests with a fake clock and a fake kernel, under ASan, UBSan and a fuzzer.
5. A request's identity is the kernel's audit token on its Mach message, never
   what the sender says (ADR-164, `MACH_RCV_TRAILER_AUDIT`). Each request is
   checked against the owner of the domain it names.
6. No service name appears in code. The launchd boot steps (create
   `/private/var/run`, mount tmpfs while the root is read-only) are data.
7. A missing kernel, libc or libxpc feature is fixed there, not worked around
   here (for example, spawn attributes for `Umask`, `Nice`, `RootDirectory`
   and resource limits belong to `posix_spawn` and xnu).

## Architecture

Directories: `Services/launchd` (the daemon), `Commands/launchctl` (client,
L3), `Tests/host/launchd` (core host suite), `Tests/images/launchd` and
`Tests/boot/smoke-launchd.sh` (on GRAPHYX, both architectures).

Files in `Services/launchd/src`, one job each:

| File | Job |
| --- | --- |
| `main.c` | set up the real platform, signal dispositions, console, run the loop |
| `runtime.c` | the serial loop: event queue, timers, signal flags, child reaping, dispatch |
| `domain.c` | domains, their owners, lookup to the parent, enabled/disabled overrides |
| `service.c` | the service state machine and its transition table |
| `plist.c` | bounded XML/binary property list parser and writer |
| `endpoint.c` | Mach ports and `MachServices` handover (L2) |
| `spawn.c` | building `posix_spawn` file actions and attributes from the plist |
| `demand.c` | sockets, timers, paths, mount and activity start conditions (L4) |
| `transaction.c` | transactions and idle exit (L5) |
| `control.c` | the control interface behind `launchctl` (L3) |
| `shutdown.c` | ordered shutdown and restart (L5) |
| `log.c` | rate-limited logging to the console, no secrets, no env dump |

Platform interface (`platform.h`, implemented in `posix.c` and `mach.c` and
faked in `Tests/host/launchd`):

- `clock_monotonic_ms`, `clock_realtime_ms` (fake clock in tests).
- `alloc`/`realloc`/`free` hooks so a test can fail the Nth allocation.
- `jobs_read_dir(path, callback)`: names, ownership and mode of plists.
- `plist_read(path, size cap, bytes)`.
- `wait_events(events, timeout_ms)`, `wake`, `timer` (kqueue in the shell).
- `spawn_job(request, pid)`, `kill_pid`, `kill_group`, `reap` (`WNOHANG`).
- `audit_token_of(message)`, `port_*` (L2), `sysctl_initproc_spawned`.
- `console_write`, `log_write`.

Core data model: a `domain` owns a list of `service`s. A `service` holds its
label, parsed immutable definition (program, arguments, environment, paths,
user/group, limits, keep-alive policy, timers), mutable runtime state (state
below, pid, process group, last spawn and exit time, exit status or signal,
crash count, throttle deadline, pending start reason, flags for stop, remove
and disabled-by-override). Services are found by label within a domain, never
by a name constant. Domains are `system`, `user/<uid>`, `gui/<uid>`,
`pid/<pid>`; a domain's owner is a uid or a pid taken from the audit token.

## Service state machine

States:

| State | Meaning |
| --- | --- |
| `loaded` | in the domain with a valid definition, no process, no start pending |
| `waiting` | start requested (RunAtLoad or a demand trigger), spawn queued for this or the next turn |
| `spawning` | `posix_spawn` called and its result not yet processed (transient; modeled so a failed or aborted spawn is a named transition) |
| `running` | spawned; pid known and not reaped |
| `exiting` | termination in progress: SIGTERM sent and/or cleanup of an exited process before the next state |
| `throttled` | wants to run again, but `ThrottleInterval` since the previous spawn has not passed |
| `disabled` | not runnable (plist `Disabled` or a disabled override); timers and pending starts dropped |
| `removed` | unloaded; stops any process, frees timers, ports and definition, then leaves the table |

Events and transitions. A cell is the next state plus its action; `ignore`
keeps the state and logs the event once. `check_in`, `message`, `socket`,
`timer`, `path`, `keepalive` are the demand events of L2 and L4; the rows are
here so L1 implements the same table and later phases fill only actions.

| Event | loaded | waiting | spawning | running | exiting | throttled | disabled | removed |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `load` | replace only on unload first; else ignore | ignore | ignore | ignore | ignore | ignore | ignore | ignore |
| `start` | waiting (arm spawn) | waiting (coalesce) | waiting (set pending) | running (set pending) | exiting (set pending) | throttled (keep pending) | ignore | ignore |
| `spawn_ok(pid)` | ignore | spawning -> running (record pid, pgid, start time, runs++) | running | ignore | ignore | ignore | ignore | ignore |
| `spawn_fail(err)` | ignore | throttled if retry else loaded | throttled if retry else loaded | ignore | ignore | ignore | ignore | ignore |
| `exit(status, sig)` | ignore | ignore | ignore | cleanup: kill leftover group unless `AbandonProcessGroup`; then rule below | finalize stop/remove | ignore | ignore | ignore |
| `stop` | loaded | loaded (cancel pending) | loaded (cancel pending) | exiting (SIGTERM, arm `ExitTimeOut`) | exiting (keep) | loaded (cancel timer) | ignore | ignore |
| `sigterm_timeout` | ignore | ignore | ignore | ignore | exiting (SIGKILL pid and group unless abandoned) | ignore | ignore | ignore |
| `throttle_expired` | ignore | ignore | ignore | ignore | ignore | waiting if enabled and wanted else loaded | ignore | ignore |
| `check_in(port)` (L2) | ignore | ignore | ignore | running (hand port, arm idle) | ignore | ignore | ignore | ignore |
| `message` (L2) | waiting (record demand, reply later) | waiting (coalesce) | waiting (pending) | running (pending) | pending | throttled (pending) | unknown service reply | unknown service reply |
| `socket` (L4) | waiting | waiting | pending | pending | pending | pending | ignore | ignore |
| `timer` (L4) | waiting | waiting | pending | pending | pending | pending | ignore | ignore |
| `path` (L4) | waiting | waiting | pending | pending | pending | pending | ignore | ignore |
| `keepalive` (L4) | waiting if true else loaded | waiting if true else loaded | ignore | running | ignore | waiting if true (no throttle) else loaded | ignore | ignore |
| `enable` | loaded | loaded | ignore | ignore | ignore | ignore | waiting if `RunAtLoad` else loaded | ignore |
| `disable` | disabled | disabled (drop pending) | setting flag; state on exit | setting flag; stays running | setting flag; disabled after exit | disabled (cancel timer) | disabled | ignore |
| `remove` | removed | removed | removed after spawn result (kill if spawned) | exiting (remove flag, SIGTERM) | exiting (remove flag) | removed | removed | ignore |
| `shutdown` (L5) | loaded | exiting | pending | exiting (SIGTERM) | exiting | loaded | disabled | ignore |
| `unknown` | ignore | ignore | ignore | ignore | ignore | ignore | ignore | ignore |

Rules in the `exit` cell, in order:

1. Record exit time, exit status/signal, last exit reason and crash count; if
   the process was killed by SIGKILL after `ExitTimeOut`, it counts as killed
   by us, not as a crash.
2. If `!AbandonProcessGroup`, `kill(-pgid, SIGKILL)` so children the job left
   do not outlive it. `AbandonProcessGroup` skips this.
3. If the state is `exiting` because of `remove`: go to `removed`, then free.
   If because of `stop` or `shutdown` (L5): go to `loaded` (no restart) except
   `shutdown` which follows the shutdown plan.
4. If `LaunchOnlyOnce` is true and the job has run: go to `loaded` and never
   spawn it again until a full restart of launchd.
5. If a start is pending, or `KeepAlive` is true (boolean in L1; dictionary in
   L4): compute the throttle deadline as `last_start + ThrottleInterval` (the
   initial start at load is not throttled). If now is past it, go to `waiting`,
   else to `throttled` with a timer for the remaining time.
6. Otherwise go to `loaded`.

Other rules: `ThrottleInterval` defaults to 10 s; a negative or absurd value is
ignored with a log and the default kept. `ExitTimeOut` defaults to 20 s (the
published default); zero means no deadline. On `stop`, SIGTERM goes to the
process (and group unless `AbandonProcessGroup`? No: SIGTERM to the process,
its group for a stop request is sent to the group only if it was created for
the job; the job's own pgid is its group). On `remove`, the same as `stop`,
then `removed` only after the process is gone. All timers are driven by the
core clock, never by wall-clock sleeps, so tests can advance a fake clock.

## Property list keys

Every `launchd.plist(5)` key (from the manual page of launchd-842.92.1 plus
macOS 26 additions in public documentation) is listed. "L1" means implemented
in phase L1 with its tests; a later phase names when it ships; "no" states why
not.

| Key | Type | Phase | Notes / why not earlier |
| --- | --- | --- | --- |
| `Label` | string | L1 | required, 1 to 255 bytes, unique in a domain |
| `Program` | string | L1 | executable path; absolute; `ProgramArguments[0]` if absent |
| `ProgramArguments` | array of strings | L1 | passed as argv; `argv[0]` is `Program` when both are set |
| `RunAtLoad` | boolean | L1 | start once when loaded |
| `KeepAlive` | boolean or dict | L1 bool / L4 dict | L1: `true` restarts; L4 dict: `SuccessfulExit`, `Crashed`, `PathState`, `OtherJobEnabled`, `NetworkState`, `AfterInitialDemand` (OR-ed) |
| `Disabled` | boolean | L1 | default false; per-domain disabled overrides in L3 |
| `EnvironmentVariables` | dict of strings | L1 | added to the job environment; `PATH` default is launchd's, pending-probe |
| `WorkingDirectory` | string | L1 | `chdir` in the spawned process |
| `RootDirectory` | string | L1 | `chroot` before `chdir`; spawn attribute added to libsyscall/xnu |
| `Umask` | integer (decimal) | L1 | `umask` in the spawned process; spawn attribute added to libsyscall/xnu |
| `UserName` | string | L1 | name or numeric uid, looked up at load; only when launchd is root |
| `GroupName` | string | L1 | name or numeric gid; defaults to the user's primary group |
| `InitGroups` | boolean | L1 | default true when `UserName` is set (10.5+); ignored without `UserName` |
| `StandardInPath` | string | L1 | file opened read-only for fd 0; `/dev/console` opens the console |
| `StandardOutPath` | string | L1 | file created/appended (pending-probe for append vs truncate) |
| `StandardErrorPath` | string | L1 | same for fd 2 |
| `SoftResourceLimits` | dict of integers | L1 | keys `Core`, `CPU`, `Data`, `FileSize`, `MemoryLock`, `NumberOfFiles`, `NumberOfProcesses`, `ResidentSetSize`, `Stack`; spawn attribute added to libsyscall/xnu |
| `HardResourceLimits` | dict of integers | L1 | same keys, applied before soft limits |
| `Nice` | integer | L1 | nice value; spawn attribute added to libsyscall/xnu |
| `ProcessType` | string | L1 | `Background`, `Standard`, `Adaptive`, `Interactive`; mapped to `posix_spawnattr_setprocesstype_np` |
| `ThrottleInterval` | integer seconds | L1 | default 10 |
| `ExitTimeOut` | integer seconds | L1 | default 20; 0 is infinite; SIGTERM then SIGKILL |
| `AbandonProcessGroup` | boolean | L1 | default false: kill the job's remaining group on exit |
| `LaunchOnlyOnce` | boolean | L1 | never respawn after the first run |
| `TimeOut` | integer seconds | L5 | idle timeout passed to the job at check-in (transactions) |
| `EnableTransactions` | boolean | L5 | idle exit waits for transactions; SIGKILL only when clean |
| `EnablePressuredExit` | boolean | L4 | idle exit with `xpc_activity` / pressured exit |
| `LowPriorityIO` | boolean | L5 | `setiopolicy_np(IOPOL_THROTTLE)`; needs libsyscall support |
| `LegacyTimers` | boolean | L4 | timer coalescing opt-out; no coalescing yet in L1 |
| `MachServices` | dict of booleans or dicts | L2 | keys `ResetAtClose`, `HideUntilCheckIn`; first message starts job; first check-in takes the right |
| `Sockets` | dict of dicts/arrays | L4 | socket types, path/name/port keys; `launch_activate_socket` in libxpc |
| `StartInterval` | integer seconds | L4 | missed intervals coalesce on wake |
| `StartCalendarInterval` | dict or array of dicts | L4 | `Minute`, `Hour`, `Day`, `Weekday`, `Month`; DST, sleep, missed times |
| `WatchPaths` | array of strings | L4 | start on change |
| `QueueDirectories` | array of strings | L4 | start while non-empty directory |
| `StartOnMount` | boolean | L4 | start on each mount |
| `LimitLoadToSessionType` | string | L3 | `System`, `Aqua`, `Background`, `LoginWindow`, `StandardIO`; applies per domain |
| `BundleProgram` | string | L2 | program relative to the XPC service bundle |
| `inetdCompatibility` | dict (`Wait`) | no | needs inetd socket activation semantics beyond macOS 26 XPC; revisit if a real service needs it |
| `EnableGlobbing` | boolean | no | macOS-only convenience, not used by any service shipped; revisit on need |
| `Debug` | boolean | no | log-mask toggle of Apple's launchd; our log level is per-launchd |
| `WaitForDebugger` | boolean | no | kernel wait-for-debugger on spawn is not in GRAPHYX xnu |
| `OnDemand` | boolean | no | deprecated since 10.5; rejected with a log pointing at `KeepAlive` |
| `UserEnvironmentVariables` | dict | no | Apple private/user-session feature; user domain environment comes from L3 |
| `LaunchEvents` | dict | no | Apple event stream (ioKit, network) not present in GRAPHYX |
| `Disabled_MachineType`, `Disabled_ModelName`, `Disabled_User`, `Disabled_HostName` | string/array | no | host-specific overrides need machine identity and network |
| `LimitLoadToHosts`, `LimitLoadFromHosts`, `LimitLoadFromHardware`, `LimitLoadToHardware` | array/string | no | no host name/network/hardware database yet |
| `Bonjour`, `MulticastGroup`, `SecureSocketWithKey` (socket keys) | various | no | sockets with Bonjour need mDNSResponder and networking (L6) |
| `SessionCreate`, `HopefullyExitsFirst`, `HopefullyExitsLast`, `IgnoreProcessGroupAtShutdown`, `LaunchedBy` | private Apple keys | no | private or session-manager features we do not implement |

Unknown keys are logged and ignored (never fatal). A wrong type for a known
key rejects that key with a log; missing `Label` or both `Program` and
`ProgramArguments` rejects the whole plist with a log.

## Loading plists

At start, and when L3 adds it on request, launchd reads
`/System/Library/LaunchDaemons` then `/Library/LaunchDaemons` (sorted by name
within each directory, system first or as observed; pending-probe). macOS
requires the plist's owner to be root and the file and directory not writable
by group or other (mode `0644`/`0640` equivalent; pending-probe for exact
accepted modes). Files that fail ownership/mode are skipped with a log,
never loaded partially. Symbolic links are followed only inside the same
check; a FIFO or directory named `*.plist` is skipped. File size is capped
(1 MiB in L1) and the parser caps nesting depth (64), array/dict counts and
string lengths so a hostile file cannot exhaust memory. `Disabled` jobs are
loaded in state `disabled`. Disabled overrides live in
`/private/var/db/com.apple.xpc.launchd/disabled.<domain>.plist` in L3; while
the APFS root is read-only the state is lost on restart, and the spec says so
in L3 output.

## Threat model

Assets: process 1 stays alive and responsive; the bootstrap namespace and
Mach port rights; domain ownership and privilege boundaries; job files and
launchd's memory.

Inputs and attackers:

- A local unprivileged user sending Mach messages to the bootstrap port:
  malformed message ids and lengths, oversized names, names without NUL,
  requests for privileged services, spoofed pid/uid in payloads, floods.
- A local user controlling files in their home or drop folders that a plist
  or demand condition names (paths in `WatchPaths`, `WorkingDirectory`, stdio
  paths).
- Root-owned but malformed plists or plist files from an untrusted package.
- Any job's process tree: orphaned children, processes ignoring SIGTERM,
  crashing loops, processes running with dropped privileges.

Controls:

- Identity comes only from the kernel audit token of the message (ADR-164);
  lookups of privileged/system services require the system domain or root,
  and per-process lookups are answered only to the process itself or root.
- Every message is checked for length, count and bounds before anything is
  allocated or looked up; a bad message gets an error reply and changes no
  state. Processing is bounded per message and per loop turn so a flood
  cannot starve timers or reaping.
- Every allocation failure is handled at its request boundary: the request
  answers `BOOTSTRAP_NO_MEMORY` or is logged and dropped, with the service
  table unchanged.
- Plist parsing is bounded (size, depth, node counts, string lengths) and
  never trusts counts; unknown or malformed values are logged and ignored or
  reject the one job; no abort, no assert, no exit on bad input.
- Spawn drops privileges at the kernel boundary (`posix_spawn` attributes:
  uid, gid, groups, umask, nice, limits, root dir) with no window where the
  child runs with launchd's privileges. Environment and argv are bounded.
- A job's children are killed by process group on exit or stop unless
  `AbandonProcessGroup`; SIGKILL follows `ExitTimeOut`.
- Logging never prints environment values, passwords or full message bodies;
  it is rate-limited and goes to the console.
- The event loop takes no lock and does no blocking call; signals only set a
  flag/wake the loop, so a slow file system or an endless message stream
  cannot stop reaping or timers.

Abuse cases tested in host and guest tests: crashing loop (throttled), job
ignoring SIGTERM (killed after `ExitTimeOut`), job forking children that leave
(`AbandonProcessGroup` off kills them; on leaves them), job dying between
spawn and check-in (L2: port returns, queued message preserved), message
flood, malformed messages, ordinary user controlling system domain, plists
with wrong owner/mode, deeply nested and oversized plists, end-of-memory at
each allocation.

## Deliberate differences from macOS

- The implementation is ours (ADR-250), not Apple's launchd-842.
- Private Apple subsystems (systemstats, sandbox, quarantine, responsibility,
  launch events, inetd compatibility, Bonjour sockets) are not present; keys
  for them are listed above with their reason.
- Disabled/enable state is lost across restart until the root volume is
  writable (known limit, L3).
- Until L4/L5, jobs start only at load (`RunAtLoad`) or by `launchctl` in L3.

## Performance and tests

- Measurements recorded for every phase on GRAPHYX: boot until all jobs are
  loaded, on-demand start latency, one `look_up` round trip, 500 loaded jobs,
  and launchd memory use. Out-of-line numbers are improved before the phase
  is called done.
- Host tests (`Tests/host/launchd`): one test per row of the state table, one
  per plist key of the phase, malformed and truncated plists, failed
  allocation at each allocation point, fake-clock throttle and calendar tests,
  a fuzzer over the plist parser and message decoder, built with ASan and
  UBSan.
- Guest tests: `Tests/images/launchd` and `Tests/boot/smoke-launchd.sh` on
  x86_64 and arm64 in CI, waiting for conditions, never fixed sleeps; plus
  stress of 10,000 start/stop cycles with no growth in memory, ports or
  processes.
- The old `Tests/images/userland` test init becomes a job that launchd starts
  and `Tests/boot/smoke-userland.sh` keeps every check.

## Open questions for the Mac probe

`Tests/probes/launchd-probe.sh` answers these on macOS 26.5; each claim stays
`pending-probe` until results are merged:

- `launchctl` exit status and exact stderr/stdout text for every subcommand
  and for common errors (unknown service, bad plist, permission denied,
  already loaded, not loaded, bad domain).
- Order of events on load/bootout/kickstart/stop/remove, and which status
  `launchctl print`/`list` report for a running, exited, throttled and
  disabled job.
- Throttle timing: interval measured from spawn start or exit; whether the
  first spawn after load is throttled; value when `ThrottleInterval` is 0.
- Exit timing: SIGTERM to SIGKILL measured for `ExitTimeOut`; what 0 means;
  whether the process group gets SIGTERM.
- Exit status reported for signal death, stop and kill, and the log text.
- Environment of a job: default variables and values (redacted by the
  probe), `XPC_SERVICE_NAME`, `PATH`, `HOME`, `SHELL`, `TMPDIR`, working
  directory default and default umask.
- StandardOutPath opening mode (truncate or append), default stdio targets,
  and ordering of `RunAtLoad` starts across several jobs.
- Plist owner/mode rules macOS enforces for `/Library/LaunchDaemons` and
  `/System/Library/LaunchDaemons`.
- Disabled state file path and how enable/disable interact with bootout.
