<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_c source coverage

Pinned tree: `Libraries/Libc` (Libc-1752.120.2, APSL-2.0). Surveyed with
`forge xcode survey Libraries/Libc/Libc.xcodeproj/project.pbxproj libsystem_c.dylib --platform macosx --arch x86_64`
for `macosx` on `x86_64` and `arm64` (ADR-118); outputs `.scratch/survey-x86.json`
and `.scratch/survey-arm64.json`. Apple builds twelve static archives
(`BUILD_ARCHIVES` in `Libraries/Libc/xcodescripts/libc.xcconfig`) and links
`libsystem_c.dylib` from all of them. forge has no archive step: the manifest
compiles every archive source directly into `libsystem_c.dylib` (ADR-119).

The manifest builds **564** sources on both targets, plus `x86_64/gen/mcount.s`
on `x86_64-graphyx` only (`flags.x86_64-graphyx.sources` in the manifest),
and compiles **31** variant sources on `x86_64-graphyx` (CANCELABLE 13,
DARWINEXTSN 5, INODE32 12, PRE1050 1) and **18** on `arm64-graphyx`
(CANCELABLE 13, DARWINEXTSN 5). One variant file, `sys/getgroups.c`, is
compiled only as a variant (`$DARWIN_EXTSN`); the other variant files are
also compiled in the base pass with the base macro set.

## Archives and what forge builds

| Apple archive or target | Sources | forge |
| --- | --- | --- |
| `Platform` | `darwin/forceLibcToBuild.c` and `$(ARCH_FAMILY)/gen/*.s` (`x86_64/gen/mcount.s`; no arm64 file) | compiled into the dylib; `x86_64/gen/mcount.s` via `flags` |
| `Base` | 98 in project, 3 excluded by `EXCLUDED_SOURCE_FILE_NAMES` (`gen/nlist.c`, `darwin/kvm.c`, `sys/OSMemoryNotification.c`) = 95 | compiled into the dylib |
| `FreeBSD` | 436 (the project lists `string/FreeBSD/stdlib/FreeBSD/strtonum.c`; the file is `stdlib/FreeBSD/strtonum.c`) | compiled into the dylib |
| `NetBSD` | 4 | compiled into the dylib |
| `TRE` | 9 | compiled into the dylib |
| `FortifySource` | 18 | compiled into the dylib |
| `vCancelable` | 13 (`VARIANT_CANCELABLE_INCLUDE`) | `[[variant]]` CANCELABLE |
| `vDarwinExtsn` | 5 (`VARIANT_DARWINEXTSN_INCLUDE`) | `[[variant]]` DARWINEXTSN |
| `vDarwinExtsnCancelable` | 0 on both targets (`VARIANT_DARWINEXTSN_CANCELABLE_INCLUDE` is not set and the macro has no include list) | no manifest entry |
| `vPre1050` | 1 on `x86_64` (`daemon.c`), 0 on `arm64` (`VARIANT_PRE1050_INCLUDE_macosx_x86_64`) | `[[variant]]` PRE1050, `targets = ["x86_64-graphyx"]` |
| `vLegacy` | 0 on both (`VARIANT_LEGACY_INCLUDE_macosx_i386` only) | no manifest entry |
| `vInode32` | 12 on `x86_64`, 0 on `arm64` (`VARIANT_INODE32_INCLUDE_macosx_x86_64`; the `_i386` list is the same 12) | `[[variant]]` INODE32, `targets = ["x86_64-graphyx"]` |
| `libsystem_c.dylib` target | 2: `darwin/forceLibcToBuild.c` (shared with Platform) and `darwin/compatibility_hacks.c` | compiled into the dylib |
| `Variant_DYLD` (static `libc.a`) | 27 listed, 1 absent (`reallocf.c`), see below | not built (dyld not ported); listed for completeness |

Apple links with `-all_load`, `-umbrella System`, `-interposable_list`
(`build_linklists.sh`) and `-unexported_symbols_list` for `$VARIANT` names; forge
links the objects and exports the variant names directly, following the
symbols in `Docs/spec/libsystem_c-exports.md` (ADR-120).

## Build phases and xcodescripts

The survey of the `libsystem_c.dylib` target and the archive/variant targets
found these shell and archive phases that run scripts from
`Libraries/Libc/xcodescripts/`:

| Phase | Script | What Apple does | forge handling |
| --- | --- | --- | --- |
| Enforce SUPPORTED_PLATFORMS | `abort_unsupported.sh` | aborts a build for an SDK platform not in `SUPPORTED_PLATFORMS` | not ported: forge builds only `macosx` targets and has no iOS/watchOS/etc. SDKs |
| Generate libc-features.h | `generate_features.pl` | writes `libc-features.h` from the `Platforms/macosx/Makefile*.inc` feature lists | `forge libc-features` (`[[generate]]` in the manifest, ADR-106) |
| Patch Headers for Variants (variant targets) | `patch_headers_variants.pl` | copies headers into a variant include tree with `__DARWIN_ALIAS` wrapped in `LIBC_ALIAS_<NAME>` so each variant object gets the right symbol suffix | not ported: the manifest passes compile the pinned headers with `-DBUILDING_VARIANT` and the `VARIANT_*` macros; the pinned `include/sys/cdefs.h` and source guards select the suffixes, and per-file `LIBC_ALIAS_*` flags are in `[[file_flags]]` |
| Build Link Lists | `build_linklists.sh` | runs `nm` over each `lib*.a` to write `normal.linklist`, `debug.linklist`, `interposable.list` and `unexport.list`, and touches `deps.c` | not ported: no static archives and no linklist; forge links the objects itself |
| Remove deps.c | inline shell | `rm -f "$DERIVED_FILES_DIR/deps.c"` | not ported: `deps.c` is only a timestamp file for `build_linklists.sh` |
| Install Headers | `headers.sh` | installs the project headers into the SDK | not ported: header installation is out of scope of the dylib; the headers Libc needs are staged by the manifest (below) |
| Sanitise Headers | `sanitise_headers.sh` (`strip-header.ed`) | strips visibility macros from installed headers with a sed script | not ported: SDK header installation is out of scope |
| Install Manpages | `manpages.sh` | installs man pages from `Libraries/Libc/man` | not ported: documentation install is out of scope |

The ExclaveKit targets (`libc_exclavekit.xcconfig`, `prepare_exclavekit_headers.sh`,
`prepare_exclavecore_headers.sh`, `skip_installhdrs.sh`, `force_libc_to_build.sh`)
are not part of `libsystem_c.dylib` and are not ported.

## Variants

Each variant compiles its listed files a second time with the variant macros
in addition to the base macro set (`__LIBC__ __DARWIN_UNIX03=1
__DARWIN_64_BIT_INO_T=1 __DARWIN_NON_CANCELABLE=1 __DARWIN_VERS_1050=1
_FORTIFY_SOURCE=0`).

### CANCELABLE

Targets: `x86_64-graphyx` and `arm64-graphyx`. Flags: `-DBUILDING_VARIANT`, `-DVARIANT_CANCELABLE`, `-U__DARWIN_NON_CANCELABLE`, `-D__DARWIN_NON_CANCELABLE=0`.

`compat-43/FreeBSD/creat.c`, `compat-43/sigcompat.c`, `gen/FreeBSD/lockf.c`, `gen/nanosleep.c`, `gen/FreeBSD/pause.c`, `gen/FreeBSD/sleep.c`, `gen/FreeBSD/termios.c`, `gen/FreeBSD/usleep.c`, `gen/FreeBSD/wait.c`, `gen/FreeBSD/waitpid.c`, `net/FreeBSD/recv.c`, `net/FreeBSD/send.c`, `stdlib/FreeBSD/system.c`.

### DARWINEXTSN

Targets: `x86_64-graphyx` and `arm64-graphyx`. Flags: `-DBUILDING_VARIANT`, `-DVARIANT_DARWINEXTSN`.

`gen/FreeBSD/popen.c`, `stdio/FreeBSD/fdopen.c`, `stdio/FreeBSD/fopen.c`, `stdlib/FreeBSD/realpath.c`, `sys/getgroups.c`.

### INODE32

Targets: `x86_64-graphyx`. Flags: `-DBUILDING_VARIANT`, `-U__DARWIN_64_BIT_INO_T`, `-D__DARWIN_64_BIT_INO_T=0`, `-DVARIANT_INODE32`.

`gen/fts.c`, `gen/FreeBSD/getmntinfo.c`, `gen/FreeBSD/glob.c`, `gen/nftw.c`, `gen/FreeBSD/opendir.c`, `gen/FreeBSD/readdir.c`, `gen/FreeBSD/rewinddir.c`, `gen/FreeBSD/scandir.c`, `gen/FreeBSD/seekdir.c`, `gen/FreeBSD/telldir.c`, `gen/FreeBSD/scandir_b.c`, `sys/statx_np.c`.

### PRE1050

Targets: `x86_64-graphyx`. Flags: `-DBUILDING_VARIANT`, `-U__DARWIN_VERS_1050`, `-D__DARWIN_VERS_1050=0`, `-DVARIANT_PRE1050`.

`gen/FreeBSD/daemon.c`.

`VARIANT_DARWINEXTSN_CANCELABLE` is defined in `variants.xcconfig` but has no
include list, and LEGACY on `macosx` has sources only for `i386`; neither
produces objects on `x86_64` or `arm64`. The `i386`-only variant sources
(`compat-43/setregid.c`, `compat-43/setreuid.c`, `gen/FreeBSD/timezone.c`,
`sys/msgctl.c`, `sys/semctl.c`, `sys/shmctl.c`) are in the project's variant
targets but in no variant list for these architectures and are not built.

### Variant_DYLD static archive (not built)

`Variant_DYLD` (`VARIANT_DYLD_INCLUDE` in `variants.xcconfig`) builds the
static `libc.a` for dyld with `-DVARIANT_STATIC -DVARIANT_CANCELABLE
-DVARIANT_DARWINEXTSN`. Its 27 files are not part of the dylib and dyld is
not ported:

`gen/FreeBSD/arc4random.c`, `gen/FreeBSD/closedir.c`, `gen/dirfd.c`, `gen/FreeBSD/getcwd.c`, `gen/FreeBSD/getpagesize.c`, `gen/nanosleep.c`, `gen/FreeBSD/opendir.c`, `gen/FreeBSD/readdir.c`, `gen/FreeBSD/scandir.c`, `gen/FreeBSD/sysctl.c`, `gen/FreeBSD/sysctlbyname.c`, `gen/FreeBSD/telldir.c`, `gen/FreeBSD/usleep.c`, `stdlib/FreeBSD/atexit.c`, `stdlib/FreeBSD/exit.c`, `sys/gettimeofday.c`, `stdlib/FreeBSD/heapsort.c`, `stdlib/FreeBSD/merge.c`, `stdlib/FreeBSD/qsort.c`, `stdlib/FreeBSD/realpath.c`, `string/bcopy.c`, `string/strcat.c`, `string/FreeBSD/strdup.c`, `string/FreeBSD/strrchr.c`, `sys/_libc_init.c`, `darwin/subsystem.c`. (`stdlib/reallocf.c` is named in `VARIANT_DYLD_INCLUDE` but does not exist in the pinned tree.)

## Generated and staged headers

`[[generate]]` entries in `Manifests/Libc/manifest.toml`:

- `libc-features.h`: `forge libc-features $src macosx $out` (reads `Platforms/macosx/Makefile.inc` and `Platforms/macosx/Makefile.x86_64.inc`).
- `architecture/i386/asm_help.h` and `architecture/i386/reg_help.h`: staged from `Kernel/xnu/EXTERNAL_HEADERS` (XNU).
- `mach-o/getsect.h`: staged from `Manifests/libSystem-headers/include`.
- `notify.h` and `notify_keys.h`: staged from `Services/Libnotify`.
- Clean-room restatements from `Manifests/Libc/include`: `arpa/nameser.h`, `asl.h`, `bootstrap_priv.h`, `fenv.h`, `grp.h`, `ifaddrs.h`, `math.h`, `membership.h`, `membershipPriv.h`, `pwd.h`, `resolv.h`, `servers/bootstrap.h` (see `Docs/spec/libsystem_c-headers.md`).

## Local patches

`Manifests/Libc/patches/series` (applied by `patchseries` to the build copy) holds:

- `0001-assumes-includes.patch`
- `0003-debug-section-symbols-weak.patch`

`gen/FreeBSD/arc4random.c` needs none: corecrypto's `ccrng()` and `ccrng_uniform()`
have the form it calls (ADR-352).

## Per-file flags

The manifest `[[file_flags]]` entries translate the project's per-file
`COMPILER_FLAGS` and xcconfig `*_CFLAGS`:

- `**/FreeBSD/*`, `stdlib/a64l.c`, `stdlib/grantpt.c`, `stdlib/l64a.c`, `stdlib/OpenBSD/ecvt.c`, `stdlib/OpenBSD/gcvt.c`, `stdlib/qsort_b.c`, `sys/OpenBSD/stack_protector.c`, `net/inet_ntop.c`, `net/inet_pton.c`: `-include`, `_fbsd_compat_.h`
- `**/NetBSD/*`: `-include`, `_nbsd_compat_.h`
- `regex/TRE/**`: `-DHAVE_CONFIG_H`
- `db/btree/FreeBSD/*`, `db/db/FreeBSD/*`, `db/hash/FreeBSD/*`, `db/mpool/FreeBSD/*`, `db/recno/FreeBSD/*`: `-D__DBINTERFACE_PRIVATE`
- `db/btree/FreeBSD/bt_open.c`, `db/btree/FreeBSD/bt_overflow.c`, `db/hash/FreeBSD/hash.c`, `db/hash/FreeBSD/hash_bigkey.c`, `db/hash/FreeBSD/hash_buf.c`, `db/hash/FreeBSD/hash_page.c`, `db/mpool/FreeBSD/mpool.c`, `db/recno/FreeBSD/rec_open.c`: `-UDEBUG`
- `db/recno/FreeBSD/rec_open.c`, `locale/FreeBSD/collate.c`, `locale/FreeBSD/setrunelocale.c`: `-D_DARWIN_UNLIMITED_STREAMS`
- `gen/FreeBSD/closedir.c`, `gen/FreeBSD/opendir.c`, `gen/FreeBSD/readdir.c`, `gen/FreeBSD/rewinddir.c`, `gen/FreeBSD/scandir.c`, `gen/FreeBSD/seekdir.c`, `gen/FreeBSD/telldir.c`: `-include`, `gen/__dirent.h`
- `locale/frune.c`, `locale/mbrune.c`, `locale/runedepreciated.c`, `locale/setinvalidrune.c`, `util/fparseln.c`: `-D__FBSDID=__RCSID`
- `stdlib/FreeBSD/psort_b.c`: `-DI_AM_PSORT_B`
- `stdlib/FreeBSD/psort_r.c`: `-DI_AM_PSORT_R`
- `stdlib/FreeBSD/realpath.c`: `-DLIBC_ALIAS_REALPATH`
- `uuid/uuidsrc/*`: `-include`, `uuid-config.h`

Base compile macros (`BASE_PREPROCESSOR_MACROS` plus the build settings in
`libc.xcconfig`): `-D__LIBC__ -D__DARWIN_UNIX03=1 -D__DARWIN_64_BIT_INO_T=1
-D__DARWIN_NON_CANCELABLE=1 -D__DARWIN_VERS_1050=1 -D_FORTIFY_SOURCE=0
-DDARWIN_BUILDING_LIBSYSTEM_DARWIN=1 -DOS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE=1
-fdollars-in-identifiers`; `arm64` also has `-Os`, `x86_64` compiles the
listed `.s` file. `stdlib/FreeBSD/realpath.c` is built with
`-DLIBC_ALIAS_REALPATH`; the `FreeBSD` and `NetBSD` compatibility headers use
`-include _fbsd_compat_.h` / `-include _nbsd_compat_.h`; the `*dir` calls use
`-include gen/__dirent.h`; `uuid/uuidsrc/*` uses `-include uuid-config.h`.

## Compiled sources

### Base (libBase.a) (95)

- `compat-43/sigaltstk.c`
- `compat-43/sigcompat.c`
- `gen/clock_gettime.c`
- `emulated/brk.c`
- `emulated/bsd_signal.c`
- `stdlib/strtofp.c`
- `emulated/lchflags.c`
- `emulated/lchmod.c`
- `emulated/lutimes.c`
- `emulated/statvfs.c`
- `gen/backtrace.c`
- `gen/confstr.c`
- `gen/crypt.c`
- `gen/devname.c`
- `gen/disklabel.c`
- `gen/errlst.c`
- `gen/filesec.c`
- `gen/fts.c`
- `gen/get_compat.c`
- `gen/getloadavg.c`
- `gen/getttyent.c`
- `gen/getusershell.c`
- `gen/getvfsbyname.c`
- `darwin/atexit_receipt.c`
- `gen/nanosleep.c`
- `gen/nftw.c`
- `gen/setlogin.c`
- `gen/sigsetops.c`
- `gen/strtofflags.c`
- `gen/thread_stack_pcs.c`
- `gen/uname.c`
- `gen/utmpx-darwin.c`
- `os/debug_private.c`
- `gmon/gmon.c`
- `locale/isctype.c`
- `string/bcopy.c`
- `locale/iswctype.c`
- `locale/xlocale.c`
- `posix1e/acl.c`
- `posix1e/acl_entry.c`
- `posix1e/acl_file.c`
- `posix1e/acl_flag.c`
- `posix1e/acl_perm.c`
- `posix1e/acl_translate.c`
- `darwin/subsystem.c`
- `stdtime/getdate.c`
- `stdtime/timezone_unix03.c`
- `stdio/xprintf_all_in_one.c`
- `stdio/xprintf_comp.c`
- `stdio/xprintf_domain.c`
- `stdio/xprintf_exec.c`
- `util/fparseln.c`
- `util/login_tty.c`
- `util/logwtmp.c`
- `util/mkpath_np.c`
- `gen/raise.c`
- `util/opendev.c`
- `util/pty.c`
- `uuid/uuidsrc/clear.c`
- `uuid/uuidsrc/compare.c`
- `uuid/uuidsrc/copy.c`
- `uuid/uuidsrc/gen_uuid.c`
- `uuid/uuidsrc/isnull.c`
- `uuid/uuidsrc/pack.c`
- `uuid/uuidsrc/parse.c`
- `uuid/uuidsrc/unpack.c`
- `uuid/uuidsrc/unparse.c`
- `emulated/tcgetsid.c`
- `sys/_libc_init.c`
- `sys/_libc_atfork.c`
- `sys/chmodx_np.c`
- `sys/crt_externs.c`
- `sys/fork.c`
- `sys/gettimeofday.c`
- `sys/openx_np.c`
- `sys/posix_spawn.c`
- `sys/settimeofday.c`
- `sys/sigaction.c`
- `sys/statx_np.c`
- `sys/umaskx_np.c`
- `locale/frune.c`
- `locale/mbrune.c`
- `locale/runedepreciated.c`
- `locale/setinvalidrune.c`
- `util/login.c`
- `util/logout.c`
- `sys/OSThermalNotification.c`
- `string/stpcpy.c`
- `string/stpncpy.c`
- `string/strcat.c`
- `string/strncat.c`
- `gen/sync_volume_np.c`
- `darwin/libc_hooks.c`
- `gen/dirfd.c`
- `os/assumes.c`

### FreeBSD (libFreeBSD.a) (436)

- `compat-43/FreeBSD/creat.c`
- `compat-43/FreeBSD/gethostid.c`
- `compat-43/FreeBSD/getwd.c`
- `compat-43/FreeBSD/killpg.c`
- `compat-43/FreeBSD/sethostid.c`
- `compat-43/FreeBSD/setpgrp.c`
- `compat-43/FreeBSD/setrgid.c`
- `compat-43/FreeBSD/setruid.c`
- `db/btree/FreeBSD/bt_close.c`
- `db/btree/FreeBSD/bt_conv.c`
- `db/btree/FreeBSD/bt_debug.c`
- `db/btree/FreeBSD/bt_delete.c`
- `db/btree/FreeBSD/bt_get.c`
- `db/btree/FreeBSD/bt_open.c`
- `db/btree/FreeBSD/bt_overflow.c`
- `db/btree/FreeBSD/bt_page.c`
- `db/btree/FreeBSD/bt_put.c`
- `db/btree/FreeBSD/bt_search.c`
- `db/btree/FreeBSD/bt_seq.c`
- `db/btree/FreeBSD/bt_split.c`
- `db/btree/FreeBSD/bt_utils.c`
- `db/db/FreeBSD/db.c`
- `db/hash/FreeBSD/hash.c`
- `db/hash/FreeBSD/hash_bigkey.c`
- `db/hash/FreeBSD/hash_buf.c`
- `db/hash/FreeBSD/hash_func.c`
- `db/hash/FreeBSD/hash_log2.c`
- `db/hash/FreeBSD/hash_page.c`
- `db/hash/FreeBSD/ndbm.c`
- `db/mpool/FreeBSD/mpool.c`
- `db/recno/FreeBSD/rec_close.c`
- `db/recno/FreeBSD/rec_delete.c`
- `db/recno/FreeBSD/rec_get.c`
- `db/recno/FreeBSD/rec_open.c`
- `db/recno/FreeBSD/rec_put.c`
- `db/recno/FreeBSD/rec_search.c`
- `db/recno/FreeBSD/rec_seq.c`
- `db/recno/FreeBSD/rec_utils.c`
- `string/FreeBSD/timingsafe_bcmp.c`
- `gdtoa/FreeBSD/_hdtoa.c`
- `gdtoa/FreeBSD/gdtoa-dmisc.c`
- `gdtoa/FreeBSD/gdtoa-dtoa.c`
- `gdtoa/FreeBSD/gdtoa-gdtoa.c`
- `gdtoa/FreeBSD/gdtoa-gmisc.c`
- `gdtoa/FreeBSD/gdtoa-misc.c`
- `gdtoa/FreeBSD/gdtoa-smisc.c`
- `gdtoa/FreeBSD/gdtoa-sum.c`
- `gdtoa/FreeBSD/gdtoa-ulp.c`
- `gdtoa/FreeBSD/glue.c`
- `gen/FreeBSD/_rand48.c`
- `gen/FreeBSD/alarm.c`
- `gen/FreeBSD/arc4random.c`
- `gen/FreeBSD/assert.c`
- `gen/FreeBSD/basename.c`
- `gen/FreeBSD/clock.c`
- `gen/FreeBSD/closedir.c`
- `gen/FreeBSD/ctermid.c`
- `gen/FreeBSD/daemon.c`
- `gen/FreeBSD/dirname.c`
- `gen/FreeBSD/drand48.c`
- `gen/FreeBSD/erand48.c`
- `gen/FreeBSD/err.c`
- `gen/FreeBSD/exec.c`
- `gen/FreeBSD/fmtcheck.c`
- `gen/FreeBSD/fmtmsg.c`
- `gen/FreeBSD/fnmatch.c`
- `gen/FreeBSD/ftok.c`
- `gen/FreeBSD/getbsize.c`
- `gen/FreeBSD/getcap.c`
- `gen/FreeBSD/getcwd.c`
- `gen/FreeBSD/gethostname.c`
- `gen/FreeBSD/getlogin.c`
- `gen/FreeBSD/getmntinfo.c`
- `gen/FreeBSD/getpagesize.c`
- `gen/FreeBSD/getpeereid.c`
- `gen/FreeBSD/getprogname.c`
- `gen/FreeBSD/glob.c`
- `gen/FreeBSD/isatty.c`
- `gen/FreeBSD/jrand48.c`
- `gen/FreeBSD/lcong48.c`
- `gen/FreeBSD/lockf.c`
- `gen/FreeBSD/lrand48.c`
- `gen/FreeBSD/mrand48.c`
- `gen/FreeBSD/nice.c`
- `gen/FreeBSD/nrand48.c`
- `gen/FreeBSD/opendir.c`
- `gen/FreeBSD/pause.c`
- `gen/FreeBSD/popen.c`
- `gen/FreeBSD/psignal.c`
- `gen/FreeBSD/readdir.c`
- `gen/FreeBSD/readpassphrase.c`
- `gen/FreeBSD/rewinddir.c`
- `gen/FreeBSD/scandir.c`
- `gen/FreeBSD/seed48.c`
- `gen/FreeBSD/seekdir.c`
- `gen/FreeBSD/sethostname.c`
- `gen/FreeBSD/setmode.c`
- `gen/FreeBSD/setprogname.c`
- `gen/FreeBSD/siginterrupt.c`
- `gen/FreeBSD/siglist.c`
- `gen/FreeBSD/signal.c`
- `gen/FreeBSD/sleep.c`
- `gen/FreeBSD/srand48.c`
- `gen/FreeBSD/stringlist.c`
- `gen/FreeBSD/sysconf.c`
- `gen/FreeBSD/sysctl.c`
- `gen/FreeBSD/sysctlbyname.c`
- `gen/FreeBSD/sysctlnametomib.c`
- `gen/FreeBSD/telldir.c`
- `gen/FreeBSD/termios.c`
- `gen/FreeBSD/time.c`
- `gen/FreeBSD/times.c`
- `gen/FreeBSD/ttyname.c`
- `gen/FreeBSD/ttyslot.c`
- `gen/FreeBSD/ualarm.c`
- `gen/FreeBSD/ulimit.c`
- `gen/FreeBSD/unvis.c`
- `gen/FreeBSD/usleep.c`
- `gen/FreeBSD/utime.c`
- `gen/FreeBSD/vis.c`
- `gen/FreeBSD/wait.c`
- `gen/FreeBSD/wait3.c`
- `gen/FreeBSD/waitpid.c`
- `locale/FreeBSD/ascii.c`
- `locale/FreeBSD/big5.c`
- `locale/FreeBSD/btowc.c`
- `locale/FreeBSD/collate.c`
- `locale/FreeBSD/collcmp.c`
- `locale/FreeBSD/euc.c`
- `locale/FreeBSD/fix_grouping.c`
- `locale/FreeBSD/gb18030.c`
- `locale/FreeBSD/gb2312.c`
- `locale/FreeBSD/gbk.c`
- `locale/FreeBSD/ldpart.c`
- `locale/FreeBSD/lmessages.c`
- `locale/FreeBSD/lmonetary.c`
- `locale/FreeBSD/lnumeric.c`
- `locale/FreeBSD/localeconv.c`
- `locale/FreeBSD/mblen.c`
- `locale/FreeBSD/mbrlen.c`
- `locale/FreeBSD/mbrtowc.c`
- `locale/FreeBSD/mbsinit.c`
- `locale/FreeBSD/mbsnrtowcs.c`
- `locale/FreeBSD/mbsrtowcs.c`
- `locale/FreeBSD/mbstowcs.c`
- `locale/FreeBSD/mbtowc.c`
- `locale/FreeBSD/mskanji.c`
- `locale/FreeBSD/nextwctype.c`
- `locale/FreeBSD/nl_langinfo.c`
- `locale/FreeBSD/nomacros.c`
- `locale/FreeBSD/none.c`
- `locale/FreeBSD/runetype.c`
- `locale/FreeBSD/setlocale.c`
- `locale/FreeBSD/setrunelocale.c`
- `locale/FreeBSD/table.c`
- `locale/FreeBSD/tolower.c`
- `locale/FreeBSD/toupper.c`
- `locale/FreeBSD/utf8.c`
- `locale/FreeBSD/wcrtomb.c`
- `locale/FreeBSD/wcsftime.c`
- `locale/FreeBSD/wcsnrtombs.c`
- `locale/FreeBSD/wcsrtombs.c`
- `locale/FreeBSD/wcstod.c`
- `locale/FreeBSD/wcstof.c`
- `locale/FreeBSD/wcstoimax.c`
- `locale/FreeBSD/wcstol.c`
- `locale/FreeBSD/wcstold.c`
- `locale/FreeBSD/wcstoll.c`
- `locale/FreeBSD/wcstombs.c`
- `locale/FreeBSD/wcstoul.c`
- `locale/FreeBSD/wcstoull.c`
- `locale/FreeBSD/wcstoumax.c`
- `locale/FreeBSD/wctob.c`
- `locale/FreeBSD/wctomb.c`
- `locale/FreeBSD/wctrans.c`
- `locale/FreeBSD/wctype.c`
- `locale/FreeBSD/wcwidth.c`
- `net/FreeBSD/addr2ascii.c`
- `net/FreeBSD/ascii2addr.c`
- `net/FreeBSD/inet_addr.c`
- `stdio/FreeBSD/open_memstream.c`
- `net/FreeBSD/inet_lnaof.c`
- `net/FreeBSD/inet_makeaddr.c`
- `net/FreeBSD/inet_net_ntop.c`
- `net/FreeBSD/inet_net_pton.c`
- `net/FreeBSD/inet_neta.c`
- `net/FreeBSD/inet_netof.c`
- `net/FreeBSD/inet_network.c`
- `net/FreeBSD/inet_ntoa.c`
- `net/FreeBSD/linkaddr.c`
- `net/FreeBSD/nsap_addr.c`
- `net/FreeBSD/recv.c`
- `net/FreeBSD/send.c`
- `net/FreeBSD/sockatmark.c`
- `net/FreeBSD/sourcefilter.c`
- `nls/FreeBSD/msgcat.c`
- `stdio/FreeBSD/_flock_stub.c`
- `stdio/FreeBSD/asprintf.c`
- `stdio/FreeBSD/clrerr.c`
- `stdio/FreeBSD/dprintf.c`
- `stdio/FreeBSD/fclose.c`
- `stdio/FreeBSD/fdopen.c`
- `stdio/FreeBSD/feof.c`
- `stdio/FreeBSD/ferror.c`
- `stdio/FreeBSD/fflush.c`
- `stdio/FreeBSD/fgetc.c`
- `stdio/FreeBSD/fgetln.c`
- `stdio/FreeBSD/fgetpos.c`
- `stdio/FreeBSD/fgets.c`
- `stdio/FreeBSD/fgetwc.c`
- `stdio/FreeBSD/fgetwln.c`
- `stdio/FreeBSD/fgetws.c`
- `stdio/FreeBSD/fileno.c`
- `stdio/FreeBSD/findfp.c`
- `stdio/FreeBSD/flags.c`
- `stdio/FreeBSD/fopen.c`
- `stdio/FreeBSD/fprintf.c`
- `stdio/FreeBSD/fpurge.c`
- `stdio/FreeBSD/fputc.c`
- `stdio/FreeBSD/fputs.c`
- `stdio/FreeBSD/fputwc.c`
- `stdio/FreeBSD/fputws.c`
- `stdlib/FreeBSD/strtonum.c`
- `stdio/FreeBSD/fread.c`
- `stdio/FreeBSD/freopen.c`
- `stdio/FreeBSD/fscanf.c`
- `stdio/FreeBSD/fseek.c`
- `stdio/FreeBSD/fsetpos.c`
- `stdio/FreeBSD/ftell.c`
- `stdio/FreeBSD/funopen.c`
- `stdio/FreeBSD/fvwrite.c`
- `stdio/FreeBSD/fwalk.c`
- `stdio/FreeBSD/fwide.c`
- `stdio/FreeBSD/fwprintf.c`
- `stdio/FreeBSD/fwrite.c`
- `stdio/FreeBSD/fwscanf.c`
- `stdio/FreeBSD/getc.c`
- `stdio/FreeBSD/getchar.c`
- `stdio/FreeBSD/getdelim.c`
- `stdio/FreeBSD/getline.c`
- `stdio/FreeBSD/gets.c`
- `stdio/FreeBSD/getw.c`
- `stdio/FreeBSD/getwc.c`
- `stdio/FreeBSD/getwchar.c`
- `stdio/FreeBSD/makebuf.c`
- `stdio/FreeBSD/mktemp.c`
- `stdio/FreeBSD/perror.c`
- `string/FreeBSD/rpmatch.c`
- `stdio/FreeBSD/printf-pos.c`
- `stdio/FreeBSD/printf.c`
- `stdio/FreeBSD/putc.c`
- `stdio/FreeBSD/putchar.c`
- `stdio/FreeBSD/puts.c`
- `stdio/FreeBSD/putw.c`
- `stdio/FreeBSD/putwc.c`
- `stdio/FreeBSD/putwchar.c`
- `stdio/FreeBSD/refill.c`
- `stdio/FreeBSD/remove.c`
- `stdio/FreeBSD/rewind.c`
- `stdio/FreeBSD/rget.c`
- `stdio/FreeBSD/scanf.c`
- `stdio/FreeBSD/setbuf.c`
- `stdio/FreeBSD/setbuffer.c`
- `stdio/FreeBSD/setvbuf.c`
- `stdio/FreeBSD/snprintf.c`
- `stdio/FreeBSD/sprintf.c`
- `stdio/FreeBSD/sscanf.c`
- `stdio/FreeBSD/stdio.c`
- `stdio/FreeBSD/swprintf.c`
- `stdio/FreeBSD/swscanf.c`
- `stdio/FreeBSD/tempnam.c`
- `stdio/FreeBSD/tmpfile.c`
- `stdio/FreeBSD/tmpnam.c`
- `stdio/FreeBSD/ungetc.c`
- `stdio/FreeBSD/ungetwc.c`
- `stdio/FreeBSD/vasprintf.c`
- `stdio/FreeBSD/vdprintf.c`
- `stdio/FreeBSD/vfprintf.c`
- `stdio/FreeBSD/vfscanf.c`
- `stdio/FreeBSD/vfwprintf.c`
- `stdio/FreeBSD/vfwscanf.c`
- `stdio/FreeBSD/vprintf.c`
- `stdio/FreeBSD/vscanf.c`
- `stdio/FreeBSD/vsnprintf.c`
- `stdio/FreeBSD/vsprintf.c`
- `stdio/FreeBSD/vsscanf.c`
- `stdio/FreeBSD/vswprintf.c`
- `stdio/FreeBSD/vswscanf.c`
- `stdio/FreeBSD/vwprintf.c`
- `stdio/FreeBSD/vwscanf.c`
- `stdio/FreeBSD/wbuf.c`
- `stdio/FreeBSD/wprintf.c`
- `stdio/FreeBSD/wscanf.c`
- `stdio/FreeBSD/wsetup.c`
- `stdio/FreeBSD/open_wmemstream.c`
- `stdtime/FreeBSD/asctime.c`
- `stdtime/FreeBSD/difftime.c`
- `stdtime/FreeBSD/ftime.c`
- `stdtime/FreeBSD/localtime.c`
- `stdtime/FreeBSD/strftime.c`
- `stdtime/FreeBSD/strptime.c`
- `stdtime/FreeBSD/time32.c`
- `stdtime/FreeBSD/timelocal.c`
- `string/FreeBSD/memmem.c`
- `string/FreeBSD/rindex.c`
- `string/FreeBSD/strcasecmp.c`
- `string/FreeBSD/strcasestr.c`
- `string/FreeBSD/strchrnul.c`
- `string/FreeBSD/strcoll.c`
- `string/FreeBSD/strcspn.c`
- `string/FreeBSD/strdup.c`
- `string/FreeBSD/strerror.c`
- `string/FreeBSD/strmode.c`
- `string/FreeBSD/strndup.c`
- `string/FreeBSD/strnstr.c`
- `string/FreeBSD/strpbrk.c`
- `string/FreeBSD/strrchr.c`
- `string/FreeBSD/strsep.c`
- `string/FreeBSD/strsignal.c`
- `string/FreeBSD/strspn.c`
- `string/FreeBSD/strtok.c`
- `string/FreeBSD/strxfrm.c`
- `string/FreeBSD/swab.c`
- `string/FreeBSD/wcpcpy.c`
- `string/FreeBSD/wcpncpy.c`
- `string/FreeBSD/wcscasecmp.c`
- `string/FreeBSD/wcscat.c`
- `string/FreeBSD/wcschr.c`
- `string/FreeBSD/wcscmp.c`
- `string/FreeBSD/wcscoll.c`
- `string/FreeBSD/wcscpy.c`
- `gen/FreeBSD/wordexp.c`
- `string/FreeBSD/wcscspn.c`
- `string/FreeBSD/wcsdup.c`
- `string/FreeBSD/wcslcat.c`
- `string/FreeBSD/wcslcpy.c`
- `string/FreeBSD/wcslen.c`
- `string/FreeBSD/wcsncasecmp.c`
- `string/FreeBSD/wcsncat.c`
- `string/FreeBSD/wcsncmp.c`
- `string/FreeBSD/wcsncpy.c`
- `string/FreeBSD/wcsnlen.c`
- `string/FreeBSD/wcspbrk.c`
- `string/FreeBSD/wcsrchr.c`
- `string/FreeBSD/wcsspn.c`
- `stdio/FreeBSD/fmemopen.c`
- `string/FreeBSD/wcsstr.c`
- `string/FreeBSD/wcstok.c`
- `string/FreeBSD/wcswidth.c`
- `string/FreeBSD/wcsxfrm.c`
- `string/FreeBSD/wmemchr.c`
- `string/FreeBSD/wmemcmp.c`
- `string/FreeBSD/wmemcpy.c`
- `string/FreeBSD/wmemmove.c`
- `string/FreeBSD/wmemset.c`
- `regex/FreeBSD/regerror.c`
- `stdlib/FreeBSD/abort.c`
- `locale/FreeBSD/utf2.c`
- `sys/OpenBSD/stack_protector.c`
- `stdlib/a64l.c`
- `stdlib/FreeBSD/_Exit_.c`
- `stdlib/FreeBSD/abs.c`
- `stdlib/FreeBSD/atexit.c`
- `stdlib/FreeBSD/atof.c`
- `stdlib/FreeBSD/atoi.c`
- `stdlib/FreeBSD/atol.c`
- `stdlib/FreeBSD/atoll.c`
- `stdlib/FreeBSD/bsearch.c`
- `stdlib/FreeBSD/div.c`
- `stdlib/FreeBSD/exit.c`
- `stdlib/FreeBSD/getenv.c`
- `stdlib/FreeBSD/getopt.c`
- `stdlib/FreeBSD/getopt_long.c`
- `stdlib/FreeBSD/getsubopt.c`
- `stdlib/FreeBSD/hcreate.c`
- `stdlib/FreeBSD/heapsort.c`
- `stdlib/FreeBSD/imaxabs.c`
- `stdlib/FreeBSD/imaxdiv.c`
- `stdlib/FreeBSD/insque.c`
- `stdlib/FreeBSD/labs.c`
- `stdlib/FreeBSD/ldiv.c`
- `stdlib/FreeBSD/llabs.c`
- `stdlib/FreeBSD/lldiv.c`
- `stdlib/FreeBSD/lsearch.c`
- `stdlib/FreeBSD/merge.c`
- `stdlib/FreeBSD/putenv.c`
- `stdlib/FreeBSD/qsort.c`
- `stdlib/FreeBSD/qsort_r.c`
- `stdlib/FreeBSD/radixsort.c`
- `stdlib/FreeBSD/rand.c`
- `stdlib/FreeBSD/random.c`
- `stdlib/FreeBSD/realpath.c`
- `stdlib/FreeBSD/remque.c`
- `stdlib/FreeBSD/setenv.c`
- `stdlib/FreeBSD/strhash.c`
- `stdlib/FreeBSD/strtoimax.c`
- `stdlib/FreeBSD/strtol.c`
- `stdlib/FreeBSD/strtoll.c`
- `stdlib/FreeBSD/strtoq.c`
- `stdlib/FreeBSD/strtoul.c`
- `stdlib/FreeBSD/strtoull.c`
- `stdlib/FreeBSD/strtoumax.c`
- `stdlib/FreeBSD/strtouq.c`
- `stdlib/FreeBSD/system.c`
- `stdlib/FreeBSD/tdelete.c`
- `stdlib/FreeBSD/tfind.c`
- `stdlib/FreeBSD/tsearch.c`
- `stdlib/FreeBSD/twalk.c`
- `stdlib/grantpt.c`
- `stdlib/l64a.c`
- `stdlib/OpenBSD/ecvt.c`
- `stdlib/OpenBSD/gcvt.c`
- `stdlib/qsort_b.c`
- `stdlib/FreeBSD/heapsort_b.c`
- `stdlib/FreeBSD/heapsort_r.c`
- `gdtoa/FreeBSD/_ldtoa.c`
- `gen/FreeBSD/timespec_get.c`
- `locale/FreeBSD/rune.c`
- `stdlib/FreeBSD/merge_b.c`
- `stdlib/FreeBSD/psort.c`
- `stdlib/FreeBSD/psort_b.c`
- `stdlib/FreeBSD/psort_r.c`
- `gen/FreeBSD/scandir_b.c`
- `gen/FreeBSD/getmntinfo64.c`
- `net/inet_ntop.c`
- `net/inet_pton.c`
- `stdio/FreeBSD/xprintf_errno.c`
- `stdio/FreeBSD/xprintf_float.c`
- `stdio/FreeBSD/xprintf_hexdump.c`
- `stdio/FreeBSD/xprintf_int.c`
- `stdio/FreeBSD/xprintf_quote.c`
- `stdio/FreeBSD/xprintf_str.c`
- `stdio/FreeBSD/xprintf_time.c`
- `stdio/FreeBSD/xprintf_vis.c`
- `stdio/FreeBSD/xprintf.c`
- `stdlib/FreeBSD/quick_exit.c`

### NetBSD (libNetBSD.a) (4)

- `gen/NetBSD/utmpx.c`
- `stdlib/NetBSD/strfmon.c`
- `string/NetBSD/memset_s.c`
- `gen/NetBSD/rb.c`

### TRE (libTRE.a) (9)

- `regex/TRE/lib/regcomp.c`
- `regex/TRE/lib/regexec.c`
- `regex/TRE/lib/tre-ast.c`
- `regex/TRE/lib/tre-compile.c`
- `regex/TRE/lib/tre-match-backtrack.c`
- `regex/TRE/lib/tre-match-parallel.c`
- `regex/TRE/lib/tre-mem.c`
- `regex/TRE/lib/tre-parse.c`
- `regex/TRE/lib/tre-stack.c`

### Platform and libsystem_c.dylib target (libPlatform.a and the dylib target; darwin/forceLibcToBuild.c is listed in both) (2)

- `darwin/forceLibcToBuild.c`
- `darwin/compatibility_hacks.c`

### FortifySource (libFortifySource.a) (18)

- `secure/strlcat_chk.c`
- `secure/chk_fail.c`
- `secure/memset_chk.c`
- `secure/strlcpy_chk.c`
- `secure/strncat_chk.c`
- `secure/strncpy_chk.c`
- `secure/memmove_chk.c`
- `secure/strcpy_chk.c`
- `secure/memccpy_chk.c`
- `secure/snprintf_chk.c`
- `secure/strcat_chk.c`
- `secure/vsprintf_chk.c`
- `secure/stpcpy_chk.c`
- `secure/sprintf_chk.c`
- `secure/memcpy_chk.c`
- `secure/stpncpy_chk.c`
- `secure/vsnprintf_chk.c`
- `stdio/stdio_init.c`

Per-target source: `x86_64/gen/mcount.s` (in `Platform`; `x86_64-graphyx` only,
from `flags.x86_64-graphyx.sources`).

## Not built

Files under `Libraries/Libc` with a C or assembly extension that are not in
the manifest sources or variant files:

- `tests/` (131 C files and `tests/FreeBSD/`): upstream test
  programs and their `Makefile`, not linked into the dylib. The four
  self-contained programs (`fortify_source/fortify_source.c`,
  `regex/testregex.c`, `subsystem_test_helper.c`,
  `thread_stack_pcs_helper.c`) are built compile-only for both targets by
  `Tests/userland/libsystem_c/run.sh`. The other 127 need AppleInternal's
  `darwintest.h`/`atf-c.h` or `xpc/xpc.h`, which are not in the pinned tree.
- `libdarwin/` (12): the separate libdarwin target in the same
  project, not part of `libsystem_c.dylib`.
- `collections/` (5): `collections_map.c` and `collections_set.c`
  build the separate `collections` library; `collections_common.in.c`,
  `collections_map.in.c` and `collections_set.in.c` are `#include` fragments,
  not translation units.
- `exclave/` (2): ExclaveKit sources (`libc_exclavekit.xcconfig`).
- Excluded by the Base xcconfig `EXCLUDED_SOURCE_FILE_NAMES` on both architectures: `darwin/kvm.c`, `gen/nlist.c`, `sys/OSMemoryNotification.c`.
- Legacy variant sources for `i386` only (`VARIANT_LEGACY_INCLUDE_macosx_i386`): `compat-43/setregid.c`, `compat-43/setreuid.c`, `gen/FreeBSD/timezone.c`, `sys/msgctl.c`, `sys/semctl.c`, `sys/shmctl.c`.
- In the variant targets' project source lists but in no variant include list on these architectures: `gdtoa/_ldbl_util.c`, `gen/authentication.c`, `gen/oldsyslog.c`, `locale/lconv.c`.
- `i386/gen/mcount.s`: `i386` only.
