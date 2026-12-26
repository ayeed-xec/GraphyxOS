<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: kernel contract

What the GRAPHYX kernel (pinned `Kernel/xnu`, built by `Kernel/make.sh` with
the patch series in `Manifests/xnu/patches`) does for `/usr/lib/dyld` when it
executes a Mach-O program, and what dyld in turn reads from the kernel: how
the kernel maps an `MH_DYLINKER` image, what it puts on the initial stack,
which `apple[]` strings it passes, what the comm page holds and which calls
dyld and its static dependencies make. Everything below is read from the
pinned sources; the "Missing pieces" section lists what GRAPHYX does not have
yet.

## Sources

| Id | Source |
|---|---|
| S1 | `Kernel/xnu/bsd/kern/mach_loader.c:3361` (`#define DEFAULT_DYLD_PATH "/usr/lib/dyld"`) |
| S2 | `Kernel/xnu/bsd/kern/mach_loader.c:1349, 1949` (`MH_DYLINKER` case in `parse_machfile`, calls `load_dylinker`), `3390-3550` (`load_dylinker`), `550-575, 2870-2875` (`note_all_image_info_section` records dyld's `__all_image_info` section) |
| S3 | `Kernel/xnu/bsd/kern/kern_exec.c:2523, 6451-6610` (`exec_copyout_strings`: initial stack layout), `7054-7275` (`exec_add_apple_strings`) |
| S4 | `Kernel/xnu/bsd/kern/kern_exec.c:2562-2582` (`task_set_dyld_info` with `all_image_info_addr`/`size`), `914` (`thread_setentrypoint`) |
| S5 | `Kernel/xnu/osfmk/vm/vm_shared_region.c:3629, 3690` (`commpage_text64_location`), `osfmk/i386/commpage/commpage.c`, `osfmk/arm/commpage/commpage.c` |
| S6 | `Libraries/dyld/dyld/DyldDelegates.cpp:231, 297, 1040` (`_COMM_PAGE_DEV_FIRM`, `_COMM_PAGE_DTRACE_DOF_ENABLED`, `_COMM_PAGE_DYLD_FLAGS`), `142` (`host_info`) |
| S7 | `Libraries/dyld/dyld/ExternallyViewableState.cpp:110` (`dyld_all_image_infos` in section `__DATA,__all_image_info`) |
| S8 | `Libraries/dyld/dyld/DyldProcessConfig.cpp` (`SyscallDelegate`: file, mapping, `sysctl`, process info calls), `Libraries/dyld/common/ProcessAtlas.cpp:1203, 1287, 1427-1498` (`mach_msg`, `task_info`), `Libraries/dyld/dyld/dyldStartup.s` (`__dyld_start`) |
| S9 | `Libraries/dyld/libdyld_introspection/dyld_introspection.cpp`, `Libraries/dyld/dyld/DyldAPIs.cpp` (`dyld_all_image_infos` access) |

## Kernel behavior

1. **Default path.** The kernel loads the linker named by the main image's
   `LC_LOAD_DYLINKER` command. A Release kernel requires the name to be
   exactly `/usr/lib/dyld` (S1, S2); Debug/Development builds may redirect it
   with boot args (alt dyld path or suffix map, S2). The built dyld therefore
   installs as `/usr/lib/dyld` with `LC_ID_DYLINKER` name `/usr/lib/dyld`.

2. **Mapping.** `parse_machfile` handles the app's segments and, on the
   `MH_DYLINKER` command, calls `load_dylinker`, which opens the linker by the
   name above, parses it as a Mach-O of the same architecture (cputype carries
   the arch bits of the running CPU), maps it at its own random slide
   (`dyld_aslr_page_offset`, S2) and parses that file in turn (`depth`). The
   linker's thread state and entry point replace the app's:
   `result->entry_point = myresult->entry_point`, `result->dynlinker = TRUE`
   (S2), and `thread_setentrypoint` sets the new thread's PC to it (S4).
   `dyldStartup.s` provides `__dyld_start`, the entry ld64 records for dyld.

3. **All-image-info anchor.** When the linker image has a section
   `__all_image_info` in `__DATA` (S7 places `dyld_all_image_infos` there),
   the kernel records its unslid and slid address and size
   (`note_all_image_info_section`, S2) and stores them on the task with
   `task_set_dyld_info` (S4). A task without dyld gets
   `TF_DYLD_ALL_IMAGE_FINAL` set instead (S4). The kernel also saves the
   dyld file's fsid/fileid on the image parameters so it can pass
   `dyld_file=` on the stack (S2 `vnode_getattr`, S3 `DYLD_FSID_KEY`).

4. **Initial stack.** `exec_copyout_strings` builds one block at the top of
   the user stack, growing down: strings, then `PATH AREA`, then the
   pointers `argc`, `argv[]`, `NULL`, `envp[]`, `NULL`, `apple[]`, `NULL`
   (S3, comment at `kern_exec.c:6475`). `apple[0]` is the executable path as
   saved by `exec_save_path` (`executable_path=...`), then one string per
   `exec_add_apple_strings` entry (S3).

5. **`apple[]` strings** (S3, `kern_exec.c:6985-7275`):

   | Key | Meaning |
   |---|---|
   | `executable_path=<path>` | main executable path (placed by `exec_save_path`) |
   | `pfz=0x<addr>` | comm page text address (`commpage_text64_location`, S5) |
   | `ptr_munge=0x...` | random value for libpthread/libplatform pointer obfuscation (`PTR_MUNGE_VALUES`) |
   | `main_stack=0x...,0x...,0x...,0x...` | stack base, size, allocation base, allocation size (guard page excluded) |
   | `executable_file=0x...,0x...` | executable fsid and fileid |
   | `dyld_file=0x...,0x...` | dyld fsid and fileid (S2) |
   | `executable_cdhash=<hex>` | code directory hash when the main image has one |
   | `executable_boothash=<hex>` | SHA-256 over boot-session salt, UUID and cdhash |
   | `dyld_flags=0x...` | Debug/Development kernels only (`dyld_flags` boot arg) |
   | `subsystem_root_path=<path>` | chroot/subystem root when set |
   | `ptrauth_disabled=1` | arm64e with pointer authentication disabled |
   | `th_port=0x...` | main thread's port name when a port was allocated |

6. **Comm page.** The kernel maps the comm page text and data at fixed
   addresses; `commpage_text64_location` is recorded in the shared region
   (S5) and published to userspace as `pfz=` (S5, S3). dyld reads the
   comm-page fields `_COMM_PAGE_DEV_FIRM`, `_COMM_PAGE_DTRACE_DOF_ENABLED` and
   `_COMM_PAGE_DYLD_FLAGS` (S6); libplatform and libpthread read the time,
   CPU capability and feature fields of the same page.

7. **Calls dyld makes.** dyld's `SyscallDelegate` (S8) opens, stats,
   mmaps/unmaps and closes files (`open`, `fcntl`, `mmap`, `munmap`,
   `fstat`, `getattrlist`, `getfsstat`), asks for process and host
   information (`sysctl`, `proc_info`, `host_info`), and uses
   `mach_msg`/`task_info` in `ProcessAtlas` (S8). dyld gets these through its
   statically linked libsyscall/libplatform/Libc pieces; libdyld and other
   programs reach them through `libsystem_kernel.dylib`.

## What GRAPHYX must provide

- A kernel built by `Kernel/make.sh` whose `kern_exec`/`mach_loader` are the
  pinned xnu code above (the `Manifests/xnu/patches` series has no
  dyld-specific patch; none is needed for the contract).
- A root filesystem with `/usr/lib/dyld` (from the `dyld` component,
  `install_path = "/usr/lib"`) and `/usr/lib/system/libdyld.dylib` with its
  sibling libSystem pieces.
- A userland that can make the syscalls above through the kernel's syscall
  table (the same table libsyscall is built against).

## Boot run

`Tests/boot/smoke-userland.sh` (ADR-187) starts dynamically linked programs under the
GRAPHYX kernel on x86_64 and arm64: the kernel loads `/usr/lib/dyld`, which loads
`libSystem.B.dylib` and the libraries of `/usr/lib/system` from an APFS root.

## Missing pieces

- **No prebuilt shared cache.** dyld is built in no-cache mode (the shared
  cache builder is a separate target not built here); it starts programs from
  separate files. The `dyld_shared_cache` support code is compiled in but
  unused until a cache image exists.
- **No crash reporter.** `libCrashReporterClient` stores the crash log
  message cell (`Docs/spec/crash-reporter-client.md`); the kernel has no
  reader for it yet.
- **Rosetta paths** (`CONFIG_ROSETTA` dyld fd on the stack, S2) do not apply
  to GRAPHYX and are not built.
- **No code-signing enforcement check.** The kernel may pass
  `executable_cdhash=` and `executable_boothash=`; dyld accepts their
  absence.
