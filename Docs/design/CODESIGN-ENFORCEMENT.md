<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Code signing enforcement

What the code signing policy of GRAPHYX decides, where it decides it, and why. The policy is
`Kernel/Extensions/Image4` (a MAC policy and the AMFI interface of xnu), its user half is
`Libraries/libamfi`, and the signer is `forge codesign`. Decisions: ADR-790 to ADR-800.

Sources: xnu's public source (`bsd/kern/kern_cs.c`, `ubc_subr.c`, `mach_loader.c`, `kern_exec.c`,
`kern_descrip.c`, `kern_mman.c`, `kern_proc.c`, `mach_process.c`, `kern_core.c`,
`osfmk/vm/vm_fault.c`, `security/mac_policy.h`), dyld's public source (`dyld/DyldProcessConfig.cpp`,
`DyldDelegates.cpp`, `Loader.cpp`), and what macOS shows from outside (`Tests/probes/REQUESTS.md`,
R260 to R269). Nothing here comes from Apple's AMFI binary.

## 1. What xnu does and what it leaves to the policy

The kernel configuration of both targets has no `CONFIG_ENFORCE_SIGNED_CODE`, no
`CONFIG_ENFORCE_LIBRARY_VALIDATION` and no code signing monitor, as on macOS. With that
configuration xnu itself:

- hashes every page of a file that has a signature when the page enters a user map
  (`vm_fault_cs_need_validation`), data pages too, and calls a page whose hash differs *tainted*;
- treats a tainted page as a violation in every process, and an executable page without a hash as a
  violation only in a map with enforcement (`vm_fault_cs_check_violation`);
- on a violation follows the flags of the process (`cs_invalid_page`): `CS_KILL` ends it,
  `CS_HARD` refuses the page, and without either the page is given and `CS_VALID` is cleared;
- turns enforcement on for a map from `CS_ENFORCEMENT` of the process (`process_signature`);
- takes the flags of a signature from the policy: what `mpo_vnode_check_signature` leaves in
  `*cs_flags` becomes the flags of the blob (`ubc_cs_blob_add`), and exec copies them to the process.

It leaves to the policy: which signatures are accepted; which flags an accepted signature runs
with; whether an exec proceeds; which files may be mapped executable into a process (library
validation: `cs_require_lv` has no caller in xnu); who may debug or read a process; whether a
process may keep running with invalid pages (`mpo_proc_check_run_cs_invalid`); and every answer
about entitlements (xnu checks neither `CS_VALID` nor `CS_SIGNED` before it asks).

## 2. Signatures (ADR-790, ADR-791, ADR-800)

An entry of a trust cache says whether its code is part of the system (`TC_FLAG_PLATFORM`) or a
program the owner of the build trusts without making it part of the system (no flag). A signature
in no trust cache is *local*: it is accepted when its entitlements pass the gate of section 4, and
its code is never part of the system. A library and a program with one signature get the same
flags, because a file can be both and the kernel keeps one blob for it.

`mpo_vnode_check_signature` answers with the flags of the blob:

| signature | flags added to the code directory's own |
|---|---|
| trust cache, platform | `CS_VALID CS_SIGNED CS_ENFORCEMENT CS_KILL CS_HARD CS_REQUIRE_LV CS_PLATFORM_BINARY` |
| trust cache, not platform | `CS_VALID CS_SIGNED CS_ENFORCEMENT CS_KILL CS_HARD`, and `CS_REQUIRE_LV` when it has the runtime flag or entitlements and not `com.apple.security.cs.disable-library-validation` |
| local, with the runtime flag | `CS_VALID CS_SIGNED CS_ENFORCEMENT CS_KILL CS_HARD`, and `CS_REQUIRE_LV` without `com.apple.security.cs.disable-library-validation` |
| local, without it, arm64 | `CS_VALID CS_SIGNED CS_ENFORCEMENT CS_KILL CS_HARD` |
| local, without it, x86_64 | `CS_VALID CS_SIGNED CS_KILL` |
| local, with entitlements that do not pass the gate | refused |

`CS_GET_TASK_ALLOW` is added when the signature carries `com.apple.security.get-task-allow` and
is not a platform one. Bits of the code directory that would weaken the result are dropped, and
`CS_ENFORCEMENT`, `CS_KILL` and `CS_HARD` are never left to the signer. The rows for the two
architectures are what macOS 26 showed (R263); its x86_64 was Rosetta.

Why all three: `CS_ENFORCEMENT` makes an unsigned executable page a violation, `CS_KILL` makes a
violation final, and `CS_HARD` refuses the page before the signal is delivered and turns on
`vm_map_switch_protect`. A process therefore never runs a page that its signature, or the
signature of an attached library, does not cover; and a process is `CS_VALID` for as long as it
lives, except one that a debugger was allowed to attach to (section 6).

Exec (`mpo_cred_label_update_execve`) proceeds when the image has an accepted blob at the offset
of the slice being run and the process is about to get the flags of that blob. On x86_64 it also
proceeds for an image that names no signature in its load commands; one that names a signature
which was refused is not such an image. A signature at another offset is refused. Scripts: the
image is the interpreter; a script is data of the interpreter, as on macOS.

## 3. Library validation (ADR-792)

`mpo_file_check_mmap` is the one place every executable file mapping passes, whoever asks
(`mmap`, dyld, `map_with_linking_np`, the shared region). For a mapping with `PROT_EXEC`:

- a process under enforcement: the file must have a signature covering the offset. Without
  one its pages have no hashes and the first of them would end the process, so the mapping is
  refused instead and `dlopen` fails as it should;
- a process with `CS_REQUIRE_LV`: a trust cache must name that signature;
- a platform process: it must be a platform one;
- any other process: a local signature is enough, and its pages are checked at every fault like
  all others.

A mapping without `PROT_EXEC` of a file that fails these loses `VM_PROT_EXECUTE` from its
maximum protection, so `mprotect` cannot make it code later.

`mpo_file_check_library_validation` (`F_CHECK_LV`, which dyld calls for every image before it
maps it) gives the same answer early, with the message dyld prints. `mpo_proc_check_map_anon`
refuses `MAP_JIT`, which xnu exempts from page checks, without `com.apple.security.cs.allow-jit`,
except to local code without the runtime flag and to an unsigned program;
`mpo_proc_check_mprotect` refuses `VM_PROT_TRUSTED`.

## 4. Entitlements (ADR-793, ADR-800)

Every query by process answers only when the process is `CS_VALID` and `CS_SIGNED`, and reads
the blob exec attached to it (`csproc_get_blob`), checked against the executable vnode held
with an iocount. The validity is read again after the parse. Queries by vnode or by blob
(`OSEntitlements_asdict`, the copy functions without a process) stay unanswered: nothing in
GRAPHYX needs them, and a blob alone says nothing about what runs.

A local signature passes a gate before it is accepted (`entitlements_gate.c`): every top-level key
is in the table of keys that anyone may sign with, every value is a boolean, a string, an integer
or an array of these, and the DER form, when there is one, has the same keys with the same values.
DER without XML is refused; XML without DER, as older signers wrote it, is judged by the same
table, which keeps a restricted key out either way (what macOS 26 does is open, R269). The XML is read by the parser of the queries, which refuses a key given
twice. Both blobs are checked against their hashes in the code directory first.

Paths that end here: `IOTaskHasEntitlement`, `IOCurrentTaskHasEntitlement`,
`IOTaskHasStringEntitlement`, `IOTaskGetIntegerEntitlement`, `IOTaskGetEntitlement`,
`IOTaskHasEntitlementAsBooleanOrObject`, `IOUserClient::copyClientEntitlement` (by process);
`IOVnodeHasEntitlement`, `IOUserClient::copyClientEntitlements`, `csops` entitlement blobs
(by blob, unanswered).

## 5. dyld's policy (ADR-794)

`amfi_check_dyld_policy_self` asks the kernel policy (`__mac_syscall`, policy `Image4`, call 1)
instead of deciding from what user space can see: the kernel knows the flags, the entitlements
and whether the program is part of the system. The decision is one pure function
(`Kernel/Extensions/Image4/src/dyld_policy.c`), tested on the host with one case per flag:

| process | flags |
|---|---|
| not valid | none |
| setuid or setgid, `__RESTRICT` segment, `CS_RESTRICT` | none |
| platform binary | `AT_PATH`: its own load commands and nothing else |
| library validation or the runtime flag | `AT_PATH`, `EMBEDDED_VARS` |
| the same with `com.apple.security.cs.allow-dyld-environment-variables` | the row above plus `PATH_VARS`, `PRINT_VARS`, `FALLBACK_PATHS`, `DEVELOPMENT_VARS`; an inserted library still passes library validation, a failed insertion stays fatal and nothing is interposed |
| any other accepted program | all |

A failing call gives no flags. dyld removes `DYLD_*` from the environment of a process without
`PATH_VARS`, `PRINT_VARS` and `CUSTOM_SHARED_CACHE`, so its children do not see them.

## 6. Debugging and inspection (ADR-795, ADR-799)

- `mpo_proc_check_debug`, `mpo_proc_check_get_task_with_flavor` (control and read flavors),
  `mpo_proc_check_expose_task_with_flavor`, `mpo_proc_check_task_id_token_get_task`,
  `mpo_proc_check_remote_thread_create`: allowed on oneself; on another process only when the
  target has `CS_GET_TASK_ALLOW`, or the caller is a platform binary with
  `com.apple.private.cs.debugger` or `task_for_pid-allow`. Name and inspect flavors are not
  restricted here.
- `mpo_proc_check_run_cs_invalid`: only for a target with `CS_GET_TASK_ALLOW`. So `ptrace` of any
  other process does not take `CS_KILL` and `CS_HARD` from it.
- `mpo_proc_check_dump_core`: a platform binary or a program with entitlements writes a core only
  with `CS_GET_TASK_ALLOW`.
- `mpo_proc_check_set_cs_info`: operations that only restrict are allowed; none clears a flag
  this policy sets.
- Exception messages (`mpo_exc_action_*`): xnu keeps a label with every exception port of a task,
  a thread or the host, filled from the process that set it, and asks before it sends the message
  of a process there. Receiving them is a way of debugging, so the same rule decides. The
  label is one word: 60 bits of the HMAC-SHA-256 of the setter's cdhash under a key drawn at boot,
  and whether it may be debugged, is a debugger, is local code (ADR-800) and has the runtime flag.
  A message is sent when both processes run the same program, when the one it is about has
  `CS_GET_TASK_ALLOW` or is local code without the runtime flag, or when the setter is a debugger
  as above, which local code never is; otherwise xnu goes on to the next port and in the end to
  the signal. An unsigned process is local code that equals no other program.

## 7. Files that change, slices, trust caches (ADR-796, ADR-797)

- A write to a signed file is not refused (as on macOS); xnu taints the pages written, and a
  process that touches one ends. The blob stays on the vnode, so the changed file does not
  become runnable under the old signature: the header pages are checked at exec and every other
  page at its fault.
- A blob covers only its own range of the file. Exec requires the blob's base offset and CPU type
  to be those of the slice (`load_code_signature`), the policy requires the blob at the slice's
  offset, and pages outside the range have no hash.
- `posix_spawn` has no attribute that changes any of this: exec takes the flags of the process
  from the signature alone, and a spawned program passes the same exec check.
- Trust caches come only from the boot loader's memory map and are Ed25519-signed images; the
  policy has no user client and xnu has no system call that loads one, so no process can add a
  cache. The runtime entry (`TrustCache.load`) checks the same signature.

## 8. The signer (ADR-798)

`forge codesign --runtime` sets `CS_RUNTIME` in the code directory (version 0x20500, which
xnu requires for it, with the executable segment fields) and `--library-validation` sets
`CS_REQUIRE_LV`. An image description (`image.toml`) names what is not system code: `user` lists
the files trusted without being part of the system, `untrusted` those signed and listed nowhere,
`runtime` the programs signed with the runtime flag. `forge image` writes `cdhashes` for system
code and `user-cdhashes` for the `user` files; `tcsign` takes `--cdhash` for the first and
`--user-cdhash` for the second.

## 9. Cost

Every page of a signed file was already hashed once when it first entered a user map;
enforcement adds the check of executable pages without a hash, one signature lookup per
executable file mapping and one policy call per exec for dyld. `Tests/images/codesign/codesign.c`
prints what an exec costs and what reading 32 signed pages adds to it, so two builds can be
compared in the same emulator; the numbers of this change are in its pull request.

## 10. Tests

Host: `Tests/host/image4` (the dyld policy function, one case per flag; the signature and library
decision tables, exec, and the entitlement gate: each kind of key, form
and value, and every changed byte of a DER blob that `codesign` wrote), `Tests/host/libamfi`, `Tests/host/tcsign`, `Tests/forge/codesign`. Guest:
`Tests/images/codesign` and `Tests/boot/smoke-codesign.sh`, on x86_64 and arm64 with 1 and 4
processors: one program under several signatures, copies of it with changed pages, libraries of
each kind loaded through dyld and by hand, the debugging calls between them, and exception ports
that one sets and another inherits.
Local programs run there too, and a signature with a restricted key comes to the kernel by exec,
`posix_spawn`, a script, a set-ID file and `F_ADDSIGS`; it runs in none of these ways.
The test also signs the program itself (`resign.c`), with XML and DER forms that agree, that
differ and that are malformed; only the ones that agree run.

Programs that need more than their signature gives say so in it. The launchd tests that count
launchd's ports and memory carry `task_for_pid-allow`; the Objective-C suite, which starts its
tests with dyld variables, is listed as user code (`forge image --add`).

Programs built and signed elsewhere go into an image as they are with `forge image --keep`:
each file keeps its bytes, its permission bits and its links, nothing is signed again, and the
hash of each signature that matches its file is listed as user code. A program without a
signature is named in the output and is not listed. `forge codesign --verify` and `--cdhash`
read a signature over 4 KiB pages for either CPU, which is what the kernel accepts.
