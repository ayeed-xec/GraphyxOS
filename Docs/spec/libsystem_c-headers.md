<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_c headers

Libc's sources include headers that belong to other libSystem projects or to
Apple's private trees. This records each one Libc needs to compile, where it
comes from, and what it must declare. The clean-room headers live in
`Manifests/Libc/include/`. `Manifests/Libc/manifest.toml` stages the headers
Libc itself needs into its generated include directory; the four public math
headers are staged under `usr/include` by `Manifests/libsystem_m-headers` for
every component that compiles against libSystem's C headers.

## Clean-room headers

Apple publishes the interfaces below through the macOS man pages and the POSIX
and C standards, but the projects that ship them (`libsystem_info`,
`libsystem_m`, `libsystem_asl`, `liblaunch`) are not ported yet (they are out of
scope for libsystem_c; see the original task's out-of-scope list). Each header
declares the interface only. The functions are named in Libc's known-gap list
under their provider so the link stays honest.

| Header | Standard or man page | What it declares | Libc user |
| --- | --- | --- | --- |
| `pwd.h` | POSIX `getpwnam(3)`/`getpwuid(3)` | `struct passwd` with macOS field order (`pw_change`, `pw_class` included), `getpwnam`, `getpwuid`, their `_r` forms, `getpwent`/`setpwent`/`endpwent`/`setpassent` | `gen/crypt.c`, `gen/FreeBSD/getlogin.c`, `gen/FreeBSD/glob.c`, `gen/FreeBSD/readpassphrase.c`, `gen/utmpx-darwin.c`, `posix1e/acl_translate.c`, `sys/getgroups.c` |
| `grp.h` | POSIX `getgrnam(3)`/`getgrgid(3)` | `struct group`, `getgrnam`, `getgrgid`, their `_r` forms, `getgrent`/`setgrent`/`endgrent`/`setgroupent` | `posix1e/acl_translate.c`, `sys/getgroups.c` |
| `math.h` | ISO C17 7.12 | `HUGE_VAL*`, `INFINITY`, `NAN`, `FP_*` classes, `fpclassify`/`isfinite`/`isinf`/`isnan`/`isnormal`/`signbit` (compiler builtins), and the double/float/long-double function declarations | gdtoa, `stdio/FreeBSD/printfcommon.h`, `stdio/FreeBSD/xprintf_float.c`, `stdlib/strtofp.c`, `gen/FreeBSD/time.c` |
| `fenv.h` | ISO C17 7.6 | `fenv_t` and `fexcept_t` laid out for x86_64 and arm64, `FE_*` exception and rounding encodings, `fe*` functions | gdtoa (`gdtoaimp.h`), `stdio/FreeBSD/printfcommon.h` |
| `arpa/nameser.h` | BIND 9 `ns_*` header as on macOS | message size constants (`NS_INADDRSZ`, `NS_IN6ADDRSZ`, `NS_INT16SZ`, ...) and `NS_GET*`/`NS_PUT*` helpers | `net/inet_ntop.c`, `net/inet_pton.c`, `net/FreeBSD/inet_net_pton.c`, `net/FreeBSD/nsap_addr.c` |
| `ifaddrs.h` | BSD `getifaddrs(3)` | `struct ifaddrs` with the `ifa_broadaddr`/`ifa_dstaddr` union, `getifaddrs`, `freeifaddrs` | `net/FreeBSD/sourcefilter.c` |
| `asl.h` | Apple System Log `asl(3)` | `asl_object_t`, object, level, option and query-operator constants, `asl_new`, `asl_set`, `asl_set_query`, `asl_append`, `asl_send`, `asl_close`, `asl_release`, `asl_get`, `asl_next`, `asl_match`, `asl_open`, `asl_log`, `asl_vlog` | `gen/utmpx-darwin.c` |
| `membership.h` | `mbr_uid_to_uuid(3)` and friends | `ID_TYPE_*`, `mbr_uid_to_uuid`, `mbr_gid_to_uuid`, `mbr_uuid_to_id`, `mbr_check_membership`, `mbr_check_service_membership` | `posix1e/acl_translate.c` |
| `membershipPriv.h` | private extensions of membership API | `mbr_user_name_to_uuid`, `mbr_group_name_to_uuid`, `mbr_uuid_to_id_with_gid`, `mbr_check_membership_by_id`, `mbr_set_uid`/`mbr_get_uid`, `mbr_set_gid`/`mbr_get_gid` | included by `posix1e/acl_translate.c` |
| `resolv.h` | `resolver(5)`, `res_init(3)` | `struct __res_state`, `_res`, `res_init`, `res_query`, `res_search`, `res_mkquery`, `res_send`, `dn_comp`, `dn_expand` | `net/FreeBSD/nsap_addr.c` (includes it without calling into it) |
| `servers/bootstrap.h` | launchd `bootstrap(3)` | `name_t`, `bootstrap_port`, `bootstrap_check_in*`, `bootstrap_look_up*`, `bootstrap_register`, `bootstrap_subset`, `bootstrap_parent`, `bootstrap_create_server` | `gen/FreeBSD/daemon.c` |
| `bootstrap_priv.h` | `bootstrap_strerror(3)`, launchd `bootstrap_priv.h` | `BOOTSTRAP_PER_PID_SERVICE` .. `BOOTSTRAP_FORCE_LOCAL` lookup flags (1 << 0 .. 1 << 4), `BOOTSTRAP_NOT_PRIVILEGED` .. `BOOTSTRAP_NO_CHILDREN` (1100-1105), `bootstrap_strerror` | `libdarwin/internal.h` |

`os/log_private.h` is the one private header that belongs to a component this
tree owns: it is added to `Libraries/libsystem_trace/include/os/` and recorded
in `Docs/spec/os-log.md`.

## Headers staged from the tree

These are the tree's own published headers; the owning project is ported
enough to provide them, and Libc stages them into its generated include
directory:

| Header | Source in the tree |
| --- | --- |
| `architecture/i386/asm_help.h`, `architecture/i386/reg_help.h` | `Kernel/xnu/EXTERNAL_HEADERS/architecture/i386/` (the same files libsyscall stages) |
| `mach-o/getsect.h` | `Manifests/libSystem-headers/include/mach-o/getsect.h` (as libmalloc stages it) |
| `notify.h`, `notify_keys.h` | `Services/Libnotify/` |
| `Block.h`, `Block_private.h`, `dispatch/dispatch.h` | `libclosure-headers`, `libdispatch-headers` (ordinary dependencies, not staged) |
