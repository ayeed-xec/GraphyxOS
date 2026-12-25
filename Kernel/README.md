<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Kernel

The kernel layer (Docs/DESIGN.md 3.2): Apple's XNU, our corecrypto for it, and
our kexts.

| Path | What it is |
| --- | --- |
| `xnu/` | Apple's XNU at the tag pinned in `VENDORS` (`xnu-12377.121.6`), never edited (ADR-10). `VENDORS` also lists the files pruned from it: the Bison output of the two libkern grammars and Apple's corecrypto files. |
| `libcc_kext/` | Our corecrypto for the kernel (BSD-2-Clause), written against the contract XNU includes (ADR-63). `include/corecrypto/` takes the place of the pruned headers. `forge` builds it as a static library from `Manifests/libcc_kext/manifest.toml`. |
| `Extensions/` | Our IOKit drivers, as kexts. Nothing is there yet (`Extensions/README.md`). |
| `make.sh` | The xnu build runner (ADR-60, ADR-69). |

The component's metadata is in `Manifests/xnu/` (ADR-71): `manifest.toml`,
`PROVENANCE`, and `patches/`, the patchseries series in the order `patches/series` gives.
The patches are applied to a build copy, never to `Kernel/xnu`.

## How the kernel is built

XNU is built by its own Makefiles, the way Apple builds it, not by a plan of ours
(ADR-60; the hand-made plan and forge's build hooks are retired, ADR-62 and ADR-72).
`forge` knows xnu as a declared, unbuilt component: its manifest lists no sources.

```
FORGE=<forge> Kernel/make.sh <x86_64|arm64> <run-dir> [make arguments...]
```

The runner:

- builds `iig` into `<run-dir>/bin` (`Tools/iig/build.sh`);
- makes sure the link tools are there: Apple's `ld64` with cctools' archiver and
  strip (`Tools/toolchain/ld64.sh`), the kernel's compiler builtins
  (`Tools/toolchain/compiler-rt-kext.sh`) and the libdispatch source of
  `libfirehose_kernel` (`Manifests/libfirehose_kernel/fetch.sh`), each a cache entry;
  builds our Mach-O setup programs into `<run-dir>/<arch>-graphyx/xnu-setup/bin`
  (`Tools/xnu-setup/build.sh`: `setsegname`, `kextsymboltool`, `installfile`,
  `newvers`, `plutil`) and seeds the first three where xnu's `SETUP` expects them;
- builds `libcc_kext` into the run (`forge build -t <arch>-graphyx libcc_kext`);
- refuses to go on if a link tool resolves outside the stage-1 LLVM, `build/toolchain`
  or the run, if one is GNU binutils, or if `clang++` would run anything but that
  `ld64` as the linker (the kernel's `LD` passes it with `--ld-path`);
- runs `forge build xnu -t <arch>-graphyx --ninja-only` with `BUILD_DIR=<run-dir>`,
  which copies `Kernel/xnu` to `<run-dir>/<arch>-graphyx/xnu/src` and applies the
  patch series there, and runs `forge sdk -t <arch>-graphyx`;
- installs libdispatch's `os/firehose_buffer_private.h` into a kernel SDK root of the
  run, `<run-dir>/<arch>-graphyx/kernel-sdk`;
- runs GNU make in that copy with `KERNEL_CONFIGS=RELEASE` and `BUILD_LTO=0`, objects
  under `<run-dir>/<arch>-graphyx/xnu/obj` and the log in
  `<run-dir>/<arch>-graphyx/make.log`, in two passes: `exporthdrs`, then
  `libfirehose_kernel.a` is compiled against the exported headers
  (`Manifests/libfirehose_kernel/build.sh archive`), then the goal (default `all`).
  arm64 is configured for `VMAPPLE`. The kernel links with `libcc_kext.a` and
  `libclang_rt.cc_kext.a` by path and `-lfirehose_kernel` from the kernel SDK root;
- writes `<run-dir>/<arch>-graphyx/link-facts.txt`: the kernel image, if one was
  linked, with its file type, `LC_UNIXTHREAD`, UUID, size, segment addresses and the
  count of undefined symbols (listed in `undefined.txt` beside it).

The last line the runner prints is the result:

```
xnu make <arch>: <n> units compiled, <n> failed, make exit <status>, log <path>
```

## State

Incomplete. The gates run the runner for both arches and require the number of
units compiled to be at least the floor in `Tools/ci/xnu-compile-floor.txt`
(ADR-69); the floor only rises. Every unit compiles on both arches, and the link
runs under Apple `ld64`, but no kernel image exists yet and none has booted
(GAP-15 in `Docs/STATUS.md`):

- x86_64 stops at the kernel link on undefined symbols: the kernel-side
  DriverKit methods our `iig` does not generate yet, two profile-runtime functions
  the compiler builtins archive does not carry, and the kernel PRNG `libcc_kext`
  does not provide yet (`cckeckext_kprng_funcs`).
- arm64 stops at the kernel link on Apple's closed board archive
  (`/System/Library/KernelSupport/libVMAPPLE.os.RELEASE.a`, `MakeInc.def`), which is
  never used; our board library is a separate design (ADR-11).
