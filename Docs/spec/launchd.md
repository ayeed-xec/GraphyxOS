<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# launchd: service manager and process 1

This is the specification of `/sbin/launchd` and `/bin/launchctl` on GRAPHYX
(ADR-250). launchd is process 1: the kernel starts it, it owns the bootstrap
namespace, and it starts, watches, stops and reaps every service.

## Status and sources

- Sources of behaviour: the manual pages `launchd(8)`, `launchd.plist(5)` and
  `launchctl(1)`, the public XPC and `launch(3)`/`vproc(3)` documentation, and
  observed behaviour on a Mac.
- Anything about macOS runtime behaviour that the published sources and manual
  pages do not answer is `pending-probe` and names a check of
  `Tests/probes/launchd-probe.sh` (results come back from the user's Mac; see
  `Tests/probes/REQUESTS.md` R17). The probe is read-only for the system: it
  creates only labels `org.graphyx.probe.*` in the caller's own `gui/<uid>`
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
- [x] L1 core and process 1: kernel-free core with host tests (state machine,
      plist, throttle, OOM, fuzzing, ASan/UBSan), `/sbin/launchd` as process 1
      on GRAPHYX: console, signals, reaping every orphan, `kern.initproc_spawned`,
      loading `/System/Library/LaunchDaemons` and `/Library/LaunchDaemons` with
      owner and mode checks, spawning `/usr/libexec/xpcproxy` with the job's
      attributes and job wire (ADR-250), L1 keys below, the old test init runs
      as a job, `Tests/images/launchd` and `Tests/boot/smoke-launchd.sh` with
      both architectures booted in CI.
- [ ] L2a Mach and bootstrap services: the MIG server for every routine in the
      protocol file, `MachServices` with service ports, first-message start,
      `check_in` handover and return on exit with unread messages,
      `ResetAtClose`, `HideUntilCheckIn`, privileged lookup, `register`,
      `parent`, forged-notification defence, vproc queries from
      `Docs/spec/vproc-priv.md`, host tests for every state/order/OOM and
      sanitizers with gcc and clang, fuzzing, 10,000 start/stop cycles with no
      leaked port, right, descriptor, process or memory and no lost message
      (host loop; a smaller boot count if the emulator is slower), and
      recorded costs of lookup, check-in and first-message start.
      Still open for L2a: running the new `Tests/probes/launchd-probe.sh`
      part on the Mac.
- [x] L2b XPC services: `xpc_main` for a named service from libxpc, XPC service
      bundles with their own `Info.plist`, a domain for each client process with
      one instance of each of its services, `XPC_SERVICE_NAME` for every job,
      and the boot test of libxpc's `XPC_ERROR_CONNECTION_INTERRUPTED` at a
      service restart.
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
7. A missing kernel, libc or libxpc feature launchd needs in its own right is
   fixed there. Setup launchd can do with what xnu already exposes is not a
   reason to grow the kernel: `Umask`, `Nice`, `RootDirectory`, working
   directory, stdio, groups, user and resource limits are applied by
   `/usr/libexec/xpcproxy` (ADR-250), while process group, signals, process
   type, coalition and registered ports use the attributes xnu already has.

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
| `endpoint.h`, `endpoint.c` | kernel-free service names, owners and endpoint state; `MachServices` rules (L2a) |
| `mach.c` | real Mach port functions, the bootstrap server loop and the generated MIG server (L2a) |
| `spawn.c` | building the spawn request from the definition |
| `process.h`, `process.c` | the domains of client processes and the services in them |
| `bundle.h`, `bundle.c` | reads and checks the bundle of an XPC service, in xpcproxy; kernel-free |
| `jobwire.h`, `jobwire.c` | the job request wire between launchd and xpcproxy, and its failure record |
| `xpcproxy.c` | `/usr/libexec/xpcproxy`: root-first job setup, then `POSIX_SPAWN_SETEXEC` |
| `posix.c` | the real platform: spawn xpcproxy with the job's attributes, job channels, files, kqueue |
| `demand.c` | sockets, timers, paths, mount and activity start conditions (L4) |
| `transaction.c` | transactions and idle exit (L5) |
| `control.c` | the control interface behind `launchctl` (L3) |
| `shutdown.c` | ordered shutdown and restart (L5) |
| `log.c` | rate-limited logging to the console, no secrets, no env dump |
| `console.c` | the lines kept while the console takes no more; process 1 never waits for it |

Platform interface (`platform.h`, implemented in `posix.c` and `mach.c` and
faked in `Tests/host/launchd`):

- `clock_monotonic_ms`, `clock_realtime_ms` (fake clock in tests).
- `alloc`/`realloc`/`free` hooks so a test can fail the Nth allocation.
- `jobs_read_dir(path, callback)`: names, ownership and mode of plists.
- `plist_read(path, size cap, bytes)`.
- `wait_events(events, timeout_ms)`, `wake`, `timer` (kqueue in the shell).
- `spawn_job(request, pid)`, `spawn_failure(pid, step, err)`, `kill_pid`,
  `kill_group`, `reap` (`WNOHANG`).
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

## Job setup: xpcproxy and the job wire

launchd never adds a posix_spawn attribute to xnu for RootDirectory,
WorkingDirectory, limits, Nice or Umask (ADR-250). Every job starts as
`/usr/libexec/xpcproxy`; launchd gives the proxy the kernel-carried attributes
and the job request over an inherited descriptor, and xpcproxy applies the
root-only steps and replaces itself with the job by
`posix_spawn(POSIX_SPAWN_SETEXEC)`, so the pid does not change.

xpcproxy runs as root, so its own environment is always the same one variable, `PATH`: dyld
obeys what is there. The job's variables are in the request, and only the job gets them.

Spawn attributes launchd sets on `/usr/libexec/xpcproxy`:
`POSIX_SPAWN_SETSID` (its own session and process group, id equal to its pid;
setsid makes it the session and group leader, so `POSIX_SPAWN_SETPGROUP` is
not also set: xnu applies SETPGROUP first and setsid then fails with `EPERM`
for a group leader), `POSIX_SPAWN_SETSIGDEF`
(every signal except SIGKILL/SIGSTOP), `POSIX_SPAWN_SETSIGMASK` (empty), the
plist's `ProcessType`, `POSIX_SPAWN_CLOEXEC_DEFAULT`, a resource coalition
(`posix_spawnattr_setcoalition_np`; one shared jobs coalition in L1,
per-service in L5) and, when launchd has one, its bootstrap port as a
registered port (`posix_spawnattr_set_registered_ports_np`; the bootstrap
namespace arrives in L2). Launchd ignores SIGHUP, SIGINT and SIGTERM but keeps
SIGCHLD at `SIG_DFL`: setting SIGCHLD to `SIG_IGN` makes xnu reap every child
itself (`P_NOCLDWAIT`) so `waitpid` never reports an exit. Every spawn
attribute and `sigaction` result is checked, and a failed spawn cleans up.

The job wire: descriptor 3 (`JOBWIRE_FD`) is the child end of a socketpair
that xpcproxy marks close-on-exec and reads to EOF. The request is a 4-byte
magic `JOB1`, then frames of `{u8 tag, u32 LE length, payload}`, ending with a
zero tag and length. Tags in order: program, one frame per argv (at most 256),
one per env (at most 512), root directory, working directory, umask, uid,
gid, init-groups, user name, stdin, stdout, stderr, one 19-byte limit frame
per key (key, flags for soft, hard and "the hard one only lowers", two `i64`), nice, group list (16), and for an XPC
service the bundle's path (17), its name (18) and the client's audit token (19), which
need uid, gid and groups and exclude a program and arguments. Strings are at most 64 KiB and
the whole request at most 1 MiB; decode rejects anything else and leaves no
allocation. The parent end carries `SO_NOSIGPIPE` so an early xpcproxy exit
cannot kill process 1. Launchd queues the request on the channel and writes
what the non-blocking socket accepts at once; if the socket buffer is full it
keeps the remaining bytes and finishes the write, then shuts down its write
side, when kqueue reports `EVFILT_WRITE`, so a slow xpcproxy never blocks
process 1.

xpcproxy applies steps in this order, each failure reported at that step:
request read/decode, RootDirectory (`chroot` then `chdir("/")`), limits
(HardResourceLimits first, then SoftResourceLimits, each via
`getrlimit`/`setrlimit`), Nice, Umask, groups (`setgid`, then
`initgroups` for a named user, else the job's own group and no other; an empty list
would make xnu set the effective gid to 0), user (`setuid`, and a check that there is
no way back), WorkingDirectory, standard streams (stdin, stdout and stderr each use
their plist path or `/dev/null`, paths with `O_CREAT|O_APPEND`, mode 0644 under the
job's Umask, every open with `O_NOCTTY` so a session leader job cannot take the
console as its controlling terminal, and with `O_NONBLOCK`, which is cleared again, so
a pipe with nobody at its other end fails the step and does not hold the proxy; each
source is first moved above descriptor 2 with `F_DUPFD_CLOEXEC` so the `dup2` onto
0/1/2 replaces a different descriptor and clears close-on-exec), exec
(`posix_spawnattr_setflags(POSIX_SPAWN_SETEXEC)` then `posix_spawn`). A job of the
system's domain does first what needs root, which is the root directory, the limits
and the priority, and is its user before its directory is entered and before a stream
is opened (ADR-416): the kernel checks those paths for the job's user, as it checks
every path the job opens itself. So a job with `UserName` cannot have its output in a
directory that only root may write; the file, or its directory, has to be the user's.
Whether macOS follows a link at such a path for the user is R105; until that is
answered a link is followed with the user's rights. A job of a user's domain takes on its
account right after the hard limits, before any path is opened (ADR-416): groups, the login name
of its session (`setlogin`), user, and then its soft limits, which the kernel holds to what the user
may have. The job's own code never runs as root. User
and group names are looked up inside RootDirectory, because xpcproxy reads
the passwd/group files after `chroot`.

Failure versus the job's own exit: a failed step writes
`JOBFAIL <step> <errno>[ <reason>]\n` to fd 3 and exits 127 without exec. A successful
exec closes fd 3 (`FD_CLOEXEC`), so launchd reads EOF (0 bytes). But the channel ends in the
same way when something ends xpcproxy, so a job counts as set up only when the kernel has said
too that its process runs the program (`EVFILT_PROC` with `NOTE_EXEC`, watched before the request
is written). From then on an exit is the job's own, reported by its wait status. Launchd watches each parent end
in kqueue and frees the channel as soon as xpcproxy closes it, so running
jobs hold no channel (500 running jobs are tested). The channel table starts
at 64 slots and grows as needed (200 RunAtLoad jobs are tested), and a slot is
reserved before spawning so a process is never started without one and then
killed. When the platform still returns `EMFILE`, `ENFILE` or `EAGAIN` from
`spawn_job` (fds exhausted), launchd leaves the job waiting without blocking
and retries it on each event-loop wake, and at least once a second because
the slot may come back without one, until it starts. The jobs of the system and of
root go before those of users.

xpcproxy belongs to the user of its job before it runs the program, so that user can
stop it, and then it holds its channel for ever. launchd therefore sets up at most 16
processes of one user at a time, who wait in a queue of that user, and has room for
10,240 descriptors, which its jobs do not inherit. There is no deadline: what a user
holds up is their own. At close and at
reap launchd reads the channel to EOF: a non-empty record is a setup failure,
delivered as `spawn_fail(step, errno)` and never as an exit; a record that
does not parse is failure at step `request` with `EPROTO`; a process that ends with no
record and without having run the program is a failure at step `request` with `EPIPE`, which
counts as a shortage and may be tried again; anything else is the normal exit.

Process 1 never exits: a failed platform or runtime initialisation, and the
end of shutdown, enter a loop that reaps every child with `waitpid` and
pauses once none are left. The event loop blocks in `kevent` until a signal,
a channel event or the earliest timer deadline.

launchd opens the console with `O_NOCTTY` and writes its log there. If
`/dev/console` cannot be opened at startup, process 1 keeps `/dev/null` on
fds 0-2 and continues; it tries `/dev/console` again on every later log line
and switches to it once it opens. A job that opens `/dev/console` without
`O_NOCTTY` can take and revoke the console on close or exit, so console
writes then fail; launchd reopens `/dev/console` onto fds 1 and 2 and retries
the line.

Process 1 never waits for the console. Descriptors 1 and 2 are for the jobs that inherit
them, and a write there waits, as a job expects. What launchd itself says goes through a
second open file of the console with `O_NONBLOCK` (the flag belongs to the open file, so the
jobs' descriptors do not have it). A line goes out at once when the console has room. When
it has none, the line is kept whole in a store of 64 KiB (`console.c`), and launchd asks
kqueue (`EVFILT_WRITE`) to say when there is room again; if kqueue refuses that, it looks in
every turn of the loop, at the latest after 50 ms. Lines leave in the order in which they
came. When the store is full as well, the line is lost and counted, and the count is said
as soon as there is room for it: `[E] launchd: console: <n> lines lost`. The same store
holds the lines while there is no console at all.
Before launchd asks the kernel to end the machine, the console gets 500 ms to take what is
kept (L5): the last lines of a shutdown are the ones somebody wants to read. A console that
takes nothing in that time does not hold the end up.

launchd log lines: one line per event on the console, `[<level>] launchd: `
with level `I`, `N` or `E` (info, note, error), truncated to
`LOG_LINE_MAX` bytes. A console takes only so much in a second, so the lines of one second are limited. The
system has 100 of each level, which nobody can take from it. What a user's job or request is
about counts for that user, who has 5 lines and shares 60 more with all other users; from the eighth
user in one second on they count as one. The number that was lost is said with the first line after
that second: `launchd: user 501: 8935 log lines suppressed`, without the user for the system. Job lifecycle lines are `<label>: starting`, `<label>: throttled for
<n> ms`, `<label>: started pid <pid>`, `<label>: setup failed at <step>:
<errno>`, `<label>: spawn failed: <errno>`, `<label>: exited with status <n>`,
`<label>: exited on signal <n>`, `<label>: did not exit on SIGTERM; sending
SIGKILL` (once, when `ExitTimeOut` fires), `<label>: removing job pid <pid>`.
Shutdown is `signal <n>: stopping jobs`. A child whose parent already died is
reaped by xnu itself (`P_LIST_DEADPARENT` in `kern_exit.c`), so launchd never
sees a surviving orphan as `reaped pid <pid> (no job)`; the line remains only
for an unexpected wait result. Load
and plist lines name the file or key; no line contains environment values or
password data. `Tests/boot/smoke-launchd.sh` asserts these exact lines and
levels.

## Mach services and the bootstrap server (L2a)

This section is the design of L2a (ADR-252 to ADR-256). "XPC services (L2b)" below
adds `xpc_main`, service bundles and a domain for each client process.

### One loop, no second thread (ADR-252)

Every Mach port launchd watches is registered with kqueue as
`EVFILT_MACHPORT` and wakes the same serial loop as signals, children and
timers. The bootstrap port, the notification port and every service port held
by launchd are watched this way. No Mach receive or send blocks: `mach_msg`
is called only after kqueue reports a message and always with a zero timeout,
and a send that cannot complete immediately fails; its reply is dropped, every
port right and out-of-line region the reply carried is destroyed, and the
loop continues with the next event. One turn processes at most
`BOOTSTRAP_TURN_BUDGET` (64) messages or 64 KiB of inline message data,
whichever is reached first, then returns to kqueue so a flood cannot delay
reaping or a timer. The MIG server is generated by `[[generate]]` steps in
`Manifests/launchd/manifest.toml` that run `mig` on
`Libraries/libxpc/src/bootstrap_protocol.defs` (server half only, `-user
/dev/null`) and stage `bootstrap_protocol_types.h` into the build's `gen/`
directory; launchd never keeps a copy of the file. Before dispatch the server
checks the message size, that every port descriptor is one of the rights the
routine expects, and that names are NUL-terminated within the 128-byte field
and non-empty; every rejected request destroys the rights and out-of-line
memory it carried and replies with the routine's error.

### Ports and the kernel (ADR-253)

When a job with `MachServices` loads, launchd creates one **service port** per
name with `mach_port_construct(MPO_SERVICE_PORT | MPO_CONTEXT_AS_GUARD |
MPO_STRICT | MPO_ENFORCE_REPLY_PORT_SEMANTICS)`, the name in
`service_port_info`, and the endpoint id as guard context. It keeps the
receive right plus a separate `MAKE_SEND` right (so the receive right moves
out cleanly at check-in while launchd and senders keep a valid send right),
and registers the receive right with `EVFILT_MACHPORT | EV_CLEAR` without
receiving: when the event fires a message is queued and belongs to the
service, so launchd starts the job once (or asks the service state machine
for a start, which applies the throttle rules). launchd never reads that
first message. The system bootstrap port is constructed the same way with the
port domain (`XPC_DOMAIN_PORT`, 7) and installed with
`task_set_special_port(TASK_BOOTSTRAP_PORT)`; jobs inherit it from launchd
through the kernel's special-port inheritance.

Before a check-in reply moves the receive right to the job, launchd arms
`MACH_NOTIFY_PORT_DESTROYED` on the service port with
`mach_port_request_notification` and its **notification port** (constructed
with `MPO_NOTIFICATION_PORT | MPO_IMMOVABLE_RECEIVE | MPO_CONTEXT_AS_GUARD |
MPO_STRICT`, using the endpoint's guard). The reply carries the receive right
with `MACH_MSG_TYPE_MOVE_RECEIVE`. When the job (or any process holding the
right) dies, xnu's port-destroyed path queues the receive right itself, with
every unread message, as a `MACH_NOTIFY_PORT_DESTROYED` notification to
launchd's notification port and re-guards it. launchd finds the endpoint
from the notification port token (one notification port belongs to one
service port), adopts the returned right under the same token, registers it
with kqueue again, and if messages are queued asks the state machine to start the job again under the normal
throttle. launchd keeps a send right of its own for every service port. That
right holds the port's name in launchd's space while a job has the receive
right, so the port always returns under the name it was made with; xnu panics
when it does not (`ipc_right_copyout_recv_and_unlock_space`). When kqueue
refuses to watch a returned port, launchd logs it and tries again on every turn
of its loop. Senders never lose their send right: the port object stays alive
and the same send right stays valid across check-in, death and return.

The notification port is never sent to a job. Notifications are accepted only
when they arrive on the notification port and their audit token is all zeros
(the kernel's sender); anything else is destroyed and ignored, so a forged
notification from a user process changes no state.

### Endpoint state, death, check-in and message order (ADR-253)

Each registered name has one endpoint owned by one job. State:

| State | launchd holds receive right | job holds receive right | meaning |
| --- | --- | --- | --- |
| `held` | yes | no | watching for a message; may already have one queued |
| `moved` | no | yes | job checked in; notification armed |
| `returned` | yes | no (old child maybe unreaped) | port came back through the notification |
| `gone` | - | - | job removed; entry erased |

The endpoint also records `child_live` (whether the job's unreaped child
exists) and `pending_start` (a message is waiting and the job should start).
A new instance starts only when `held`/`returned`, `!child_live` and
`pending_start` are all true; then `EV_MESSAGE` is delivered to the service
state machine, which applies throttling. This yields every order:

| Event order | Result |
| --- | --- |
| message while `held` | `pending_start`; start once if no child |
| check-in while `moved` | second check-in: `BOOTSTRAP_SERVICE_ACTIVE` |
| check-in while `held` | move to `moved`; clear `pending_start`; arm notification first |
| child reaped, then port returned | stays `moved` until returned, then `returned`; start if messages queued |
| port returned, then child reaped | `returned` waits for `child_live` to clear; then start if messages queued |
| dies before check-in, messages queued | port never left launchd; `pending_start` remains; start after reap, under throttle |
| dies before check-in, no message | no start |
| message arrives while `moved` | belongs to the job; `pending_start` set so a queued message is not lost if the job dies before reading it |

A removed job destroys its held send/receive rights (or, if the port is with
the child, marks the endpoint `gone` so the returned right is destroyed on
arrival without a restart).

### Identity and ownership (ADR-254)

The caller is the audit token in the received message trailer
(`MACH_RCV_TRAILER_AUDIT`), never a payload field. A caller's pid is the pid
in its audit token. `xpcproxy` `exec`s into the job without changing the pid,
so the job process is matched against the pid of an **unreaped child of
launchd** (`service.pid`, which persists until `waitpid`). Only that pid may
check in, and only a name its own job declared; a different job, a child of
the job (whose pid is not a launchd child), or a process that never was a
launchd child gets `BOOTSTRAP_NOT_PRIVILEGED`. A job's own descendants may
look up names and connect; they cannot check in or register a system name.
When two jobs declare the same name, the first keeps it and the second is
logged (`<label>: service <name> already registered by <label>`); the second
job loads without that name and its check-in gets
`BOOTSTRAP_NOT_PRIVILEGED`. Look-up resolves to the first endpoint.

### Protocol results

`bootstrap_protocol_server` dispatches the six routines. Unsupported message
ids get `MIG_BAD_ID` as generated; malformed messages get `MIG_BAD_ARGUMENTS`
or `KERN_INVALID_ARGUMENT` and change nothing.

| Call | Result |
| --- | --- |
| `create_server` | not generated (id 400 is an empty slot in the server table, as the .defs skips it in L2a): the generated server replies `MIG_BAD_ID`; user domains are L3 |
| `check_in(name, port)` | success (`0`) with a move-receive descriptor; `UNKNOWN_SERVICE` if there is no endpoint with that name; `NOT_PRIVILEGED` for a non-owner pid, a descendant of the job, or a process that is not an unreaped launchd child; `SERVICE_ACTIVE` if that job already checked in and holds the port; `NO_MEMORY` on allocation failure; `BAD_COUNT` if the message carries a port where none is expected or lacks the reply structure |
| `register(name, port)` | root-registered alias, see below; `NOT_PRIVILEGED` unless the caller is a live unreaped launchd child (or launchd itself) running as uid 0; `SERVICE_ACTIVE` if the name exists; `KERN_INVALID_ARGUMENT` for an empty, non-NUL-terminated or over-long name; `NO_MEMORY` on allocation failure |
| `look_up(name, flags, target)` | send right to the service; `UNKNOWN_SERVICE` if absent, hidden by `HideUntilCheckIn`, excluded by the privileged flag, or asked in a per-process domain that does not exist in L2a; `NO_MEMORY` if the port right or reply cannot be made |
| `parent` | send right to the system bootstrap port for any caller that reached it; `NO_MEMORY` if the right cannot be copied; `NO_CHILDREN` only from pid 0/kernel callers which have no parent |
| `swap_integer` | see vproc below; `KERN_INVALID_ARGUMENT` for keys or directions the spec does not define |
| `switch_session` | always `BOOTSTRAP_NOT_PRIVILEGED` in L2a (sessions are L3); never success |

`BOOTSTRAP_NO_MEMORY` is returned for every failed allocation and the state is
unchanged (the allocation is made before any right moves or table entry is
inserted).

### Flags, names and look-up kinds (ADR-255)

- `HideUntilCheckIn`: the name is absent from look-ups until the owner job
  first checks it in; the owner can still check in by name. Once visible it
  stays visible across restarts (pending-probe for macOS behaviour on restart).
- `ResetAtClose`: follows `launchd.plist(5)`. When the job releases the
  receive right (port-destroyed), launchd releases the old port and creates a
  new service port under the same name, returns the endpoint to `held`, and
  the next message starts the job again. Clients holding a send right to the
  old port get a port-death notice. It does not send `SIGTERM`. Without the
  key the returned receive right is adopted under the same endpoint.
- Privileged look-up (`BOOTSTRAP_PRIVILEGED_SERVER`): only services whose job
  runs as root (system uid 0, launchd root) answer; others are
  `UNKNOWN_SERVICE`. An unflagged look-up sees both.
- `register`: local alias added to the endpoint table for a privileged job;
  it holds a copy of the supplied send right and is removed when the
  registering job exits. `register` of a name that is in any job's
  `MachServices` is `SERVICE_ACTIVE`.
  A right that may not be sent on (of a connection, notification or reply
  port) is `KERN_INVALID_RIGHT` (ADR-419): handing it out would end launchd.
  One port may be registered under several names, by one job or by several. launchd then has
  one Mach name for it, and the kernel keeps one dead-name request for a name. So launchd
  finds the registrations by that Mach name: when the port dies, every one of its names goes,
  and when the registration goes that the kernel's request was made for, the request is made
  again for one that is left. What the kernel has said to a notify port is read before that
  port is given up, so no reference to a dead name stays in launchd.
- A request with a reply right that is no send-once right is destroyed
  unanswered (ADR-418).
- Per-process look-up by target (flags `BOOTSTRAP_PER_PID_SERVICE` or a
  nonzero target) never resolves a system name; see "The per-process domain".
- User/session domains (`user/<uid>`, `gui/<uid>`), per-user
  look-up flags and `create_server`: L3. Until then
  `create_server` and the per-user flags return `NOT_PRIVILEGED` or
  `UNKNOWN_SERVICE` as listed above, never success.

### vproc: `swap_integer` and `switch_session` (ADR-256)

`Docs/spec/vproc-priv.md` defines only `vproc_swap_integer(NULL,
VPROC_GSK_IS_MANAGED, NULL, &out)` (query, key 5): launchd answers success
with `out = 1` when the audit token's pid is a live unreaped child of
launchd (a job it manages), and `out = 0` otherwise, changing no state.
`inval` must be null/in-key zero for that query; setting another key, any
defined mutation key (state, transactions, priority, ...), and
`switch_session` are not implemented in L2a and return
`KERN_INVALID_ARGUMENT` (mapped by `bootstrap_strerror` to a failure), never
success without doing the work. `switch_session` returns
`BOOTSTRAP_NOT_PRIVILEGED`. A future phase that implements a key replaces its
error with the real action and its test.

### Pending probes on the Mac

Recorded in `Tests/probes/launchd-probe.sh`; not guessed:

1. Whether a `HideUntilCheckIn` name becomes hidden again after the job
   exits and launchd returns the port to `held`.
2. Whether macOS 26.5 sends a port-death notice to old send-right holders
   on `ResetAtClose` exactly as `launchd.plist(5)` describes (we implement
   port-destroyed, recreate the name and release the old port).
3. Whether `bootstrap_parent` on the system bootstrap returns the same port
   on macOS 26.5 (we return a copy of the system bootstrap port).
4. Whether a non-owner process that is a child of the job gets
   `BOOTSTRAP_NOT_PRIVILEGED` or `BOOTSTRAP_UNKNOWN_SERVICE` from
   `check_in`.
5. Whether `bootstrap_look_up2` with a nonzero target pid and the per-pid
   flag returns `BOOTSTRAP_UNKNOWN_SERVICE` or `BOOTSTRAP_NOT_PRIVILEGED` in
   the system domain.
6. The exact error `bootstrap_register` returns for a non-root caller
   (`NOT_PRIVILEGED` vs. `UNKNOWN_SERVICE`).

## XPC services (L2b)

An XPC service is a program in a bundle, `<name>.xpc`, inside an application or a
framework. It has no launchd property list. Its own `Info.plist` describes it
(`xpcservice.plist(5)`), and launchd runs one instance of it for each client.
`BundleProgram` has nothing to do with it: `launchd.plist(5)` gives that key to
property lists an application installs with `SMAppService`, with a path relative to
the application.

### Who does what (ADR-257, ADR-258)

| Step | Where | What it may trust |
| --- | --- | --- |
| Find the bundle of a name | libxpc, in the client | its own files, with its own rights |
| Create the name, start on a message | launchd | the audit token, nothing else of the request |
| Read and check the bundle, then run it | `xpcproxy`, a process of its own | the token and the path from launchd, the files after the checks below |

launchd opens no file for a client and looks at no path. A bundle on a dead network
disk or a damaged `Info.plist` can hold up or end one `xpcproxy`, never process 1.
The client gains nothing by sending a wrong path or name: what runs has the client's
own rights, in the client's own domain, and `xpcproxy` refuses a bundle that is not
the client's.

### The per-process domain (ADR-257)

- Key: the pid **and** the pid version of the audit token. A pid that is used again,
  or a program that called `exec`, has another version and never meets the domain
  that was there before.
- Created by the first `look_up_bundle` (407) of a client. Before it is entered,
  launchd watches the process (`EVFILT_PROC`, `NOTE_EXIT | NOTE_EXEC`) and then
  compares its pid version (`PROC_PIDUNIQIDENTIFIERINFO`), so a client that ended in
  between leaves nothing behind. The watch is on a kqueue of its own: an exit waits
  in the kernel and needs no memory of launchd's.
- Ended when the client exits or calls `exec`: the domain leaves the index at once,
  its names are destroyed, its services get SIGTERM and after `ExitTimeOut` SIGKILL,
  and the last one that is reaped frees the record.
- Limits: 64 services for a client; 1024 private services for a user, counting those
  that are still ending, 8192 for root. For a user it is a quarter of
  `kern.maxprocperuid` when that is less: launchd starts services as root, where the
  kernel's own limit does not count, and its jobs need processes too. Above it:
  `BOOTSTRAP_NO_MEMORY` and one log line.

Every name has a scope (`endpoint_add_owner`): 0 for the system's, the domain's id
for a private one. The rules:

| Request | Order |
| --- | --- |
| `look_up`, no flag | the caller's own domain, then the system |
| `look_up`, `BOOTSTRAP_PRIVILEGED_SERVER` | the system only: a private name never hides a system name |
| `look_up`, `BOOTSTRAP_PER_PID_SERVICE`, target 0 or the caller's pid | the caller's own domain only |
| `look_up` with the pid of another process | `BOOTSTRAP_UNKNOWN_SERVICE`, also for root, whether it exists or not |
| `look_up_bundle` | the caller's own domain; creates the name there when it is new |
| `check_in` of a private service | the domain the service belongs to |
| `register` from a private service | refused, as from any job that is not root |

A service in a client's domain is a client itself: services in its own bundle get a
domain that belongs to it. L3 puts `user/<uid>` and `gui/<uid>` between the two steps
of the first row; `struct domain` has the kinds for it.

### `look_up_bundle` (407)

In: the name (1 to 127 bytes) and the bundle's path (absolute, up to 1023 bytes, no
`.` or `..` or empty component, last component ending in `.xpc`). Out: a send right.
For a name the domain has, the path must be the one it was created with, else
`BOOTSTRAP_NOT_PRIVILEGED`. The service is created in state `loaded`, and its program
starts with the first message, like any `MachServices` name.

### Checks of xpcproxy (ADR-258)

`xpcproxy` gets the path, the name, the client's audit token, its uid, gid and
groups. It takes on the client's uid, gid and groups before it opens anything, and
then, with `openat` and `O_NOFOLLOW` for each component:

1. The client's program is the one of the token (`proc_pidpath_audittoken`, which
   compares the pid version). Its main bundle is `<X>` when the path is
   `<X>/Contents/MacOS/<program>` and `<X>` ends in `.app`, `.xpc` or `.bundle`.
2. The bundle is below the client's main bundle, or in the `XPCServices` directory of
   a framework in `/System/Library/Frameworks`, `/System/Library/PrivateFrameworks`
   or `/Library/Frameworks`.
3. From there down to the program, every directory and file is a real one, no
   symbolic link, and not writable by group or others. Its owner is root, or, below
   the client's main bundle, the owner of the client's program: who can change that
   program needs no service to act for the client. When the client changed its ids
   since it was executed (`P_SUGID`), its program proves nothing: a user can link a
   set-user-ID or set-group-ID program of root into a bundle of their own. With a
   set-group-ID program that user even is the client, by uid, and has a group that is not
   theirs, which the service would get too. Only root is a good owner then.
   Every directory above, from `/` on, belongs to root, to the client or to that owner (only
   to root when the client changed its ids),
   and is not writable by others, nor by a group except `admin` (80), unless it is sticky.
   Whoever can rename one of them could replace the bundle between the check and the
   start, and later the libraries that the service loads by path.
4. `Contents/Info.plist` is at most 1 MB and parses within the limits of `plist.c`.
   `CFBundleIdentifier` is the name, `CFBundlePackageType` is `XPC!`, and
   `CFBundleExecutable` is one file name.
5. The program is a regular file, in `Contents/MacOS`.

Only mode bits count; access control lists are not read. A framework inside another
framework's `Frameworks` directory counts as a framework.

A refusal is final for the life of the client: launchd destroys the name, the client
hears `XPC_ERROR_CONNECTION_INVALID`, and later look-ups of the name in that domain
get `BOOTSTRAP_UNKNOWN_SERVICE`. launchd logs one line with the step, the errno and the
reason in words (`setup failed at bundle: 22 (CFBundlePackageType is not XPC!)`). Not a
refusal are a shortage (`ENOMEM`, `EAGAIN`, `EMFILE`, `ENFILE`) and an `xpcproxy` that
something killed before it read its request (`EPIPE`): the start is tried again under the
throttle. `ESRCH`, the client has ended, is logged as information.

Each service keeps the uid, gid, groups and token that its client had when it asked for
that service. A client that gives up its privileges gets no new service with the old
ones, and does not find the ones it has: only root, or the same effective uid and gid,
reach a service by name. A send right it already holds stays a send right.

### Keys of the `XPCService` dictionary (ADR-259)

| Key | L2b | Reason |
| --- | --- | --- |
| `ServiceType` = `Application` (default) | yes | one instance for each client |
| `ServiceType` = `User`, `System` | refused | one instance for a user or the machine belongs in `user/<uid>` and `system`; `User` comes with L3. `System` is for system frameworks and there is none yet |
| `EnvironmentVariables` | yes | strings only, 256 and 512 KB at most; an `XPC_SERVICE_NAME` there is ignored |
| `RunLoopType` = `dispatch_main` (default), `NSRunLoop` | yes | read by `xpc_main` in the service |
| `JoinExistingSession` | yes | false (default): a new audit session; true: the client's |
| any other key | ignored | it may be for a newer system; the service still runs |

A key of a wrong type, or an unknown value of a key above, refuses the bundle.

### The service's process

- Environment: launchd's own, `HOME`, `USER`, `LOGNAME` and `SHELL` of the user's
  account, then `EnvironmentVariables`, then `XPC_SERVICE_NAME`, which every job of
  launchd gets (its label, or the name of the XPC service). Nothing of the client's
  environment is passed on.
- Audit session: with `JoinExistingSession`, the client's, taken with
  `audit_session_port` and `audit_session_join`. `setaudit_addr` would open a new session
  under the old number when the client's has just ended. Without it, a new one.
- Groups: the client's list with its gid first, where xnu keeps the effective gid.
- Working directory `/`, standard input, output and error `/dev/null`, a new session
  and process group.
- It may start 5 times in one `ThrottleInterval` (10 s) without waiting (ADR-260):
  a service that a message killed must answer the next one at once, and one that dies
  every time must not take the processor.

### `xpc_main` (ADR-261)

`xpc_main` takes the name in `XPC_SERVICE_NAME`, checks it in, makes a listener on
the main queue and calls the handler once for each new peer, on the main queue, as
`xpc_main(3)` says. Then it runs `dispatch_main`, or the main run loop for
`RunLoopType` `NSRunLoop`. It never returns. Without the variable, or when launchd
refuses the check-in, the program was not started as a service: one line on standard
error, then `abort`.

### Pending probes on the Mac (R26)

`Tests/probes/launchd-probe.sh` asks a Mac about these; until its results are merged
each statement is ours and `pending-probe`:

| Statement | Check |
| --- | --- |
| five starts in one `ThrottleInterval` without waiting | `xpc-restart` |
| SIGTERM, then SIGKILL after `ExitTimeOut`, when the client ends | `xpc-exit` |
| who sees a private name: no flag, `BOOTSTRAP_PER_PID_SERVICE`, another pid | `xpc-lookup` |
| a service does not see its siblings | `xpc-sibling` |
| `xpc_main` outside a service: one line, then `abort` | `xpc-main` |
| environment, working directory, session and process group | `xpc-info` |
| audit session with and without `JoinExistingSession` | `xpc-session` |
| an unknown key does not stop the service | `xpc-key` |
| the name is `CFBundleIdentifier` | `xpc-identifier` |

Not asked yet: a bundle that its group can write, unknown values of `RunLoopType` and
`ServiceType`, services of nested frameworks, the process type of a service.

## Domains and `launchctl` (L3)

This section is the design of L3 (ADR-410 to ADR-417). What the public man pages
`launchctl(1)` and `launchd.plist(5)` do not settle is marked `pending-probe` below.

### Domains (ADR-410)

| Target | Made by | Parent | Owner | Ended by | Session type |
| --- | --- | --- | --- | --- | --- |
| `system` | launchd at its start | none | root | shutdown (L5) | `System` |
| `user/<uid>` | `bootstrap user/<uid>` by root or that uid; `bootstrap gui/<uid>`; `switch_session` by root | `system` | the uid | `bootout`; refused with `EBUSY` while `gui/<uid>` is there | `Background` |
| `gui/<uid>` | `bootstrap gui/<uid>` by root | `user/<uid>`, made when it is missing | the uid | `bootout` by root or that uid | `Aqua` |
| `pid/<pid>` | the first look-up of a bundled XPC service (L2b) | the domain of the client | the client | the client's end | none |

`login/<asid>` and `session/<asid>` are answered with "not supported" until there are
login sessions (L6). At most 256 user and gui domains exist, 1024 services in each and
4096 in `system`; a refusal says which limit it was.

A process belongs to the domain whose bootstrap port it holds. launchd has one receive
right for each of `system`, `user/<uid>` and `gui/<uid>` and gives a send right to it to
every job of that domain when it starts it; programs that the job runs inherit it. The
port says which names a process sees and nothing else: rights come from the audit token
(ADR-254). A request on the port of a `user` or `gui` domain whose effective uid is neither
root's nor the domain's is treated as if it came on the port of `system`, so a right that
was sent to a stranger, or kept by a process that changed its user, shows nothing.

Look-up goes to the caller's own domain, then to the domain of the port, then to its
parents up to `system`. `BOOTSTRAP_PRIVILEGED_SERVER` looks in `system` alone and finds
only jobs of root there, so no other domain can stand in for a system name.
`bootstrap_parent` gives the parent's port to root and `BOOTSTRAP_NOT_PRIVILEGED` to
everybody else. `switch_session` gives root the port of `user/<uid>`, which it makes when
it is missing; anybody else gets `BOOTSTRAP_NOT_PRIVILEGED`. The uid is the caller's audit
user, which `login(1)` sets before it gives up root, and without one its real uid.

A label is 1 to 255 printable ASCII characters without `/`. A job with another one is refused
when it is loaded, because no target could name it.

Jobs of `user/<uid>` and `gui/<uid>` run with that uid, the account's group and its
groups (ADR-416). `UserName`, `GroupName`, `RootDirectory`, `HardResourceLimits` and a
`Nice` below 0 are for the system domain: in another they are ignored with a log line. `HOME`,
`USER`, `LOGNAME` and `SHELL` come from the account unless the domain or the job sets them. A
uid without an account cannot run a job: its set-up fails at `user`.

An XPC service of `pid/<pid>` gets the bootstrap port of the domain that its client's port
belonged to.

Ending a domain ends its children first, then its services like `bootout` of each. The
domain is refused to new requests from the start of its end; its name is free again when
its last service has been reaped, and until then making it is `EBUSY`. `system` does not end
(`ENOTSUP`). A job with `ExitTimeOut` 0 that
does not end on SIGTERM is never killed by launchd, as `launchd.plist(5)` says, so its domain stays in
that state. `print` and `kill` still reach the jobs of such a domain, for root and its owner:
`launchctl kill SIGKILL gui/501/<label>` ends it. Every other request says that there is no such
domain. At shutdown such a job has the deadline of its state like any other.

### Which jobs a domain takes (ADR-411)

`LimitLoadToSessionType` is a string or an array of strings out of `System`, `Aqua`,
`Background`, `LoginWindow` and `StandardIO`. A job without it, in a domain other than
`system`, is for `Aqua`. `system` does not look at the key. A job whose list has not the
domain's type is not loaded and the caller is told so. An unknown string is logged and
fits no domain. A key of another type refuses the job: guessing could start it where its
author did not want it.

launchd opens no file for a request. `launchctl` reads the property list, with the rights
of who runs it, and sends its bytes; launchd parses them within the limits of `plist.c`.
Who may bootstrap into a domain may run any program there anyway, so it adds nothing for
launchd to know the file. The checks of owner and mode that keep a user from handing a job
to root are `launchctl`'s, as it acts for root.

When root names a path for a domain of a user (`user/<uid>` or `gui/<uid>`), `launchctl` opens
the directory and each file with that user's rights, as it does for the standard directories of
the user. With root's rights, a name that the user put into a directory of theirs could show
them a file that only root may read.

`bootstrap user/<uid>` or `bootstrap gui/<uid>` without a path makes the domain. Then
`launchctl` sends what is in `/System/Library/LaunchAgents`, `/Library/LaunchAgents` and
`Library/LaunchAgents` in the account's home, one job at a time; launchd takes those that fit
the domain. A home can be on a slow or a broken disk, which then holds up `launchctl` alone.

### The control protocol (ADR-412)

A request is one dictionary in the wire format of `Docs/spec/libxpc.md`, sent to the
bootstrap port with a send-once reply port, as `xpc_pipe_routine` does. Its message id
`0x58504331` tells it from the MIG routines. No service name is needed, the port says the
domain that short targets mean, and the reply never waits for anybody: it goes to a
send-once right with a time-out of 0, and when it cannot be sent it is dropped.

The payload of a request is always inside the message, whatever its size, and a request that
is complex is dropped. Memory that came out of line is read through its sender's pager, so a
file on a slow disk, or one that was cut short, could make launchd wait or fault. The payload
of a reply is out of line, as libxpc expects, in whole pages with nothing else in them: a receiver
gets the pages, not only the bytes.

| Limit | Value | Over it |
| --- | --- | --- |
| request | 1 MB and 64 KB for the frame, 16 levels, 8192 values | `EMSGSIZE`; a message that is over the whole limit is dropped by the kernel, with its reply right |
| reply | 1 MB | `truncated` is true and the list ends at a whole entry |
| requests in one turn of the loop | 16 | the next turn |
| requests that wait for an event | 256, 16 for one uid but root, and 32 places that only root takes | `EAGAIN` |

Rights and memory in a request that launchd does not expect are destroyed. Every request
has `version` (uint64, 1), `op` (string) and, but for a few, `target` (string). An unknown
version is `EPROTONOSUPPORT`, an unknown op `ENOTSUP`, an unknown key is ignored, and a
known key of a wrong type is `EINVAL`. Every reply has `version`, `error` (int64, 0 for
success, else a number that `launchctl error` explains) and, when there is more to say,
`reason` (string).

| `op` | Further keys of the request | Further keys of the reply |
| --- | --- | --- |
| `bootstrap` | `plist` (data) for a service, none for a domain; `force` (bool) | `label`, `disabled` (bool) |
| `bootout` | none | none; answered when the process is gone |
| `enable`, `disable` | none | `saved` (bool) |
| `kickstart` | `kill` (bool) | `pid`; answered when the process runs |
| `kill` | `signal` (int64) | none |
| `print` | none | `domain` or `service` (below) |
| `print-disabled` | none | `services` (dictionary of label to bool, true for disabled); `problem` (string) and `problem_error` (int64) when settings of the file do not count |
| `blame` | none | `because` (string) |
| `list` | `label` (string, optional) | `services` (array) or `service` |
| `setenv`, `getenv`, `unsetenv` | `name`, `value` (strings) | `value` |
| `limit` | `name`, `soft`, `hard` (uint64, optional) | `limits` (array) |
| `submit` | `plist` (data) | `label` |
| `remove`, `start`, `stop` | `label` (string) | none |
| `wait-exit` | none | `pid`, `status`, `signal` (int64), `reason_space`, `reason_code`, `ran_ms` (uint64), `by_launchd`, `timed_out` (bool), when the process has ended |
| `reboot` | `mode` (string) | none: `ENOTSUP` until L5 |

`bootstrap` with a `plist` needs no `target`: without one the job goes into the domain that a
short target means. `force` is `launchctl load -F`: the job may start although its property
list or the saved word disables it, until it is loaded again; the saved word does not change.
A job whose names find no memory is not loaded.

Numbers that are not in the tables: `EALREADY` for a domain that exists and for the start of a
`LaunchOnlyOnce` job that has run; `ENOSPC` for too many domains or services; `ESHUTDOWN` while
launchd shuts down; `ESRCH` for `stop` and `kill` of a job without a process; `ENOENT` for a
variable that is not set; `ECANCELED` for who waits when somebody else stops or disables the
job; `EPROTO` for a body that is not what its header says. A header that cannot be read gets no
answer: its reply right is destroyed.

`print` describes the state in one turn of the loop, so it is one consistent picture. A
service has `label`, `domain`, `state`, `program`, `arguments`, `pid`, `runs`, `crashes`,
`last_exit_status`, `last_exit_signal`, `last_exit` (in words), `because`, `throttle_ms`, `exit_timeout_ms`,
`disabled`, `endpoints` and `environment`; a domain `target`, `type`, `parent`, `services`
(label, pid, last status), `endpoints` and `environment`. launchd sends values, `launchctl`
makes the text.

`wait-exit` names a service and is answered once, when the next process of it that ran its
program has ended: the one that runs, or the first that is still to come. `status` is -1 for an
end by a signal, and `reason_space` and `reason_code` are the kernel's words (`sys/reason.h`), 0
when it said none. It waits as long as the job runs. `MANAGE_NO_SERVICE` (113) says that the job
was removed without such an end, `ECANCELED` that launchd shuts down. Who must not miss the end of a
short job submits it without `RunAtLoad`, sends `wait-exit`, and then starts it: launchd reads the
requests of one port in their order. The start says whether the program could run; if not, the one
who waits removes the job, which ends the wait. These requests count with `events-next` and
`activity-next`, at most 512 for a uid other than 0. One whose client is gone stays until the job
ends.

### Who may do what (ADR-413)

The default is to refuse. "Owner" is a caller whose effective uid is the domain's.

| | root | owner of `user` or `gui` | everybody else |
| --- | --- | --- | --- |
| make `user/<uid>` | yes | yes | `EPERM` |
| make `gui/<uid>` | yes | `EPERM` | `EPERM` |
| `bootstrap`, `submit` a service, `bootout`, `remove`, `enable`, `disable`, `kickstart`, `kill`, `start`, `stop`, `wait-exit` | yes | yes | `EPERM` |
| `setenv`, `unsetenv`, `getenv` | yes | yes | `EPERM` |
| `print`, `print-disabled`, `blame`, `list` | yes | yes | `system`, without `environment` and `arguments`; another uid's domain: `EPERM` |
| read `limit` | yes | yes | yes |
| set `limit`, `reboot` | yes | `EPERM` | `EPERM` |
| `print` in `pid/<pid>` | yes | `EPERM` | `EPERM` |
| anything else in `pid/<pid>` | `ENOTSUP` | `EPERM` | `EPERM` |

Rights are checked before anything is looked up, and `EPERM` for a domain of another user
comes whether it exists or not. So `pid/<pid>` is for root alone: who owns it is known only after
a look-up. Nothing is protected from root.

### Limits (ADR-415)

`launchctl limit` sets what the jobs that start from now on get when their property list does
not say a limit: `xpcproxy` applies it. launchd's own limits never change. A soft limit above
the hard one is `EINVAL`, one number stands for both, and no limit is -1. `limit` without a
number says what a new job would get.

A property list can give one of the two numbers and `launchctl limit` the other. When the soft one
is then above the hard one, it is lowered to it, as `setrlimit(2)` would refuse the pair.

A user's job with a soft limit of processes never gets more than `kern.maxprocperuid`, wherever the
number comes from. To give users more, raise that value.

A job of a user's domain has a property list that the user wrote, and `xpcproxy` sets hard limits
as root. So a hard limit from such a property list only lowers: it is held to what root set with
`launchctl limit`, and where root set nothing, to the hard limit the job inherits from launchd. The
job gets no hard limit that a process of that user could not have set for itself. Its soft limit
comes down with it.

### What one user can take (ADR-417)

A user's jobs use memory, ports, descriptors and processes of launchd, which everybody needs. So
the jobs of `user/<uid>` and `gui/<uid>` and the XPC services that run for the uid count together:

| What | Limit | Over it |
| --- | --- | --- |
| the strings of one definition, in every domain | 704 KB, so that it fits in the request to xpcproxy with all the variables its domain can get (`jobwire.h`) | `ENOSPC` |
| the text of all definitions and their records | 16 MB | `ENOSPC` |
| `MachServices` names | 4096 | `ENOSPC` |
| processes that launchd started | half of `kern.maxprocperuid`, 1024 at most | the job waits until one ends |
| processes that xpcproxy still sets up | 16 | the job waits until one is done |

The jobs that wait are a queue of the user's own, in their order, and one of them tries again
whenever a process of that user ends or is set up. The queue for a system without a free process is
two others, for the system and for users, and the system's goes first, so a user without room
holds up nobody else. A start that comes from elsewhere, such as
an expired throttle, goes behind those that wait. A start that fails is not tried again for at least
a second, whatever `ThrottleInterval` says. xpcproxy has no deadline. It opens the
streams of a job without waiting, so a `StandardInPath` that is a FIFO without a writer does not
hold it; a disk that does not answer can, and such a job stays in one of 16 places. The
kernel's own limit does not help here, as launchd starts processes as root. Root's jobs have none of
these limits.

### Enabled and disabled (ADR-414)

`enable` and `disable` set an override for a label in `system`, `user/<uid>` or
`gui/<uid>`; the last two share one set for the uid. It wins over the `Disabled` key,
exists without the service, and lasts. `disable` does not stop a running job.

The file is `/private/var/db/com.apple.xpc.launchd/disabled.plist`, and `disabled.<uid>.plist`
for a user: a dictionary of label to boolean, mode 0644, owner root. A set has at most 4096
labels and its file at most 1 MB, which about 3650 labels of the greatest length fill; more is
`ENOSPC`.

launchd never waits for a disk. It keeps the sets in memory, and `/usr/libexec/launchd_state`,
a program of its own that launchd starts for each change, writes the file: a new file beside it,
`fsync`, `rename`, `fsync` of the directory. One runs at a time; changes that come meanwhile go
into one next write. The answer to `enable` or `disable` comes after the write that has the
change, with `saved` false and the reason when it failed, for example on a read-only disk, and
`launchctl` then says that the setting will be lost at the next restart. After a failure the
next change writes the whole set again.

The program has 20 s. Then it is killed and who waits hears `ETIMEDOUT`. A process that waits
for a broken disk can outlive that signal and still change its file, so until it is reaped no
other one starts, and every request that needs the disk fails at once.

`launchd_state read <name>`, `launchd_state read-previous <name>` and
`launchd_state write <name> [aside]` take a name without a path. The bytes go through a pipe, a length of 8 bytes (big-endian) before them, so that a cut
input is never written. The new file is `<name>.new-<16 hex digits>`.

A file is read once, when its set is first needed: `disabled.plist` at the start of launchd, a
user's by `launchd_state` before the domain takes services. One that is damaged, too large, not
root's or writable by others counts as empty, and launchd starts all the same. The next write keeps it
as `<name>.damaged`, and moves what is there and cannot be replaced, such as a directory, to
`<name>.damaged-<16 hex digits>`. When nothing can keep it, the setting is saved all the same: what
the user asked for counts more than a file that nobody can use. A file with entries of no use, as one
without a valid label, is kept in the same way, and its other entries count. A second link to the file is
no reason to refuse it, as `link(2)` needs no right on the file. The log and `print-disabled` give
the reason as long as settings of the file do not count.

Two copies are kept, so that one bad file does not enable everything that was disabled. A write
of a set that was read from a good file first gives that file a second name, `<name>.previous`,
with `link(2)` and one `rename(2)` over the older copy, and only then renames the new file to
`<name>`. After a crash at any step `<name>` is the old or the new file and `<name>.previous` is a
file that was good. A file that was not good never becomes the previous copy: it is kept as
`<name>.damaged`, as above, and the previous copy stays. A file system without links, or without
room for one, keeps the older copy, and the write goes on.

When `<name>` is there and cannot be used, launchd asks once for `<name>.previous`, which is
checked like the file itself. A good one is the set, the log says that the last change may be
missing, and the next write puts a good file under `<name>` again and keeps the bad one as
`<name>.damaged`. When both are bad, or there is no previous copy, the set is empty, as above.
When only `<name>` is missing, `launchd_state read` gives the previous copy in the same run: a
start without any file costs no second program, and nothing in the log says that the copy was
used. Who wants a set to be empty removes both files. The system's own file is read by launchd
itself at its start, and so is its previous copy. Keeping the copy costs each write one more
sync of the directory.

Any other error (no process, descriptor or memory left, the 20 s, a disk that fails to read) says
nothing about the file. It is reported, the domain takes services and none of its labels count,
but nothing is written over the file: the next `enable` or `disable` reads it first and adds what it
has, and when that fails too the command says so. `launchd_state` has exit statuses of its own (200 to
202) for a file that is missing, not to be believed or too large, so that a program that did not start
or ended for another reason is not mistaken for one of these. While launchd shuts down, `enable` and
`disable` are `ESHUTDOWN`. Known limit: when the write that
renames it fails only in its last `fsync` of the directory, the next write renames our own new
file to the same name, and the damaged one is lost.

### Answers that wait

`bootstrap` and `submit` answer when the job is ready: each of its paths was looked at once, so no
later change is missed, and its sockets are there or have failed. After 5 s the answer comes anyway,
since a path can hang for ever; it says that the job is loaded, which is true, and no more. The same
holds without room for one more waiting request.

`bootout` and `remove` answer when the process has been reaped, `kickstart` when the program
runs or could not be started, `enable` and `disable` when the state is written. Such a request
is a record on the service it waits for, with the reply right and a deadline: the service's
`ExitTimeOut` (10 minutes at most) and 5 s, or 30 s. At the deadline the answer is `EINPROGRESS`. When the service
goes, everything that waits for it is answered. No command says that it did what it did not do.

### `launchctl`

`Commands/launchctl` sends requests and prints. It holds no rights of its own: no set-user-ID
bit, no entitlement. The commands are those of `launchctl(1)` that the checklist names; every
other one of the man page ends with "not supported" and status 1, never with silence. Short
targets of the older commands (`load`, `unload`, `start`, `stop`, `list`, `submit`, `remove`,
`setenv`, `getenv`, `unsetenv`) mean the caller's domain: `system` for root, else the domain of
the bootstrap port.

The exit status is 0, launchd's number when it is 1 to 255, else 1; bad usage is 64. A
property list has to belong to root or to who runs `launchctl`, and neither its group nor
others may write it. Root does not follow a link in the last component of a path, so that a
user cannot put another file in its place. `load` and `bootstrap` say when a job is
disabled, and with a file by name that is status 119. A list that was cut, and a setting that
was not saved, are said on standard error with status 1.

### Files

| File | Holds |
| --- | --- |
| `target.h`, `target.c` | `system/x`, `gui/501/x`: parsing and writing, shared with `launchctl` |
| `access.h`, `access.c` | the table of rights above, and session types |
| `environment.h`, `environment.c` | the variables of a domain |
| `hash.h`, `hash.c` | the hash of names (SipHash-2-4), with a key that is random at each start, as users choose the names |
| `overrides.h`, `overrides.c` | the sets of enabled and disabled labels and when they are written |
| `state_file.h`, `state_file.c`, `launchd_state.c` | reading and writing one file safely, and the program that does it |
| `control_wire.h`, `control_wire.c` | the wire format, bounded and kernel-free |
| `control.h`, `control.c` | the requests |
| `manage.h`, `manage.c` | what a request does to domains and services; answers that wait |
| `usage.h`, `usage.c` | what the services of one user take |

### Pending probes on the Mac (R95 to R99)

| Statement | Request |
| --- | --- |
| the numbers and texts of `launchctl error` from 1 to 200 | R95 |
| exact text and exit status of each command: success, unknown service, unknown domain, no rights, bad usage | R96 |
| a job without `LimitLoadToSessionType` in `user/<uid>`; what `print` says of a domain's type | R97 |
| `disable` of a running job, `enable` of an unknown label, format and mode of the state files | R98 |
| `kickstart` of a disabled, a running and a throttled job; when `bootout` returns | R99 |

A job gets the variables set in its own domain with `setenv`, after launchd's own and before
its `EnvironmentVariables`. Those of a parent domain are not passed on: `launchctl(1)` says
that `setenv` is for the caller's context. One variable has at most 65536 bytes with its name, and all
of a domain 256 KB; more is `E2BIG`.

## Starting on demand (L4)

This section is the design of L4 (ADR-420 to ADR-427). What `launchd.plist(5)`,
`launch_activate_socket(3)` and the public documentation of XPC activities do not settle is
marked `pending-probe`.

### One engine for all conditions (ADR-420)

`demand.c` knows for each service which conditions its property list names, and turns what
happens outside into the events of the state table. It never starts anything itself, so
`ThrottleInterval`, `Disabled`, the limits of a user and the shutdown hold for every kind of start.

| Key | Kind | Event | While the job runs |
| --- | --- | --- | --- |
| `StartInterval` | moment | `timer` | missed, as the man page says |
| `StartCalendarInterval` | moment | `timer` | one more start after the exit (pending-probe R100) |
| `WatchPaths` | moment | `path` | one more start after the exit |
| `StartOnMount` | moment | `path` | one more start after the exit |
| an XPC activity | moment | `timer` | the running process is told |
| `Sockets` | level | `socket` | nobody looks until the process has ended |
| `QueueDirectories` | level | `keepalive` | looked at after the exit |
| `KeepAlive`: `PathState`, `OtherJobEnabled` | level | `keepalive` | looked at after the exit |
| `KeepAlive`: `SuccessfulExit`, `Crashed` | exit | rule 5 of the exit | none |

A moment is remembered once, however often it comes: any number of them before the start are one
start. A level is looked at whenever the job could start: when it becomes true, after an exit, when
the job is enabled. It stops being a reason as soon as it is false, also while the job waits for
its throttle. Nothing stops a job because its condition went away.

A moment whose start failed is tried again under the throttle, and still named as the reason.

The watcher is another process, so what launchd knows of a path is what the watcher saw some time
ago. A job that empties its queue and ends would be started once more for a directory that is
empty by then. So a level of paths (`QueueDirectories`, `PathState`) is known only until the job
ends: at the exit it stops being a reason, launchd sends `look` for each such path, and the level
counts again with `looked`, the watcher's answer from a look that began after the request came.
What the watcher says in between is kept, and counts with that answer. The wait is one exchange
with a process that has nothing else to do; a watcher that ended answers with its first word after
the next start. Other reasons start the job meanwhile as they always do.

The conditions of `KeepAlive` and `QueueDirectories` are OR-ed. `Crashed` true means an exit by
`SIGILL`, `SIGTRAP`, `SIGABRT`, `SIGFPE`, `SIGBUS`, `SIGSEGV` or `SIGSYS`, and false every other
exit. A `SIGKILL` or `SIGTERM` that launchd sent is no crash. `AfterInitialDemand` keeps all
conditions but `PathState` from counting until the job was started for another reason.
`OtherJobEnabled` asks whether the label is loaded and not disabled in the same domain; labels that
somebody waits for are in a map, so a load or a disable looks at those that name it and at nothing
else.

`NetworkState` "is no longer implemented" on macOS either: it is logged as unsupported, and the job
is loaded without it. So are `Bonjour`,
`MulticastGroup`, `SecureSocketWithKey` and `inetdCompatibility`. `EnablePressuredExit` lets the
kernel kill a job that has no open transaction. Without transactions every job would look idle in
the middle of its work, so the key is logged as unsupported until L5 brings them.

### Clocks (ADR-421)

| Clock | Counts in sleep | Used for |
| --- | --- | --- |
| uptime (`CLOCK_UPTIME_RAW`) | no | `ThrottleInterval`, `ExitTimeOut`, every deadline of launchd itself |
| continuous (`CLOCK_MONOTONIC_RAW`) | yes | `StartInterval`, intervals of activities |
| wall (`CLOCK_REALTIME`) | set by people | `StartCalendarInterval` |

A deadline of a job has to be on the uptime clock: with one that goes on in sleep, a job that got
SIGTERM just before the machine slept would be killed when it wakes, without the time it was given.

`StartInterval` is a fixed grid from the load: load + n * N seconds, so a slow start does not move
the later ones. A firing whose time was in sleep is missed. The heap of timers runs on the uptime
clock; `asleep = continuous - uptime` grows with each sleep, and when it has grown, all interval
and calendar timers are computed again.

A calendar time is turned into a deadline of at most one hour, and then looked at again, so that a
clock that is slewed does not make it late. When somebody sets the clock the kernel says so
(`HOST_NOTIFY_CALENDAR_CHANGE`, which also comes at every wake) and all of them are computed again:

- The clock goes forwards over due times, or the machine slept through them: one start, however many.
- The clock goes back: the next start is the next matching time after the new now. A time that is
  passed again runs again, when the clock was set back by more than an hour; within an hour, what
  was started stays done, so that a small correction starts nothing twice.

### Calendar (ADR-422)

`calendar.c` is kernel-free. An entry has `Minute`, `Hour`, `Day`, `Weekday` (0 and 7 are Sunday)
and `Month`; a key that is missing matches everything, and when `Day` and `Weekday` are both there
either is enough. A value out of range or a key of a wrong type refuses that entry with a log line:
ignoring only the key would start the job more often than its author wrote. An entry without a key
is every minute. A key that launchd does not know is logged and ignored. At most 512 entries; the
rest is logged and ignored.

Times are local. The rules of the zone come from the TZif file (RFC 9636) behind
`/etc/localtime`, whose bytes the watcher of root delivers and sends again when they change;
without a file, or with a damaged one, the zone is UTC and the log says so. launchd calls no
`localtime`, which reads files.

- An hour that does not exist (clock forwards): an entry with `Hour` that falls into it is due at
  the first moment after the gap. One without `Hour` has nothing to do there. The same goes for a
  whole day that a zone leaves out (Samoa, 30 December 2011).
- An hour that comes twice: an entry with `Hour` is due the first time only. One without `Hour`
  runs in both, as it means every hour.
- Two entries that are due at one moment are one start.
- 29 February comes when there is one. A date that never comes, such as 31 April, is
  logged at load and never due.

The next time is computed field by field, month, day, hour, minute, and never by counting minutes;
nine years without a match (2096 to 2104 has eight) mean never. The test compares it with a model that does go minute by minute.

### The watcher (ADR-423)

Opening a path can wait for a disk or a network that is gone, and says something about files that
the owner of the job may not see. So launchd opens none. `/usr/libexec/launchd_watch` does, one
process for each uid with watched paths, which takes on that uid with its groups before it reads its
first request. A path that hangs holds up the paths of that user alone.

It has one socketpair with launchd. Messages have a length of 4 bytes, a type and an id:

| To the watcher | From the watcher |
| --- | --- |
| `watch` id, kind, path | `state` id, stamp (16 bytes); `content` id, stamp, bytes |
| `forget` id | `forgotten` id |
| `look` id | `looked` id, stamp |
| | `note` id, code: something for the log |

`stamp` is a digest of what the path is now: for `change` device, inode, generation, size, mtime
and ctime of the last component's target, and of the names in it for a directory (the first 16384);
for `exists` and `not-empty` one bit. Zeros say that nothing is there. The watcher always arms the kernel first and looks afterwards, and says `state`
only when the stamp is a new one. So what happens between looking and watching is seen, and a
message that says the same twice starts nothing. launchd keeps the last stamp. When a watcher dies,
launchd starts another after 1 s, then 2, up to 60 s, and sends all requests again: a stamp that
differs from the one it kept is a change that happened meanwhile. The first stamp after the load
is the start of the comparison and no change. The answer to `bootstrap` waits for it.

`look` is for `exists` and `not-empty` only. The watcher drops what a look found before the request,
looks at once, and answers `looked` with the stamp even when it is the one it said last, without
waiting for the path to be left alone. launchd sends one `look` at a time for a path: a second
request before the answer is sent when that answer comes, and only the answer to the last one is
called fresh. A `looked` that nobody asked for ends the watcher like any other wrong message.

The kernel event is `EVFILT_VNODE` on a descriptor from `O_EVTONLY`, one for the target and one for
each directory on the way to it, links included, but never more than 64 for one path:

- A path that does not exist: the deepest directory that does is watched, until the next one appears.
- A file replaced by `rename`: the directory says so, and the new file is opened.
- A link: the directory of the link and that of its target are both watched.

A descriptor is good for one event; the next look opens the path again. Pipes, sockets and devices
are never opened, as `O_EVTONLY` counts as a reader for them: their stamp is their identity.

Changes within 100 ms are one look at the path. News wait for a look during which nothing happened,
so a file that is swapped is one change and never gone in between, but for 1 s at most: a file that
never stops changing is reported once a second. Where the file system keeps times in coarse steps (FAT,
HFS+), a second look is needed after the step, and that can take 3 s. No event comes from a network file
system, without the right to open, or for more than 64 descriptors for a path: there it looks
every 5 s. A watcher that sends far more than its paths can explain is ended and started again.

Mounts need no path: launchd asks for `EVFILT_FS` itself, while a job with `StartOnMount` is
loaded, and starts them for `VQ_MOUNT`.

### Sockets (ADR-424)

Names of hosts need a resolver and `SockPathName` a disk. `/usr/libexec/launchd_sockets` makes the
sockets of one job: launchd starts it for the load, it takes on the uid of the domain (root for
`system`), reads the definitions from its socketpair, and answers with the descriptors in
`SCM_RIGHTS` messages and an error for each that failed. One runs for a uid at a time, at most 8 at
all, for 30 s at most; one of the 8 is for root. For a disabled job no socket is made until it is
enabled. One that is open when the job is disabled stays open until the job is unloaded.

The job does not start before the answer: its start waits like one without a free process.
What failed is tried again after 1 s, then 2, up to 60 s, and after each mount, and the job starts
without it when something else asks for the job; `launch_activate_socket` then says `ENOENT`.

- `SockType` `stream` (default), `dgram`, `seqpacket`; `SockProtocol` `TCP`, `UDP`; `SockFamily`
  `IPv4`, `IPv6`, `IPv4v6`, `Unix`. Without a family there is one descriptor for each that
  the machine has, IPv6 with `IPV6_V6ONLY`. A value may be an array of dictionaries: all their
  descriptors come under the one name.
- `SockPassive` false connects, else `bind` and `listen` (backlog 128, `SO_REUSEADDR`).
- `SockPathName`: a path of at most 103 bytes. What is there is removed only when it is a socket
  that nobody has open and that belongs to the uid or to root's job; anything else is `EADDRINUSE`
  and stays. The socket is made under a random name beside the path, with a umask from `SockPathMode`
  (default: 0666 without the umask, pending-probe R101), listens, and is then renamed to the path without
  replacing anything: `bind` would follow a link there, and a mode set later by name could reach another
  file. So nobody connects before the rights are right, and `getsockname` shows the random name.
  `SockPathOwner` and `SockPathGroup` are for the system domain; then the socket is made in a private
  directory of mode 0700 beside the path, which is removed again. No other directory is ever made.
- When the job is unloaded, the path is removed if it still is the same socket. The helper does it
  just after the answer to `bootout`; sockets that are loaded meanwhile are made after that.
- Limits: 64 descriptors for a job, 256 for a user, 4096 in all.

launchd keeps every descriptor until the job is unloaded, so nothing is lost when a process ends. It
watches them with `EVFILT_READ` as long as the job has no process, one-shot, and stops at the
start: a service that does not accept costs one start for each throttle and no loop. A connected
socket (`SockPassive` false) is watched until the job took it: its end would start the job for ever.

`launch_activate_socket` is a new routine of the bootstrap protocol, 409: the name in, up to 64
ports out, which are fileports of the descriptors (`fileport_makeport` in launchd,
`fileport_makefd` in libxpc). A send right cannot be guessed or inherited by mistake, and spawning
stays without descriptors. Who asks is known from the audit token: only the present process of the
job gets them, each name once in its life.

| Case | Error |
| --- | --- |
| the caller is no process of a job | `ESRCH` |
| the job has no such name, or it failed | `ENOENT` |
| this process had it | `EALREADY` |
| no memory, descriptor or port | `ENOMEM`; may be asked again, unless only the process itself had no room for the descriptors: then it had them |

### XPC activities (ADR-426)

launchd keeps the time and libxpc the handlers. The requests are operations of the control
protocol: `activity-set` (`identifier`, and `check_in` or `delay`, `grace_period`, `interval` in
seconds, `repeating`, `unsupported`), `activity-unset` (`identifier`), `activity-state`
(`identifier`, and `state` or none to ask) and `activity-next`, which waits and is answered with the identifier and
the new state when there is something to do. A process has at most one of these waiting. So launchd
never sends to a port that a client chose, and one that does not read holds up nothing.

An activity belongs to a job when a process of the job registered it: it stays when the process
ends, and starts the job when it is due. One of another process goes with that process. After the
start of the job, `XPC_ACTIVITY_CHECK_IN` as criteria finds the activity again. All four operations
act on the caller alone, known by its audit token, so there is no target and no right to check. A
process is told only of activities that it registered or checked in itself. When the job was started
for one that it never claims, the activity is put off as with `DEFER` once the process ends.

A process that is no job's is watched until it ends. Its private domain (L2b) needs the same watch,
so both go together, when the process ends or runs another program (`process_gone`).

- `Delay`, `GracePeriod`, `Interval`, `Repeating` are obeyed: due after the delay, and for a
  repeating one once in each interval, which goes on in sleep. With a grace period the start may be
  later by up to that; launchd uses it to put several activities on one wake.
- States: `WAIT`, `RUN`, then `DEFER` (due again after a tenth of the interval, 60 s at least),
  `CONTINUE` or `DONE`. A process that ends in `RUN` or `CONTINUE` leaves the activity due again under
  the throttle of its job. Until libxpc has confirmed `RUN`, another state is a late word about an
  earlier run and is refused.
- `Priority`, and conditions of hardware that launchd cannot see (battery, screen, disk), are logged as
  unsupported the first time a job names one, and do not hold the activity back.
- `xpc_activity_should_defer` is true while launchd shuts down.
- Limits: 64 activities for a job or process, 256 for a user but root, identifiers of 127 bytes,
  4096 waiting `activity-next` in all, of which 1024 are for root.
- They are not kept over a restart of the machine: a job registers them again when it runs.

### Descriptors (ADR-427)

launchd's own soft limit of descriptors is 256, too few for the sockets of all jobs. It raises it at
its start to 10240, or to what the kernel allows. The limits it had before are what `launchctl limit`
shows and what every job gets, so no job sees a difference.

### What one user can take, continued

| What | Limit | Over it |
| --- | --- | --- |
| watched paths | 1024 | `ENOSPC` |
| descriptors of sockets | 256 | the socket fails with `EMFILE` |
| activities | 256 | the call fails |
| watcher | 1 process, 1 MB of queued requests | it is started again |

The text of the paths and sockets counts with the definition. Timers live in the service and
need no memory of their own. One turn of the loop takes at most 64 messages of watchers and 64
sockets.

### Files of L4

| File | Holds |
| --- | --- |
| `demand.h`, `demand.c` | the engine: intervals, calendar deadlines, conditions of `KeepAlive` |
| `calendar.h`, `calendar.c` | calendar entries, zones, the next time |
| `watch.h`, `watch.c` | the watched paths of all services and their watchers; the messages |
| `launchd_watch.c`, `watch_paths.h`, `watch_paths.c` | the program that watches, and its logic |
| `sockets.h`, `sockets.c` | the sockets of a service, from the definition to the hand-over; the messages |
| `launchd_sockets.c` | the program that makes sockets |
| `helper.h`, `helper.c` | how launchd starts such a program and talks to it without waiting |
| `activity.h`, `activity.c` | activities |

### Pending probes on the Mac (R100 to R104)

| Statement | Request |
| --- | --- |
| a calendar time while the job runs starts it once more afterwards; a `StartInterval` does not | R100 |
| the mode and owner of a UNIX socket without `SockPathMode`; what an old file at the path does | R101 |
| `launch_activate_socket`: the number and families of descriptors without `SockFamily`; the second call; a name that failed | R102 |
| `Crashed` for each signal, and whether it implies `RunAtLoad`; `AfterInitialDemand` with `RunAtLoad` | R103 |
| `WatchPaths`: a missing path, a rename over it, a link, a changed file inside a directory; `QueueDirectories` that stays full | R104 |

What sleep does, and a changed clock, cannot be asked without disturbing the Mac: these follow the
man page.

## Clean exit and shutdown (L5)

Process 1 stays one loop that never waits. All that can hang (writing, unmounting) is done by a
program or, as the very last step, by the kernel. The numbers below are ours.

### Shutdown (ADR-430)

`shutdown.c` is a state machine without kernel calls. It begins with the request `reboot` of the
control protocol (`launchctl reboot`, and `reboot3` for `shutdown`, `reboot` and `halt`), which only root
may send. From then on nothing is started, loaded or enabled: `ESHUTDOWN`.

| State | What happens | It ends when | At its deadline |
| --- | --- | --- | --- |
| `users` | the jobs of all domains but `system` are asked to end | none has a process | SIGKILL to those left, 25 s |
| `services` | the same for `system` | none has a process | SIGKILL to those left, 35 s |
| `rest` | SIGTERM to every process that is no job's, after 3 s SIGKILL | none is left | goes on, 7 s |
| `disks` | `launchd_unmount` writes and unmounts | it exits | it is killed, the disks count as hanging, 20 s |
| `kernel` | `reboot(2)` | never, when it works | tried again after 1 s; the third time without writing ("The disks") |
| `stayed` | only the log: the kernel refused | never | none |

- All states together have 90 s. A state gets what is left of them when that is less than its own
  deadline. A state whose condition holds at its start takes no time.
- SIGKILL is not the end of a process that hangs in the kernel. So each state goes on after its
  deadline and logs by name what is left.
- `ExitTimeOut` of a job holds as ever, but never longer than until 2 s before the end of its state, so
  that the end of one that was killed is still seen. One without a limit (`ExitTimeOut` 0) gets that.
- Every job is asked at once, not one after the other: there is no order between services in a
  property list, and a wait for each would add up. `users` comes before `services`, so that a user's
  jobs can still save through a system service.
- A message or a connection to a service that has ended starts nothing. Its ports stay, so a client
  waits or gives up, and is asked to end itself.
- A second request changes nothing and is answered `EALREADY`. Losing power is quicker for one who cannot
  wait.
- The answer to the request is sent when it has begun, before any job is asked. Who asked is ended with
  the rest.
- SIGTERM and SIGINT to process 1 stop the jobs in the same way, but end after `services` and call
  nothing: xnu sends SIGTERM to process 1 when some process has called `reboot(2)` itself. A request that
  comes before that end goes on as a whole shutdown, so the machine never stays without jobs.
- `userspace`, `logout` and `apps` of `launchctl reboot` are `ENOTSUP`.

### The disks (ADR-431)

`/usr/libexec/launchd_unmount` runs as root and has descriptor 3 to launchd, like the other helpers. It
calls `sync(2)`, then unmounts the newest first, twice when the first pass left something (one mount can
hold another), and then once with `MNT_FORCE`. What is still there after that, `/` among it, is made
read-only. Only unmounting and that make sure that all is written: `sync(2)` of xnu does not wait.

- `/` and `devfs` are never unmounted. A volume on the same disk as `/` is never forced: force takes the
  mapped pages from process 1, which may have a library there, and the kernel panics when it dies.
- A mount that still holds another is not forced either: xnu takes the inner ones along without a
  look at whether the system needs them.
- `EBUSY` for a forced one says that the kernel keeps it (`MNTK_SYSTEM`). It is made read-only, and that is
  no failure: `reboot(2)` unmounts it.
- `MNT_NOBLOCK` and `MNT_NOWAIT` keep a file server that is gone from looking like a disk that hangs.
- Before each call that may never come back, it says where it is. So the log can name the path.

When it does not come back, a disk hangs, and `reboot(2)` would hang in the same place. Then the
kernel is called with `RB_QUICK|RB_NOSYNC`, and the log says that data may be lost. With less than 5 s left
of the 90, the program is not started and the kernel does its work.

`EBUSY` from `reboot(2)` says that somebody else has called it. That one writes the disks, so launchd waits up
to 60 s for it before a try without writing.

Open: a DriverKit driver that serves a disk must live until the disks are unmounted; the kernel does not
say which process is one. A process that serves a file system in user space is in the same place. The
system has neither yet.

### Transactions (ADR-432)

A job with `EnableTransactions` or `EnablePressuredExit` says when it is busy. The kernel keeps that for each
process (`proc_track_dirty`, `proc_set_dirty`), so it costs no message, holds for a process that crashes,
and cannot be claimed for somebody else.

- The kernel makes a new entry for the process at the exec and forgets that it was tracked. So `libxpc`
  turns the tracking on when it is initialised, which is before any code of the program. xpcproxy tells it
  in the environment: `XPC_TRANSACTIONS=<pid>:<PROC_DIRTY flags>:<idle seconds>`. That is ours, not
  Apple's. `libxpc` believes it only for its own pid and in no set-uid program, and removes it. A process
  that has not got so far is ended by SIGTERM, like a job without the keys.
- The property lists of Apple's notifyd and configd have these keys, and their published sources never say
  that they are busy. They look clean and can be killed at any time. L6 decides this for each of them.
- `xpc_transaction_begin` and `_end`, `os_transaction_create` and the messages that `libxpc` has given to a
  handler and that are not answered count in one number in the process. The kernel hears of the first and
  of the last.
- launchd ends such a job with `proc_terminate`: SIGKILL when it is clean, else SIGTERM. The kernel looks and
  sends in one step. A job that says for ever that it is busy gets SIGKILL after `ExitTimeOut`, like any.
- After SIGTERM the kernel kills a busy one as soon as it is clean. A job that has more to do then has
  to hold a transaction for it.
- `EnablePressuredExit` lets the kernel end a clean one when memory is short. That is no crash, and for
  `KeepAlive` a successful exit, as is the SIGKILL of a clean job that launchd ended. The next demand
  starts the job.
- `TimeOut` with one of the two keys: `libxpc` ends the process after that many seconds without a
  transaction. The time begins with the first end of a transaction or when the service first listens, so
  a slow start is not cut off. A job that `libxpc` brings no messages (sockets, MIG) has to hold
  transactions for its work, or it looks clean. The process does it itself, as only it can look and leave in one step; launchd has every
  port, so nothing sent meanwhile is lost. Without `TimeOut` nothing ends for being idle (pending-probe
  R105).
- Without the two keys nothing changes: SIGTERM, then `ExitTimeOut`.

### Coalitions (ADR-433)

Each run of a job gets a resource coalition of its own. It is made before the spawn, and xpcproxy and all
its children are in it. After the job's process has ended, launchd closes the coalition; when the last
process has left it, launchd gives it back. The children of a job that are left are killed by process group as
before (`AbandonProcessGroup` keeps them), so the coalition of such a job can stay for long. launchd looks
at the ones that are left after 1 s, then 2, up to 60 s, 16 at a time.

Without support or memory the job shares one coalition with others, and the log says so once. No job
runs in launchd's own: that one is privileged, and every process in it, of any user, may end the
coalitions of others.

### What is kept of an exit (ADR-433)

The last 4 exits of a job: pid, status or signal, the kernel's reason (`OS_REASON_*` and its code), how
long it ran, whether launchd had asked for it and whether `ExitTimeOut` was over. A crash is a signal that a
fault raises (`SIGILL`, `SIGTRAP`, `SIGABRT`, `SIGFPE`, `SIGBUS`, `SIGSEGV`, `SIGSYS`) and that launchd did not
ask for. The reason is read before the process is reaped. `print` shows the last one and the number of runs and
crashes; `blame` stays the reason of the start.

`LowPriorityIO` sets `IOPOL_TYPE_DISK` to `IOPOL_THROTTLE` for the process in xpcproxy;
`LowPriorityBackgroundIO` only for the background.

### Files of L5

| File | Holds |
| --- | --- |
| `shutdown.h`, `shutdown.c` | the states |
| `launchd_unmount.c`, `unmount_plan.h`, `unmount_plan.c` | the program that writes and unmounts, and its decisions |
| `transaction.h`, `transaction.c` | the keys, and how such a job is ended |
| `coalition.h`, `coalition.c` | coalitions, also the ones that wait for their last process |
| `exits.h`, `exits.c` | the last exits of a job |

## Event streams (ADR-435 to ADR-437)

A job can be started by an event that another job publishes: a notification that was posted, a
device that came. The subscriber's property list says which events (`LaunchEvents`), the
publisher's says which stream it owns (`PublishesEvents`), and launchd stands between them, so
that the subscriber does not have to run to be found and the publisher does not have to know how
to start anybody. What `launchd.plist(5)` and `xpc_events(3)` say is the source; what they leave
open is `pending-probe` (R108 to R111).

### Keys and calls

| Who | Says | Where |
| --- | --- | --- |
| publisher | `PublishesEvents`: a stream name, or an array of them | its property list |
| subscriber | `LaunchEvents`: `{ stream = { event name = descriptor } }`, descriptor a dictionary | its property list |
| subscriber | `xpc_set_event(stream, name, descriptor)`: adds or replaces its own entry; `NULL` removes it | at run time |
| subscriber | `xpc_set_event_stream_handler(stream, queue, handler)`: takes its events | at run time |
| publisher | `xpc_event_publisher_*`: learns the subscriptions and fires events | at run time |

The publisher calls are not in Apple's public headers. Their names and types are those with which
Apple's published daemons call them (`Services/Libnotify/notifyd/notifyd.c`), and they are in
`Docs/spec/libxpc-exports.md` as such.

### Who may do what

- A stream has one publisher: a job of the `system` domain whose own property list names it.
  A second property list that names a taken stream is not loaded, like one that names a taken Mach
  name. `PublishesEvents` in a property list of a user is ignored with a line in the log, and the
  job is loaded without it (`pending-probe` R108).
- Only the running process of that job may ask for the subscriptions of the stream or fire an
  event, and launchd knows it by the kernel's audit token: the pid of the job's process, and the pid
  version with which that process asked first. A program that it executes later has another version
  and gets `EPERM`, like every other caller.
- `events-take` and `events-set` are for the main process of a job only: the one that launchd
  started, known by the audit token. A child of it gets `EPERM` (`pending-probe` R111).
- Any job of any domain may subscribe. A subscriber is told its own events and nothing of anybody
  else's; the publisher is told, for each subscription, the descriptor, the uid of the subscriber's
  domain and its audit session when it has one of its own (a pid domain), and not its label.
- A stream without a publisher is not an error: its subscriptions are kept and nothing happens.
  That is the case for the streams of Apple's daemons which GRAPHYX does not have.

### Tokens

Each subscription has a token of 64 bits. launchd counts them up and never gives one twice while
it lives, so a token that the publisher still holds for a subscription that is gone can never mean
a later one. Replacing an entry with `xpc_set_event` removes the old token and gives a new one.

### The requests

They are requests of the control protocol (ADR-412), each answered once through its send-once
right, as `activity-next` is. launchd sends nothing unasked, keeps no connection and waits for
nobody.

| Request | From | Answer |
| --- | --- | --- |
| `events-next` (`stream`, `after` or none) | publisher | `changes` (array, at most 64: `add` with `token`, `descriptor`, `uid` and, for a pid domain, `asid`; or `remove` with `token`), `barrier` (bool) and `serial` |
| `events-fire` (`stream`, `token`, `payload`) | publisher | none; `ESRCH`, `ENOBUFS`, `ESHUTDOWN` |
| `events-take` (`stream`, `handled` or none) | subscriber | `name`, `payload`, `id` |
| `events-set` (`stream`, `name`, `descriptor` or none) | subscriber | none; `ENOSPC` |
| `events-limit` (`stream`, `queued`) | publisher | none |

- `events-next` is answered at once while launchd has changes that this process has not seen, and
  is kept otherwise: one waiting request for each stream. A process that asks for the first time
  gets every subscription as `add`, in as many answers as that takes, and `barrier` true with the
  last of them: the publisher now knows all that were there before it. With no subscription the
  first answer is empty and has the barrier. An answer is given again, unchanged, until a request
  names its `serial` in `after`, so that one that was lost on its way loses nothing.
- `events-fire` puts the event in the queue of the subscriber's job. When that job does not run,
  the event is a reason to start it, in the next turn of the loop and through the engine of L4. The
  job remembers that reason while it is throttled, disabled or cannot be started, and launchd asks
  once for each time that it has no process, not in every turn. `ESRCH`: no such token in a
  stream of the caller: it was removed, or it is a token of another publisher's stream, and the
  answer does not tell which. `ENOBUFS`: the queue of that job is full, or the user's bytes are used
  up; the event is not kept, and the publisher decides what that means. When every answer to the
  request is lost, the publisher can be told of a failure although the event is there: at least once
  holds, at most once is not promised. `ESHUTDOWN`: the system refuses new starts.
- `events-take` is answered with the next event of the caller's job for that stream, and is kept
  when there is none. Only `handled` with the `id` of that event says that it was handled; any other
  request gets the same event again. One that was not named as handled when the process ends is handed
  to the next run of the job: an event is delivered at least once (`pending-probe` R109). An event
  that three runs ended with is dropped, with one line in the log, so that an event which kills its
  subscriber does not come back for ever. A run counts when it was handed the event, and also when
  the event was there from its start and it never asked; not when the event came while it ran and it
  ended before it was handed out. Between the runs the job's own throttle holds.
- `events-set` without a `descriptor` removes the entry; one that is not there is no error.
- `events-limit` sets how many events may wait for one subscriber of the stream, from 1 to launchd's
  own number; a larger one counts as that, and 0 is `EINVAL`. It is forgotten when the publisher's
  process ends. Events that already wait stay, also when they are more
  than the new number; only a new one is refused.

A descriptor and a payload are dictionaries of the control protocol's own values: dictionary,
array, string, integers, double, bool, data, date, uuid and null, at most 8 levels deep. A Mach
port, a descriptor of a file, shared memory, a connection or an endpoint in one of them is
refused, and the whole request with it. A key twice in one dictionary, at any depth, is `EINVAL`: two
readers could take a different one of the two. They are read by the bounded decoder of the control protocol (ADR-412),
which has its fuzzer; there is no second parser.

### Limits

All of them count in what one user can take (ADR-417); root's jobs have the same limits here,
because a publisher that loops would otherwise fill launchd.

| What | Limit | Over it |
| --- | --- | --- |
| streams of one publisher | 8 | the property list is not loaded |
| subscriptions of one job | 64 | `ENOSPC`; from a property list, the job is not loaded |
| subscriptions of one uid | 1024 | the same |
| name of a stream | 128 bytes | the same |
| name of an event | 512 bytes | the same |
| a descriptor, a payload, as sent | 4096 bytes | `E2BIG` |
| events that wait for one job, of one stream | 64 | `ENOBUFS` to the publisher |
| bytes of the subscriptions and waiting events of one uid | 16 MiB | `ENOBUFS` to the publisher; `ENOSPC` for a subscription |
| requests of one uid that wait, `activity-next` with them | 512, not for root | `EAGAIN`; libxpc asks again for as long as it lasts |
| waiting requests | one `events-next` for a stream, one `events-take` for a stream and process | the older one is answered with `ECANCELED` |
| changes or events of one stream in one turn of the loop | 64 | the rest goes on in the next turn |

The memory for an event is taken before anything is changed, so a failed allocation leaves the
queues as they were and the publisher gets `ENOMEM`. Subscriptions of a stream are in a map by
token and in a list of their job, so that adding, firing and removing one does not look at the
others.

### When one of them dies

| What happens | What launchd does |
| --- | --- |
| the publisher's process ends | its waiting `events-next` goes with its send-once right. Subscriptions and events that wait stay. The next process of the job starts from the whole list and the barrier. Its `events-limit` and the answer that it had not named are forgotten. |
| a subscription is added while no publisher runs | it is kept. The publisher is not started for it: its own start conditions start it. |
| the subscriber's process ends | its subscriptions stay, those of `xpc_set_event` too, as long as the job is loaded (`pending-probe` R110). Events that wait stay, and the unacknowledged one comes again. |
| the subscriber's job is unloaded, or its domain goes | each of its tokens is a `remove` for the publisher; its events are dropped. |
| a subscription is removed or replaced | the events that wait for it are dropped, and the job is not started for them. The one that the process has in hand stays until it is handled or the process ends. |
| the publisher's job is unloaded | the stream has no publisher. Subscriptions stay, events that wait stay, a later publisher sees the subscriptions. |
| the system shuts down (L5) | `events-fire` gets `ESHUTDOWN` from the state that refuses new starts on. |

### Files of the event streams

| File | Holds |
| --- | --- |
| `events.h`, `events.c` | streams, subscriptions, tokens, queues and the requests |
| `Libraries/libxpc/src/events.c` | `xpc_set_event`, `xpc_set_event_stream_handler`, `xpc_event_publisher_*` |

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
| `start` | waiting (arm spawn) | waiting (coalesce) | waiting (set pending) | running (set pending) | exiting; starts at once after the exit | waiting: a start by hand skips the throttle | ignore | ignore |
| `spawn_ok(pid)` | ignore | spawning -> running (record pid, pgid, start time, runs++) | running | ignore | ignore | ignore | ignore | ignore |
| `spawn_fail(err)` | ignore | throttled if retry else loaded | throttled if retry else loaded | clear pid, undo run count, throttle if retry else loaded (from `exiting`: removed if remove was pending, else throttle/settle) | same as `running` | ignore | ignore | ignore |
| `exit(status, sig)` | ignore | ignore | ignore | cleanup: kill leftover group unless `AbandonProcessGroup`; then rule below | finalize stop/remove | ignore | ignore | ignore |
| `stop` | loaded | loaded, or waiting when `KeepAlive` or a message wants it | as `waiting` | exiting (SIGTERM, arm `ExitTimeOut`) | exiting; drops a pending start | throttled when still wanted, else loaded | ignore | ignore |
| `sigterm_timeout` | ignore | ignore | ignore | ignore | exiting (SIGKILL pid and group unless abandoned, once; no deadline after it) | ignore | ignore | ignore |
| `throttle_expired` | ignore | ignore | ignore | ignore | ignore | waiting if enabled and wanted else loaded | ignore | ignore |
| `check_in(port)` (L2) | ignore | ignore | ignore | running (hand port, arm idle) | ignore | ignore | ignore | ignore |
| `message` (L2) | waiting if never started or past `ThrottleInterval`, else throttled; ignore after `LaunchOnlyOnce` has run | waiting (coalesce) | waiting (pending) | running (pending) | pending | throttled (pending) | remember the demand | ignore |
| `socket` (L4) | as `message` | waiting | pending | pending | pending | pending | remember the demand | ignore |
| `timer` (L4) | as `message` | waiting | pending | pending; ignored for `StartInterval` | pending | pending | ignore | ignore |
| `path` (L4) | as `message` | waiting | pending | pending | pending | pending | remember the demand | ignore |
| `keepalive` (L4) | as `message` if true else ignore | waiting; loaded if nothing wants it | ignore | ignore | ignore | throttled if wanted else loaded | ignore | ignore |
| `enable` | loaded | waiting | clear flag | clear flag | clear flag | clear flag | waiting if `RunAtLoad`, `KeepAlive` or a remembered demand wants it (under the throttle), else loaded | ignore |
| `disable` | disabled | disabled (drop pending) | setting flag; state on exit | setting flag; stays running | setting flag; disabled after exit | disabled (cancel timer) | disabled | ignore |
| `remove` | removed | removed | removed after spawn result (kill if spawned) | exiting (remove flag, SIGTERM) | exiting (remove flag) | removed | removed | ignore |
| `shutdown` | loaded | loaded | loaded | exiting (SIGTERM) | exiting | loaded | disabled | ignore |
| `unknown` | ignore | ignore | ignore | ignore | ignore | ignore | ignore | ignore |

Rules in the `exit` cell, in order:

1. Record exit time, exit status/signal, last exit reason and crash count; if
   launchd had asked for the end, it is no crash ("What is kept of an exit").
2. If `!AbandonProcessGroup`, `kill(-pgid, SIGKILL)` so children the job left
   do not outlive it. `AbandonProcessGroup` skips this. The signal goes out while the
   ended leader is still a process entry (it is found with `WNOWAIT` and reaped after):
   until the reap its pid is still the number of its group, and afterwards the kernel may
   give that number to another.
   A job that a signal stopped has not ended, and nothing of this happens to it. The kernel
   is built without `__DARWIN_UNIX03`, where `WSTOPPED` is 0177 (`bsd/sys/wait.h`), so its
   `waitid` tells of a stopped child whatever options it was given, and with `WNOWAIT` of
   the same one each time, with the ended ones behind it. launchd takes a child for ended
   only when `si_code` is `CLD_EXITED`, `CLD_KILLED` or `CLD_DUMPED`. When `waitid(P_ALL)`
   names another, it asks for each of its children alone (`proc_listpids` with
   `PROC_PPID_ONLY`, then `waitid(P_PID)`), with one list for a run of ended children. A
   list that is kept is dropped when `waitid(P_ALL)` answers by itself, and at its end a new
   one is gone through before the answer is none. It
   never calls `waitpid(-1)`, which would reap a leader before its group is ended.
   Whether macOS tells the same is probe R112.
3. If the state is `exiting` because of `remove`, or the job has `RemoveAfterExit`: go to
   `removed`, then free. That key is stronger than `KeepAlive` and than a start that waits. A
   process that ended before its program ran does not count: the start is tried again.
   If a start by hand came after the `stop`, go to `waiting`. After `shutdown`
   nothing starts the job again, go to `loaded`. Else the next rules hold for a
   stopped job too, so one with `KeepAlive` comes back (`launchctl(1)`, `stop`).
4. If `LaunchOnlyOnce` is true and the job has run: go to `loaded` and never
   spawn it again until a full restart of launchd.
5. If a start is pending, or `KeepAlive` is true (boolean in L1; dictionary in
   L4): compute the throttle deadline as `last_start + ThrottleInterval` (the
   initial start at load is not throttled). If now is past it, go to `waiting`,
   else to `throttled` with a timer for the remaining time.
6. Otherwise go to `loaded`.

A demand (a message, a connection, a changed path, a due timer) starts a job at
once the first time and under `ThrottleInterval` after that, so a service that
dies before it takes its message is started once per interval, not in a loop. The
demand is forgotten only when a job was spawned: a failed spawn is tried again
under the throttle, and a message that came while the job was disabled starts it
when it is enabled.

Other rules: `ThrottleInterval` defaults to 10 s; a negative or absurd value is
ignored with a log and the default kept. A value below 1 s is taken as 1 s, with a
log, in every domain: each start is work of process 1, and no job may have it more
often (what macOS does with 0 is R107). `ExitTimeOut` defaults to 20 s (the
published default); zero means no deadline. On `stop`, SIGTERM goes to the
process (and group unless `AbandonProcessGroup`? No: SIGTERM to the process,
its group for a stop request is sent to the group only if it was created for
the job; the job's own pgid is its group). On `remove`, the same as `stop`,
then `removed` only after the process is gone. All timers are driven by the
core clock, never by wall-clock sleeps, so tests can advance a fake clock.

## Property list keys

Every `launchd.plist(5)` key (from the manual page plus macOS 26 additions in
public documentation) is listed. "L1" means implemented
in phase L1 with its tests; a later phase names when it ships; "no" states why
not.

| Key | Type | Phase | Notes / why not earlier |
| --- | --- | --- | --- |
| `Label` | string | L1 | required, 1 to 255 bytes, unique in a domain |
| `Program` | string | L1 | executable path; absolute; `ProgramArguments[0]` if absent |
| `ProgramArguments` | array of strings | L1 | passed as argv; `argv[0]` is `Program` when both are set |
| `RunAtLoad` | boolean | L1 | start once when loaded; `KeepAlive` true starts the job too |
| `KeepAlive` | boolean or dict | L1 bool / L3 `SuccessfulExit` / L4 dict | L1: `true` restarts; L3: `SuccessfulExit` restarts after an exit with status 0 (true) or after any other (false) and implies `RunAtLoad`; L4 dict: `Crashed`, `PathState`, `OtherJobEnabled`, `NetworkState`, `AfterInitialDemand` (OR-ed) |
| `Disabled` | boolean | L1 | default false; per-domain disabled overrides in L3 |
| `EnvironmentVariables` | dict of strings | L1 | added to the job environment; `PATH` default is launchd's, pending-probe |
| `WorkingDirectory` | string | L1 | `chdir` by xpcproxy before limits |
| `RootDirectory` | string | L1 | `chroot` then `chdir("/")` by xpcproxy before `WorkingDirectory` |
| `Umask` | integer (decimal) | L1 | `umask` by xpcproxy after `Nice`, before stdio; range 0 to 0777 |
| `UserName` | string | L1 | name or numeric uid, looked up at load; only when launchd is root; an unknown user rejects the definition with a logged error |
| `GroupName` | string | L1 | name or numeric gid; defaults to the user's primary group; an unknown group rejects the definition with a logged error |
| `InitGroups` | boolean | L1 | default true when `UserName` is set (10.5+); ignored without `UserName` |
| `StandardInPath` | string | L1 | file opened read-only for fd 0; `/dev/console` opens the console |
| `StandardOutPath` | string | L1 | file created/appended (pending-probe for append vs truncate) |
| `StandardErrorPath` | string | L1 | same for fd 2 |
| `SoftResourceLimits` | dict of integers | L1 | keys `Core`, `CPU`, `Data`, `FileSize`, `MemoryLock`, `NumberOfFiles`, `NumberOfProcesses`, `ResidentSetSize`, `Stack`; applied by xpcproxy after hard limits |
| `HardResourceLimits` | dict of integers | L1 | same keys, applied by xpcproxy before soft limits |
| `Nice` | integer | L1 | nice value, set by xpcproxy after limits before umask |
| `ProcessType` | string | L1 | `Background`, `Standard`, `Adaptive`, `Interactive`; mapped to `posix_spawnattr_setprocesstype_np` |
| `ThrottleInterval` | integer seconds | L1 | default 10 |
| `ExitTimeOut` | integer seconds | L1 | default 20; 0 is infinite; SIGTERM then SIGKILL |
| `AbandonProcessGroup` | boolean | L1 | default false: kill the job's remaining group on exit |
| `LaunchOnlyOnce` | boolean | L1 | never respawn after the first run |
| `RemoveAfterExit` | boolean | ours | the job is removed when its process has ended (ADR-438) |
| `TimeOut` | integer seconds | L5 | idle timeout passed to the job at check-in (transactions) |
| `EnableTransactions` | boolean | L5 | idle exit waits for transactions; SIGKILL only when clean |
| `EnablePressuredExit` | boolean | L5 | needs transactions: without them every job looks idle; logged as unsupported until then |
| `LowPriorityIO` | boolean | L5 | `setiopolicy_np(IOPOL_THROTTLE)`; needs libsyscall support |
| `LegacyTimers` | boolean | L4 | timer coalescing opt-out; no coalescing yet in L1 |
| `MachServices` | dict of booleans or dicts | L2a | keys `ResetAtClose`, `HideUntilCheckIn`; first message starts job; first check-in takes the right; `true` or an empty dict means defaults |
| `Sockets` | dict of dicts/arrays | L4 | socket types, path/name/port keys; `launch_activate_socket` in libxpc |
| `StartInterval` | integer seconds | L4 | missed intervals coalesce on wake |
| `StartCalendarInterval` | dict or array of dicts | L4 | `Minute`, `Hour`, `Day`, `Weekday`, `Month`; DST, sleep, missed times |
| `WatchPaths` | array of strings | L4 | start on change |
| `QueueDirectories` | array of strings | L4 | start while non-empty directory |
| `StartOnMount` | boolean | L4 | start on each mount |
| `LimitLoadToSessionType` | string | L3 | `System`, `Aqua`, `Background`, `LoginWindow`, `StandardIO`; applies per domain |
| `BundleProgram` | string | no | program relative to the application that installed the property list with `SMAppService`; there is no `SMAppService` yet, so no property list can have an application |
| `inetdCompatibility` | dict (`Wait`) | no | needs inetd socket activation semantics beyond macOS 26 XPC; revisit if a real service needs it |
| `EnableGlobbing` | boolean | no | macOS-only convenience, not used by any service shipped; revisit on need |
| `Debug` | boolean | no | log-mask toggle of Apple's launchd; our log level is per-launchd |
| `WaitForDebugger` | boolean | no | kernel wait-for-debugger on spawn is not in GRAPHYX xnu |
| `OnDemand` | boolean | no | deprecated since 10.5; rejected with a log pointing at `KeepAlive` |
| `UserEnvironmentVariables` | dict | no | Apple private/user-session feature; user domain environment comes from L3 |
| `LaunchEvents` | dict | L4, L6 | activities (L4); every other stream is an event stream ("Event streams"); a stream that nobody publishes is kept and does nothing |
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
- A local user who stops xpcproxy while it sets up their services, to use up launchd's descriptors,
  or who links a set-user-ID or set-group-ID program into a bundle of their own (ADR-258).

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
- A job never runs with launchd's privileges: launchd spawns only
  `/usr/libexec/xpcproxy` as root with the job's kernel attributes, xpcproxy
  applies the root-only setup and drops root before `POSIX_SPAWN_SETEXEC`, for a
  user's job before any path is opened. Nothing that a user chose is in xpcproxy's
  environment. The job request is bounded and validated before any
  step, and xpcproxy runs no job code. Environment and argv are bounded.
- A job's children are killed by process group on exit or stop unless
  `AbandonProcessGroup`; SIGKILL follows `ExitTimeOut`.
- Logging never prints environment values, passwords or full message bodies;
  it is rate-limited and goes to the console. A control character in a name is
  written as `?`, so nobody can make a line that looks like launchd's.
- What one user can take of memory, names, descriptors and processes is limited
  (ADR-417).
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

- The implementation is ours (ADR-250); Apple's old launchd source, launchd-842, is
  not used and not read.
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
- Host tests also cover the job wire (`Tests/host/launchd/jobwire_check.c`):
  round trip, truncation and corruption rejection, failure-record parsing,
  pipe I/O and a mutation fuzzer; and the setup-failure transition with step
  and errno.
- The evidence of the guest tests is the serial log, which the programs share
  with the kernel. xnu keeps only pieces of at most 80 bytes of a terminal's
  output whole, so a kernel message can land inside a longer line.
  `Tests/boot/serial-text.sh` joins such a line again: the two writers end their
  lines differently, and only a whole, known message of the kernel is moved.
- Guest tests: `Tests/images/launchd` and `Tests/boot/smoke-launchd.sh` on
  x86_64 and arm64 in CI. The daemons check every L1 key: one job reports
  from inside itself its ids, supplementary groups, working directory, umask,
  nice, file limits, stdin, argv and merged environment, and a second job
  copies its redirected stdout and stderr files to the console so the test
  never reads a file directly. `RootDirectory` is proved applied before exec
  by a job whose chroot lacks `/bin/launchd-job` (setup fails at `exec`), and
  missing root and working directories fail at `root` and `working`. The other
  jobs check `Disabled` (never started), `LaunchOnlyOnce` with `KeepAlive`
  (started exactly once), `KeepAlive` and `ThrottleInterval` (a job that
  crashes on SIGSEGV in a loop, and one that fails, each until its third
  start; the interval of 5 s is longer than a start takes in the emulator),
  `AbandonProcessGroup` off (the forked child
  is killed with the group) and on (a child that writes after two seconds
  survives), and `ExitTimeOut` (a job that ignores SIGTERM is killed with
  SIGKILL after its timeout). The stopper job waits on marker files, never a
  fixed sleep, gives a killed orphan three seconds to show up if the kill
  were wrong, checks that `kill(1, SIGTERM)` fails with `EPERM` (xnu refuses
  that signal for everyone, as on macOS), then calls `reboot(RB_HALT)`; the
  kernel itself sends SIGTERM to process 1 in `reboot(2)` and kills the jobs,
  and the smoke runs until `signal 15: stopping jobs`. The stubborn job's
  SIGKILL after `ExitTimeOut` and launchd's `shutdown complete` stay host
  tests until `launchctl` can stop a job (L3).
- XPC services (L2b), in the same boot: a client in a bundle reaches its service, with
  the client's ids, a new audit session and an environment of its own; two clients have
  two instances; a crash, an exit and a service that dies at its start interrupt the
  connection once each and lose no message; no name, pid or path of another client leads
  to its service; five bad bundles are refused, each for its own reason; `exec` and exit
  of the client end its services; a name that is also a system service stays apart; and
  200 clients one after the other leave launchd with the ports and memory it had.
- Recorded for L2b, x86_64 in QEMU without hardware help on a 4-processor cloud machine:
  look-up 2.9 ms, first message with the start of its service 1.8 s (two `exec`s), round
  trip 2.5 ms; arm64 there: 1.2 ms, 0.8 s and 1.9 ms. In the host suite, 20 against 1000 services: look-up 0.34 and 0.36 us;
  look-up of a bundle and its name 0.9 and 1.1 us.
- The old `Tests/images/userland` test init becomes a job that launchd starts
  and `Tests/boot/smoke-userland.sh` keeps every check. The L1 image does not
  carry the userland `/bin` programs, so each of the old init's execs fails
  inside it; the smoke asserts `init: N of N programs failed` and launchd's
  `org.graphyx.init: exited with status 44`.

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
