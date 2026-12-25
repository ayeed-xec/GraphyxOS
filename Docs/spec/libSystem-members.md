<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libSystem members: survey and build plan

Every name in `Libraries/libSystem/requiredlibs` and
`Libraries/libSystem/optionallibs`, surveyed against Apple's macOS 26.5
release (`apple-oss-distributions/distribution-macOS` tag `macos-265`,
commit `6c7b902fe262b730b15ec8713e00698ec4aee70b`, peeled `83390100289cedfe669c31a96c94326d31afa1ed`;
its `release.json` names the tag of every published project) and the macOS
26.5 SDK at commit `9b0606ba21a1c2778f6a08919028e26cd0371eb2` (macOS 26.5,
python3.11, arm64), read as a symbol-name comparison only. Every export count
in this file that comes from those `.tbd` files is **to be rerun under ADR-13**
as amended (2026-12-22): only names and counts may be taken from the SDK, and
declarations and behaviour come from the sources `Docs/spec/TEMPLATE.md`
allows. Source availability was checked with `git ls-remote` on
`apple-oss-distributions/<project>.git`; nothing is assumed.

Which member dylibs a process actually loads, and the run-time versions they report, is
`pending-probe` `libsystem/members:member-loaded` and `libsystem/members:member-version`
(R9 in `Tests/probes/REQUESTS.md`); the table lists export sets, not the loaded set.

Starting point: 10 required members are already built and working on
`x86_64-graphyx` and `arm64-graphyx` — `libcompiler_rt`, `libcorecrypto`,
`libdispatch`, `libsystem_blocks` (libclosure), `libsystem_c` (Libc),
`libsystem_kernel`, `libsystem_m`, `libsystem_malloc` (libmalloc),
`libsystem_platform` (libplatform) and `libsystem_pthread` (libpthread).
This survey covers the 21 remaining required names and the 11 optional ones.
The export counts are the `.tbd` symbol counts for `x86_64-macos` and
`arm64e-macos`, to be rerun under ADR-13 as amended (2026-12-22). The table
lists export sets only. Install names and current/compatibility versions
come from the pinned project's xcconfig when the project is published; for
every library with no published source they are `pending-probe` until the
probe in R9 of `Tests/probes/REQUESTS.md` has been run on the owner's Mac.

## Required members

| Member | Dylib | Apple project at `macos-265` | Licence | tbd exports x86_64/arm64 | Current gap symbols it provides | Plan |
|---|---|---|---|---|---|---|
| cache | `libcache.dylib` | not published (not in `release.json`; `apple-oss-distributions/Libcache` and `libcache` not found) | ours: BSD-2-Clause | 34/34 | — | clean-room subset built (ADR-151): 14 exports match `Docs/spec/libcache-exports.md` from the public manual pages; 20 names open |
| commonCrypto | `libcommonCrypto.dylib` | `CommonCrypto-600035` (`1b2b4e6ee15595f51e4c3368be9b9fcb6ccf3853` on GitHub) | APSL-2.0 | 245/245 | — | import |
| copyfile | `libcopyfile.dylib` | `copyfile-240` (`46dd0694eadf491ac930d359a4d945da2aaa1954`) | APSL-2.0 | 11/11 | — | built from the pinned tree (ADR-144): 11/11 exports match `Docs/spec/libcopyfile-exports.md`, patch `0001` selects the no-quarantine fallback, clean-room decmpfs header, 1 gap per target (libxpc) |
| dyld | `libdyld.dylib` | `dyld-1378` (`79fdd08288695d6dbbdac41f022a2851d20fa647`); pinned in `Libraries/dyld` | APSL-2.0 | 218/218 | 28 symbols imported by Libc (plus dyld entries of other libs) | built from the pinned tree (ADR-133, ADR-134) |
| macho | `libmacho.dylib` | not published standalone; ships inside cctools, which cannot be imported (GPL GNU as) | ours: BSD-2-Clause | 90/90 | — | clean-room subset built (ADR-160, ADR-148): 72 exports match `Docs/spec/libmacho-exports.md` (21 arch/section + 51 `swap_*`), `forge test libmacho`; 18 names not declared in open-source headers still open |
| removefile | `libremovefile.dylib` | `removefile-85.100.6` (`b1041f648fdff59cf0b97a3a1310c72ac5cb4602`) | APSL-2.0 | 14/14 | — | import |
| system_asl | `libsystem_asl.dylib` | `syslog-406` (`4dd95e1a7351d6824f7fc83fb8e5dd64704ec52d`) | APSL-2.0 | 219/219 | 11 symbols for Libc (`asl_*`, `syslog`, `vsyslog`) | built import (ADR-141): 2 local patches, 256/256 exports match `Docs/spec/libsystem_asl-exports.md`, 9 imports in `Manifests/known-gaps.toml` |
| system_collections | `libsystem_collections.dylib` | `Libc-1752.120.2` (`0ef5ecb01f25edd801d06d624fcc35740294c589`); source in pinned `Libraries/Libc/collections` | APSL-2.0 | 57/57 | — | built from the pinned Libc tree (ADR-142): 57/57 exports match `Docs/spec/libsystem_collections-exports.md`, clean-room `os/base_private.h`, no gaps |
| system_configuration | `libsystem_configuration.dylib` | `configd-1405.120.5` (`559924ee23764d232f741cf558b56d8d02a8c6ab`); pinned in `Services/configd` | APSL-2.0 | 3/36 (subset) | 33 | built client half from the pinned tree (ADR-145): 3 exports match `Docs/spec/libsystem_configuration-exports.md`, 1 gap per target (libxpc) |
| system_coreservices | `libsystem_coreservices.dylib` | not published (not in `release.json`; repo not found) | ours: BSD-2-Clause | 18/18 | — | clean-room subset built (ADR-150): 3 exports match `Docs/spec/libsystem_coreservices-exports.md`; 15 names open |
| system_darwin | `libsystem_darwin.dylib` | `Libc-1752.120.2`; source in pinned `Libraries/Libc/libdarwin` | APSL-2.0 | 75/75 | — | built from the pinned Libc tree (ADR-143): 75/75 exports match `Docs/spec/libsystem_darwin-exports.md`, Libc patch `0008` drops the APFS dirstat include, clean-room headers, 5 gaps per target |
| system_dnssd | `libsystem_dnssd.dylib` | `mDNSResponder-2881.120.11` (`c16f1a866d44a39570f4d738688ce14a228f44bf`); pinned in `Services/mDNSResponder` | Apache-2.0 (BSD-3-Clause parts) | 61/61 (+15 internal) | — | built from the pinned tree (ADR-147): 76 exports match `Docs/spec/libsystem_dnssd-exports.md`, `-DMDNS_NO_STRICT=1`, no gaps |
| system_info | `libsystem_info.dylib` | `Libinfo-600` (`123cdca31d05ad32c22c53947a83a11cd4f7d673`) | APSL-2.0 | 420/431 | 13 symbols for Libc (`getpwnam`, `getgrnam`, `getaddrinfo` helpers, `si_*`) | built import (ADR-152, ADR-140): all 8 subprojects, 3 private modules off, `Docs/spec/libsystem_info-exports.md` |
| system_notify | `libsystem_notify.dylib` | `Libnotify-348.120.4` (`427506fb4568a64bf38348615426debc209b0362`); pinned in `Services/Libnotify` | APSL-2.0 (headers; tree `APPLE_LICENSE` is 1.1, both allowed) | 23/23 | 5 symbols for Libc (`notify_post`, `notify_register_*`, `notify_check`) | built: `Manifests/libsystem_notify/sources.md`; ADR-138 |
| system_sandbox | `libsystem_sandbox.dylib` | not published (not in `release.json`; repo not found) | ours: BSD-2-Clause | 166/166 | — | clean-room subset built (ADR-149): 6 exports match `Docs/spec/libsystem_sandbox-exports.md`, `sandbox_init*` fail with `ENOTSUP`; 160 names open |
| system_sim_kernel | — | simulator only; not in `release.json`; absent from the macOS 26.5 SDK tbd (HTTP 404) | — | — | — | excluded (ADR-154) |
| system_sim_platform | — | simulator only; not in `release.json`; absent from the macOS 26.5 SDK tbd (HTTP 404) | — | — | — | excluded (ADR-154) |
| system_sim_pthread | — | simulator only; not in `release.json`; absent from the macOS 26.5 SDK tbd (HTTP 404) | — | — | — | excluded (ADR-154) |
| system_trace | `libsystem_trace.dylib` | not published (not in `release.json`; repo not found) | ours: BSD-2-Clause | 196/196 | 3 symbols for Libc (`__os_log_default`, `os_log_pack_send_and_compose`, `os_log_send_and_compose`) plus `os_assert_log`/`os_crash` used by libclosure | clean-room subset built (ADR-160, ADR-139): 8 exports match `Docs/spec/libsystem_trace-exports.md`, `forge test libsystem_trace`; 188 names and `os_assert_log`/`os_crash` still open |
| unwind | `libunwind.dylib` | `libunwind` repo exists but is not in `release.json`; its newest tag is `libunwind-35.4` (not a 26.5 tag) | LLVM: Apache-2.0 WITH LLVM-exception | 43/43 | 5 symbols for compiler-rt and 1 for libclosure (`_Unwind_*`) | built from the pinned llvm-project's libunwind (ADR-153): 42 exports match `Docs/spec/libunwind-exports.md`, `forge test libunwind`; the 43rd name is an Apple private extension not in the sources (Gap) |
| xpc | `libxpc.dylib` | not published (not in `release.json`; repo not found) | ours: BSD-2-Clause | 798/798 (install name and version `pending-probe`) | 1 symbol for Libc (`_bootstrap_parent`) | clean-room, spec first, starting with what Libc and libdispatch need (ADR-160, ADR-158) |

## Optional members

| Member | Dylib | Apple project at `macos-265` | Licence | tbd exports x86_64/arm64 | Plan |
|---|---|---|---|---|
| keymgr | `libkeymgr.dylib` | `keymgr-31` (`fef099f2f87bcdd4b472305e0061f313999e694e`); source is GPL-2.0 | GPL-2.0: rejected | 11/11 | built: our own clean-room library, no GPL source (ADR-136) |
| quarantine | `libquarantine.dylib` | not published (not in `release.json`; repo not found) | — | 78/78 | defer (ADR-155) |
| system_containermanager | `libsystem_containermanager.dylib` | not published (not in `release.json`; repo not found) | — | 400/400 | defer (ADR-155) |
| system_darwindirectory | `libsystem_darwindirectory.dylib` | not published (not in `release.json`; repo not found) | — | 3/3 | defer (ADR-155) |
| system_eligibility | `libsystem_eligibility.dylib` | not published (not in `release.json`; repo not found) | — | 16/16 | defer (ADR-155) |
| system_featureflags | `libsystem_featureflags.dylib` | not published (not in `release.json`; repo not found) | — | 2/2 | defer (ADR-155) |
| system_networkextension | `libsystem_networkextension.dylib` | not published (not in `release.json`; repo not found) | — | 181/181 | defer (ADR-155) |
| system_sanitizers | `libsystem_sanitizers.dylib` | not published (not in `release.json`; repo not found) | — | 57/57 | defer (ADR-155) |
| system_secinit | `libsystem_secinit.dylib` | not published (not in `release.json`; repo not found) | — | 5/5 | defer (ADR-155) |
| system_symptoms | `libsystem_symptoms.dylib` | not published (not in `release.json`; repo not found) | — | 10/10 | defer (ADR-155) |
| system_trial | `libsystem_trial.dylib` | not published (not in `release.json`; repo not found) | — | 3/3 | defer (ADR-155) |

## Umbrella

`/usr/lib/libSystem.B.dylib` is the `Libsystem-1356` project, pinned in
`Libraries/libSystem` (`init.c`, `CompatibilityHacks.c`,
`requiredlibs`, `optionallibs`). Its macOS 26.5 tbd names `current-version`
1356, exports 27 symbols itself (`___crashreporter_info__`,
`_libSystem_init_after_boot_tasks_4launchd`, `_mach_init_routine`, and the 24
`R9289209$_*` interposing symbols on x86_64) and re-exports 38 libraries.
It links against every built required member and re-exports it: 26 today
(`Libc`, `libsyscall`, `libplatform`, `libpthread`, `libmalloc`, `libclosure`,
`libdispatch`, `compiler-rt`, `libcorecrypto`, `libsystem_m`, `libxpc`,
`libcopyfile`, `libmacho`, `libremovefile`, `libunwind`, `libsystem_asl`,
`libsystem_collections`, `libsystem_configuration`, `libsystem_coreservices`,
`libsystem_darwin`, `libsystem_dnssd`, `libsystem_info`, `libsystem_notify`,
`libsystem_sandbox`, `libsystem_trace`, `libcache`).
`forge` resolves `requiredlibs` and `optionallibs` itself (ADR-159); unbuilt
members are skipped and the calls to them in `init.c` are guarded behind
`HAVE_*` defaults of 0 by `Manifests/libSystem/patches` (the deferred
members are recorded in ADR-155/132/133). It installs the compatibility
symlinks (`libc.dylib` ... `libgcc_s.1.dylib`) and the `System.framework`
links from the upstream `xcodescripts` as install steps.

Umbrella policy: it is now allowed. Once every member it re-exports builds, build
the umbrella the way Apple's libSystem project does, linked honestly: no
`-undefined dynamic_lookup`, and `forge check-links` passing for both targets.

## Gap closure

The current `Manifests/known-gaps.toml` (macOS 26.5) entries by provider,
and what closes them:

| Provider | Symbols | Closed by |
|---|---|---|
| `libsystem_asl` | 11 | building `libsystem_asl` and linking it into Libc |
| `libsystem_info` | 13 | building `libsystem_info` and linking it into Libc |
| `libsystem_notify` | 5 | building `libsystem_notify` and linking it into Libc |
| `libsystem_trace` | 3 | implementing the three logging entry points in `libsystem_trace` |
| `libxpc` | 1 | building `libxpc` (`_bootstrap_parent`) and linking it into Libc |
| `libunwind` | 6 | building `libunwind`; compiler-rt and libclosure link it |
| `dyld` | 23 | closed: libdyld is built (ADR-134) |
| `objc4` | 7 | stays: `objc4` is the later Objective-C runtime work |
| `Libc` | 37 | declared dependency on Libc for compiler-rt/libclosure/libmalloc, or upward link where the pair is circular |
| `Libm` | 3 | libsystem_m already exports them; the stale entries drop when check-links reruns |
| `libclosure` | 4 | `libmalloc` declares libclosure as an upward link |
| `libdispatch` | 6 | `Libc` declares libdispatch as an upward link; compiler-rt drops its unused `dispatch_once_f` use or links it upward |
| `libdispatch (block.cpp)` | 2 | remove the placeholder entry; the block.cpp gap is recorded in the libdispatch spec |
| `libplatform` | 3 | build `_ffs`, `_flsl`, `_index` in libplatform from its pinned source |
| `libpthread` | 11 | implement the `work_interval_instance_*` API in libpthread (or link it upward) |
