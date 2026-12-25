<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d loader lane notes (X1, X2, X3, X11 static half, run-xnu)

Working notes, written while the work is done. [V] = verified by reading the cited
source or by a command quoted with its exit status in this file. [I] = inference.

## 1. Facts read from xnu before designing (all [V] by reading)

- Runtime window. `efi_init` (`osfmk/i386/AT386/model_dep.c:417-478`) maps every
  `EFI_MEMORY_RUNTIME` descriptor at `VirtualStart` with `pmap_map_bd`.
  `pmap_map_bd` (`osfmk/i386/pmap_x86_common.c:2366-2416`) panics with
  "pmap_map_bd: Invalid kernel address" when `pmap_pte()` finds no page table.
  `efi_init` runs from `machine_init` (`model_dep.c:598`), after
  `vm_page_bootstrap` released the unused bootstrap page tables
  (`osfmk/vm/vm_resident.c:2455` -> `Idle_PTs_release`, `osfmk/i386/i386_init.c:447`).
  So the only kernel VAs that still have page tables at that point are the static
  map, `KERNEL_BASE + [0, physfree)` (`Idle_PTs_init`, `i386_init.c:399-401`:
  "Fill the lowest level with everything up to physfree"), and
  `physfree = kaddr + ksize` (`i386_init.c:723-724`).
  Consequence: `VirtualStart = PhysicalStart | 0xffffff8000000000` (the rule in the
  archived S04) panics for any runtime region above `kaddr + ksize`, which is every
  OVMF runtime region. The runtime VAs must lie inside `KERNEL_BASE + [kaddr, kaddr + ksize)`.
- `boot.h:176-181` names the fields accordingly: `efiRuntimeServicesPageStart` is the
  "physical address of defragmented runtime pages", `efiSystemTable` the "physical
  address of system table in runtime area". `efi_init` reads the system table through
  `ml_static_ptovirt(args->efiSystemTable)` = `efiSystemTable | KERNEL_BASE`
  (`osfmk/i386/machine_routines.c:131-135`), so `efiSystemTable` must be the low 32
  bits of the table's *virtual* address in that window, not its firmware physical
  address. `hibernate_newruntime_map` (`model_dep.c:495-540`) confirms it:
  `system_table_offset += ptoa_32(args->efiRuntimeServicesPageStart)`.
- Usable memory below `first_avail` is "already allocated" whatever its EFI type
  (`osfmk/i386/i386_vm_init.c:588-617`), so the loader's data inside
  `[kaddr, kaddr + ksize)` is safe as EfiLoaderData; it does not need to be runtime
  services data. Runtime-typed memory is never managed (`i386_vm_init.c:573-577`), so a
  device tree in runtime-typed memory could not be returned to the VM by
  `IODTFreeLoaderInfo("DeviceTree", ...)` (`iokit/Kernel/IODeviceTreeSupport.cpp:189-193`).
- `tsc_init` (`osfmk/i386/tsc.c:139-300`) reads `/efi/platform` `InitialTSC`,
  `ARTFrequency` (Skylake-class families only) and `FSBFrequency`. After `tsc_init`
  the bus frequency is the LAPIC timer's clock ("bus is APIC frequency", `tsc.c:207`).
- `PE_get_random_seed` zeroes `random-seed` in place (`pexpert/gen/pe_gen.c:142-215`).
- `KC_hdrs_vaddr` is used as `ml_static_ptovirt(KC_hdrs_vaddr)` and must point at a
  mapped `MH_FILESET` header (`i386_init.c:743-752`, `621-674`).
- `csrActiveConfig`/`csrCapabilities` (corrected, see Corrections C7): `csr_get_active_config`
  reads `csrActiveConfig` when `flags` has `kBootArgsFlagCSRActiveConfig`
  (`bsd/kern/kern_csr.c:296-297`); the loader sets neither, so SIP is fully on.

## 2. Evidence gathered under QEMU 8.2.2 + OVMF_CODE_4M (TCG), 2026-12-17

All runs: `qemu-system-x86_64 -machine q35 -cpu max -m <mem> ... if=pflash OVMF_CODE_4M.fd`
(the arguments of `Boot/run.sh`), serial logs under `.scratch/boot/dev-*/`.

### 2.1 Memory map (X1) [V]

`LOADER mmap` dump, 512 MB, S3 offered (the QEMU default), log
`.scratch/boot/dev-2/run-elf-512/serial.log`:

    type=7  start=0x00000000 pages=0xa0       conventional
    type=7  start=0x00100000 pages=0x700      conventional  (1 MB .. 8 MB)
    type=10 start=0x00800000 pages=0x8        ACPI NVS
    type=7  start=0x00808000 pages=0x3
    type=10 start=0x0080b000 pages=0x1        ACPI NVS
    type=7  start=0x0080c000 pages=0x4
    type=10 start=0x00810000 pages=0xf0       ACPI NVS      (.. 9 MB)
    type=4  start=0x00900000 pages=0xe80      boot-services data (9 MB .. 23.5 MB)
    type=7  start=0x01780000 ...              conventional
    ... runtime regions: type 6 (0xc1 + 0x100 + 0x84 pages), type 5 (0x100 pages),
        type 11 MMIO 0xffc00000 pages=0x400 attr=0x8000000000000001 (the flash)

Same firmware, 6 GB, `-global ICH9-LPC.disable_s3=1`
(`.scratch/boot/dev-3/run-macho-s3off/serial.log`):

    type=7 start=0x00100000 pages=0x706
    type=4 start=0x00806000 pages=0x1
    type=7 start=0x00807000 pages=0x4
    type=4 start=0x0080b000 pages=0x1
    type=7 start=0x0080c000 pages=0x14
    type=4 start=0x00820000 pages=0xf60       boot-services data
    type=7 start=0x01780000 ...

Conclusions:
- With S3 offered, OVMF keeps 0x800000-0x8fffff as ACPI NVS (its PEI page tables, lock
  box, PEI stack/heap, decompressed PEI firmware volume, kept for S3 resume). XNU is
  linked for physical 0x100000 upward and a development kernel is tens of MB, so with
  kslide 0 it cannot be placed on that platform at all: only 7 MB are free.
- With S3 not offered the same ranges are boot-services data or free. Boot-services
  data (0x820000-0x177ffff here: the DXE core's early heap, in use until
  ExitBootServices) still lies exactly where the kernel goes, so
  `AllocatePages(AllocateAddress)` cannot work for any kernel above ~7 MB either. The
  kernel has to be put there after ExitBootServices.
- Runtime regions total 0x745 pages (7.3 MB), 4 MB of it the flash MMIO range.

### 2.2 Staged placement and refusal [V]

- 6 GB, S3 off, Mach-O test kernel (linked at 0xffffff8000200000):
  `LOADER placement reclaim start=0x200000 end=0x9b9000 free-pages=0x61e reclaim-pages=0x5ad`,
  then the kernel runs and validates the hand-off (`.scratch/boot/dev-6/run-macho-s3off`).
  The destination overlaps firmware boot-services data (0x806000, 0x80b000, 0x820000..).
- 512 MB, S3 on, same image:
  `LOADER ERR placement blocked start=0x200000 end=0x9c1000 at=0x800000 type=0x0000000a`
  and no kernel line (`.scratch/boot/dev-6/run-macho-s3on`).

### 2.3 SetVirtualAddressMap and runtime calls (X3) [V]

`.scratch/boot/dev-6/run-macho-s3off/serial.log`:

    LOADER rt type=6  phys=0x7f00e000 pages=0xc1  virt=0xffffff8000234000  (first region)
    ...
    LOADER svam-ok regions=5 pages=0x745 window=... window-pages=0x785 system-table=0xffffff80003f4018 ...
    CHECK runtime regions=0x5 pages=0x745 ...
    CHECK get-time status=0 year=0x7ea month=0xc day=0x11        (2026-12-17, the host date)
    CHECK get-next-variable-name status=0
    CHECK get-variable status=0 size=8 attributes=6
    CHECK get-variable-absent status=0x800000000000000e          (EFI_NOT_FOUND)
    TESTKERNEL runtime-ok

The test kernel maps each runtime descriptor at its VirtualStart, removes its own
mapping of the firmware's memory at the physical addresses, checks signature and
CRC-32 of the system table and the runtime services table as `efi_init` does, checks
that the table's function pointers are inside the window, and then calls the services.

### 2.4 Frequencies (X2) [V]

`LOADER tsc source=1 (ACPI PM timer) hz=0x89176437 (2 300 011 575) error-ppm=0xf
bus-hz=0x3b9addd0 (1 000 005 072) bus-error-ppm=0x16`. The test kernel measures both
again against the 8254 (independent of the PM timer): `CHECK tsc-hz ... ppm=0x10` at
worst over the runs so far (0, 0x10, 0xf).

## 3. Resumption audit (second agent, 2026-12-17 19:35 UTC)

The first agent stopped after its final test pass (`.scratch/boot/final-host`,
`.scratch/boot/final-qemu`, 19:11-19:28) without writing sections 3 onward. Every
changed/new file was re-read. State found:

| Item | State found | Where |
|---|---|---|
| X1 map dump | done | `dump_memory_map` (main.c): one line per run, `mmap-end` summary with runs/printed so truncation shows |
| X1 placement decision | done | `placement.{c,h}` classify free/reclaim/blocked; `stage_kernel` refuses blocked before EBS, reserves the free pages, stages below 4 GB; re-checked after EBS; `handoff.S` copies with paging off |
| X2 random-seed | done | `rng.{c,h}`: EFI_RNG_PROTOCOL xor RDSEED xor RDRAND; refusal with no source |
| X2 /chosen/memory-map | done, revised | `RAMDisk` and `TrustCache` {u64, u64}; no `DeviceTree` entry since ADR-165 (xnu misread the {u32, u32} form and freed live memory; see static-trustcache.md §2) |
| X2 /efi/platform | done | `tsc.{c,h}`: PM timer (or HPET) after EBS, error bound computed; `InitialTSC` at efi_main entry; `ARTFrequency` only when CPUID 15H has a crystal |
| X2 /efi nodes | done | firmware-vendor/-revision/-abi, runtime-services/table (patched after SVAM), configuration-table/<GUID>/{guid,table,alias} |
| X2 arena from content | done | tree built in loader-image storage first, then sized; map + 64 descriptors; runtime window + 64 pages |
| X2 boot_args fields | done | table in Docs/BootArgs.md "boot_args fields" |
| X3 SVAM | done | `runtime.{c,h}`, `efi.h` typed prototype, `runtime_handoff` |
| X3 test kernel calls services | done, in CI | `Boot/testkernel/kernel.c` (CHECK get-time/get-variable...); `expect-probe.sh ... x86_64-xnu` requires `TESTKERNEL runtime-ok`; used by smoke-macho, smoke-kernelcache, smoke-xnu-handoff; the last is in ci.yml's boot job |
| X11 static T0 | done | `Tests/boot/t0/*`, ld64 from `Tools/toolchain/ld64.sh --print-bin` or `APPLE_LD64`, clear failure when absent |
| run-xnu.sh | done | Skylake-Client default, virtio-rng-pci, disable_s3, `debug=0x4e serial=3 -v keepsyms=1` via `\boot.cfg`; run.sh unchanged for `--entry elf` (default), S3 default still on there |

Nothing was missing; this pass re-ran everything into new directories and wrote the
ADRs and STATUS text below. No source file was changed in this pass.

Correction for boot-path.md X10: on x86_64 every `/chosen/memory-map` entry is two
`UInt32` (`dtptr_t` is `UInt32` unless `__arm64__`, `iokit/Kernel/IODeviceTreeSupport.cpp:41-45`,
size checked at :339). `RAMDisk` is therefore 2 x u32 on x86_64 and 2 x u64 on arm64,
not 2 x u64 on both. [V]

Stock-kernel TSC fact [V] (`osfmk/i386/tsc.c:139-262`): outside the VMM path only
Skylake/Kabylake/Icelake/Cometlake (ART x CPUID 15H N/M) and Penryn (FSBFrequency x
IA32_PERF_STS ratio) set `busFreq`; every other family panics "tsc_init: EFI not
supported!". Under TCG Skylake-Client has no leaf 15H, so N=0 -> tscFreq=0 -> that
panic; the x86-cpu-vendor patchseries (a later lane) must take `/efi/platform`
TSCFrequency/FSBFrequency. Untested alternative for the kernel lane: the VMM path at
the top of `tsc_init` (CPUID 0x40000010 tsc/bus kHz); whether QEMU TCG exposes it
(`vmware-cpuid-freq`, `tsc-frequency=`) is Not verified.

## 4. Results of the resumption pass (all commands from the repository root)

Host (script `/tmp/claude-0/s/158806692692/scratchpad/host.sh`, env.sh sourced, each
test with its own `BOOT_BUILD_DIR=.scratch/boot/r7-host/<test>`):

    Tests/boot/handoff-units.sh   exit 0  handoff-units: all cases passed
    Tests/boot/acpi-mcfg.sh       exit 0  acpi-mcfg: all cases passed
    Tests/boot/boot_args_layout.sh exit 0 boot_args layout matches pexpert/i386/boot.h and pexpert/arm64/boot.h
    Tests/boot/cmdline.sh         exit 0  cmdline tests: 26 passed, 0 failed
    Tests/boot/elf-parse.sh       exit 0  elf parse tests (e_machine 243): 23 passed, 0 failed
    Tests/boot/macho-parse.sh     exit 0  macho parse tests: 38 passed, 0 failed
    Tests/boot/exit-boot.sh       exit 0  exit boot services tests: 6 passed, 0 failed
    Tests/boot/video.sh           exit 0  video tests: 28 passed, 0 failed
    BUILD_DIR=.scratch/boot/r7-host/t0 Tests/boot/t0/run.sh  exit 0  t0: 28 checks passed, 0 failed
    APPLE_LD64=/nonexistent/ld64 BUILD_DIR=.scratch/boot/r7-t0-nold Tests/boot/t0/run.sh  exit 1
        t0: linker not built: no ld64 at /nonexistent/ld64 / t0: 0 checks passed, 1 failed

QEMU (script `/tmp/claude-0/s/158806692692/scratchpad/qemu.sh`, sequential,
`BOOT_BUILD_DIR=.scratch/boot/r7-qemu/<smoke>`, summary in `.scratch/boot/r7-qemu/summary`):
see section 6 of the final report (quoted there once all ran).

smoke-xnu-handoff evidence (`.scratch/boot/r7-qemu/smoke-xnu-handoff/`):
- refused: `LOADER ERR placement blocked start=0x200000 end=0x9c1000 at=0x800000 type=0xa`, 128 map lines, no TESTKERNEL line.
- staged (`--cpu max`, AMD signature, seed sources=6): `placement reclaim ... free-pages=0x61e reclaim-pages=0x5a5`,
  `svam-ok regions=5 pages=0x745 window=0xffffff800023c000 window-pages=0x785 system-table=0xffffff80003fc018`,
  `CHECK get-time status=0 year=0x7ea month=0xc day=0x11`, `get-variable-absent status=0x800000000000000e`,
  `tsc-hz ... ppm=3`, `bus-hz ... ppm=1`, `TESTKERNEL runtime-ok`.
- run-xnu.sh Skylake-Client: `signature=0x506e3`, `random-seed sources=0x7`, runtime-ok, tsc ppm=5.
- run-xnu.sh Penryn: `signature=0x10673`, `random-seed sources=0x1` (EFI_RNG_PROTOCOL only), runtime-ok.
- three distinct seeds across the three boots (checked by the script).
- loader's own bound: `error-ppm=0xf` (TSC), `bus-error-ppm=0x16` (APIC bus).

Gates on a copy (tracked + untracked, without Kernel/xnu contents; 25269 files) made
its own git repo at `.scratch/boot/gates/g1` (list `.scratch/boot/gates/g1.list`):

    bash Tools/ci/check-host-tools.sh exit 0  host tool gate OK: 338 files scanned, no GPL program is invoked by the build
    bash Tools/ci/check-spdx.sh       exit 0  SPDX gate: OK
    bash Tools/ci/check-layout.sh     exit 0  layout gate: OK
    bash Tools/ci/check-format.sh     exit 0  format gate: OK   (/usr/bin/clang-format, env.sh not sourced)
    shellcheck Boot/*.sh Tests/boot/*.sh Tests/boot/t0/run.sh (0.9.0) exit 0, no output; bash -n on the same: clean

-Werror: Boot/build.sh now builds loader, test kernels and kexts with -Wall -Wextra
-Werror (every smoke above built through it); handoff-units adds -Wshadow -Wconversion.

## 5. ADR drafts (no numbers)

### ADR: x86_64 kernel placement is a staged copy after ExitBootServices, refused when blocked

- Decision: an x86_64 XNU is placed at its linked physical address with kslide 0. The
  loader prints the firmware memory map, classifies every page of
  [kaddr, kaddr+ksize) plus XNU's bootstrap page-table pages as free (conventional),
  reclaimable (boot-services/loader code or data) or blocked (anything else, or a hole).
  Blocked is refused, before and again after ExitBootServices, with the page and its
  type on serial. Otherwise the free pages are allocated so the firmware cannot reuse
  them, the image and arena are built in a stage below 4 GB, and the 32-bit hand-off
  copies the stage into place with paging off, after ExitBootServices.
- Alternatives rejected: (a) `AllocatePages(AllocateAddress)` for the kernel range:
  fails under OVMF for any kernel above ~7 MB because the DXE core's boot-services pool
  sits at 8-23.5 MB (measured, section 2.1). (b) Sliding the kernel: XNU supports
  kslide only for an image the booter rebases from its relocations; no rebaser exists
  and a slid kernel changes every address the later lanes debug against. (c) Copying
  over whatever is there: ACPI NVS at 0x800000 (S3 offered) is the firmware's for good,
  overwriting it corrupts S3 resume and possibly runtime state. (d) Asking OVMF for a
  build without S3: we use distro OVMF; the platform switch `ICH9-LPC.disable_s3=1`
  does the same and is documented.
- Reason: evidence from OVMF's map under QEMU (sections 2.1-2.2) and XNU's own
  requirement that the kernel and everything it reads early live in
  [kaddr, kaddr+ksize) (`i386_init.c` physfree, `i386_vm_init.c`).

### ADR: EFI runtime virtual addresses come from a window inside ksize

- Decision: the loader reserves one page of the arena per runtime page (+64 slack),
  gives each EFI_MEMORY_RUNTIME descriptor the next pages of that window as
  VirtualStart (= KERNEL_BASE + window physical), zero elsewhere, calls
  SetVirtualAddressMap(MapSize, DescriptorSize, DescriptorVersion, Map) once after
  ExitBootServices with the accepted map, and sets efiRuntimeServicesPageStart/Count/
  VirtualPageStart to the window and efiSystemTable to the low 32 bits of the table's new
  virtual address.
- Alternatives rejected: VirtualStart = PhysicalStart | KERNEL_BASE (archived S04): panics
  in pmap_map_bd for every OVMF region, which all lie above kaddr+ksize; leaving the
  firmware in physical mode: XNU calls the runtime services through VirtualStart and
  efi_init maps only those; typing the regions' copies into the window: the firmware's
  regions cannot move.
- Reason: efi_init runs after the bootstrap page tables are released; only the static
  map of [0, kaddr+ksize) still has page tables (section 1).

### ADR: TSC and APIC bus frequencies are measured by the loader

- Decision: after ExitBootServices the loader measures the TSC and the local APIC timer
  clock against the ACPI PM timer (HPET if the FADT names none) over 1/20 s, states the
  measurement bound on serial (TCG: 15 ppm TSC, 22 ppm bus), and writes
  /efi/platform TSCFrequency, FSBFrequency and boot_args.FSBFrequency; CPUID 15H/16H are
  used only when they report a crystal. The test kernel re-measures against the 8254.
- Alternatives rejected: constants (wrong on every host), CPUID 15H only (absent under
  TCG), PIT inside the loader (the PM timer is the firmware-described reference and the
  PIT is kept as the independent cross-check).
- Reason: XNU's tsc_init needs both and the TCG CPU models give neither.

### ADR: the random seed is mixed from every source and never invented

- Decision: /chosen/random-seed is 64 bytes, XOR of EFI_RNG_PROTOCOL, RDSEED and RDRAND
  output (each source all-or-nothing); with none the loader refuses to boot. The XNU
  platform adds virtio-rng-pci so OVMF offers the protocol.
- Alternatives rejected: a constant or TSC-derived seed (predictable; XNU's early
  entropy would be fake); one source only (a broken RDRAND would be trusted alone).
- Reason: PE_get_random_seed panics without the property; the seed feeds early_random.

### ADR: T0 is linked with Apple ld64

- (Already ADR-34's direction; draft only if not recorded.) Decision: T0 is linked
  with the stage-1 Apple ld64 (`Tools/toolchain/ld64.sh --print-bin` or `APPLE_LD64`),
  `-static -nostdlib -e _start -Wl,-Z`; the harness judges MH_EXECUTE, no MH_DYLDLINK,
  LC_UNIXTHREAD at _start, no LC_MAIN/LC_LOAD_DYLINKER/dyld commands, 4 GB __PAGEZERO,
  a raw open(2) of /dev/console; it fails when ld64 is not built.
- Alternatives rejected: ld64.lld (ignores -static, always emits LC_MAIN and
  LC_LOAD_DYLINKER); a post-link rewriting tool (a second linker in disguise).

## 6. Proposed STATUS text (for whoever edits Docs/STATUS.md)

- BUG-05: "Closed. x86_64 hands over a complete device tree: /chosen boot-args and
  random-seed (EFI_RNG_PROTOCOL xor RDSEED xor RDRAND, refusal without a source),
  /chosen/memory-map DeviceTree {u32, u32}, /efi firmware-vendor/-revision/-abi,
  /efi/runtime-services table, /efi/configuration-table/<GUID>, /efi/platform
  FSBFrequency/TSCFrequency (measured, bound on serial)/InitialTSC; every boot_args field
  is set or zero for the reason in Docs/BootArgs.md. Proven by Tests/boot/handoff-units.sh
  and the x86_64-xnu probe of smoke-macho, smoke-kernelcache and smoke-xnu-handoff
  (CI boot job). arm64's tree (random-seed, memory-map) stays with BUG-06."
- BUG-25: "Closed. SetVirtualAddressMap is called once after ExitBootServices with
  VirtualStart inside a runtime window in ksize; efiRuntimeServices* and efiSystemTable
  describe it; the Mach-O test kernel calls GetTime/GetNextVariableName/GetVariable
  through it (Tests/boot/smoke-xnu-handoff.sh). The arena is now EfiLoaderData on x86_64
  too, and an XNU-entered kernel is staged and copied in after ExitBootServices,
  refused when the firmware keeps part of its range (ADR draft: staged placement)."
- GAP-07: "T0 is a genuinely static Mach-O for both targets, linked with the stage-1
  ld64 (`t0: 28 checks passed, 0 failed`); executing it is blocked on the kernel link
  (GAP-12..16)." (GAP-07 itself stays open until T0 runs under XNU.)
- W1 table row "loader boots XNU to its banner": remove BUG-05 and BUG-25 from the open
  list; still open BUG-02 (arm64), BUG-03, BUG-06, GAP-39 and the kernel link.
- New open item (kernel lane): stock tsc_init panics under TCG with Skylake-Client (no
  CPUID 15H); needs the x86-cpu-vendor patchseries to read /efi/platform TSCFrequency, or
  the VMM-leaf route (not verified). Boot/run-xnu.sh defaults to Skylake-Client for that
  reason; --cpu Penryn boots stock tsc_init with a time base at the wrong rate.

## 7. Room left for later lanes

- RAM disk, Driver-<addr>, kernel-collection parts: add a part to `arena_layout`
  between memory_map and runtime (static map covers it, still inside ksize), fill it in
  the stage before EBS, add `/chosen/memory-map/<name>` {u32 addr, u32 len} via
  `dt_prop` + `dt_set` (same as DeviceTree). The arena and the placement check grow
  automatically.
- Kernel collection with XNU inside: set `KC_hdrs_vaddr` to the collection header's
  linked address (currently 0 with the reason in BootArgs.md).
- Kernel patches (x86-cpu-vendor, mockfs) and kexts: no loader change needed beyond the above.

QEMU results (`.scratch/boot/r7-qemu/summary`, each `BOOT_BUILD_DIR=.scratch/boot/r7-qemu/<name> bash Tests/boot/<name>.sh`):

    smoke.sh               exit 0  ==== smoke: end ==== (boot probe: hand-off validated)
    smoke-macho.sh         exit 0  smoke-macho: high-half LC_UNIXTHREAD kernel booted (LOADER image=0x140000000 handoff32=0x7e1e0000)
    smoke-kernelcache.sh   exit 0  smoke-kernelcache: collection booted (LOADER image=0x140000000 handoff32=0x7e188000)
    smoke-xnu-handoff.sh   exit 0  smoke-xnu-handoff: placement, runtime services and platform validated
    smoke-arm64.sh         exit 0  smoke-arm64: boot_args.Video is the firmware's GOP mode
    smoke-macho-arm64.sh   exit 0  smoke-macho-arm64: arm64 Mach-O LC_UNIXTHREAD kernel booted (pc 0xfffffe0040200b70)
    smoke-riscv64.sh       exit 1  smoke: qemu-system-riscv64 not installed (host lacks it; Not verified here)

## Corrections (after independent review, 2026-12-17)

- C1 gates/boot-t0: `Tools/ci/gates.sh` now drops `boot-t0` by name from the
  `forge test` list (grep -vx after testspec_names), with the reason in a comment:
  neither CI job builds or restores the stage-1 ld64 cache entry, and the test
  fails by design without it. Remove the filter once a step before `forge test`
  builds ld64 (link-tools lane). `test.toml` says so too. The boot job is
  unaffected (it never ran boot-t0). Need for CI: `bash Tools/toolchain/ld64.sh -j 2`
  (or a cache restore of build/toolchain/ld64-*).
- C2 arm64 static exec: `parse_machfile` (`bsd/kern/mach_loader.c:1330-1346`) allows
  a non-DYLDLINK MH_EXECUTE for CPU_TYPE_X86_64 always, other cputypes only in
  DEVELOPMENT/DEBUG; `Kernel/make.sh` builds RELEASE. The arm64 T0 therefore
  needs a DEVELOPMENT config or a kernel-lane patchseries. Stated in run.sh header,
  printed by the harness's arm64 section (informational line, not a check),
  and in test.toml. X11 for arm64: artifact form done; exec acceptance blocked.
- C3 tsc_init: corrected in Docs/BootArgs.md "Frequencies" and Boot/run-xnu.sh
  header. Per family: VMM leaf 0x40000010 first (TCG: not verified); Skylake group
  divides by leaf-15H N/M (0 under TCG); default case (Nehalem..Broadwell) reads
  FSBFrequency with BASE_NHM fallback (never the EFI panic) but takes
  tscGranularity from MSR_PLATFORM_INFO 15:8, which TCG reads as 0 (reviewer's
  probe: platform_info=0, perf_sts=0x00000400000003e8) -> divide by zero at
  tsc.c:~287; Penryn: ratio 4 from IA32_PERF_STS -> wrong-rate time base. The
  earlier statement "every other family panics 'EFI not supported'" was wrong.
- C4 CommandLine row: now lists LoadOptions, then \boot.cfg, then the built-in
  "bootline w1-harness debug=0x14e" (set_command_line, main.c).
- C5 Revision row: 1 = kBootArgsRevision1 "added KC_hdrs_addr"; i386_init.c:743
  reads KC_hdrs_vaddr only when Version>=2 && Revision>=1.
- C6 /efi/platform system-id: recorded as deliberately absent in BootArgs.md's
  device-tree table (honest source is SMBIOS type 1 UUID, not parsed yet; a
  constant/random value would be a false identity; only reader is gethostuuid(2)
  via IOBSDGetPlatformUUID). OPEN: publish SMBIOS type 1 UUID (skip all-0/all-1).
- C7 csr: kernel.c comment and section 1 note fixed (kern_csr.c:296-297 reads
  csrActiveConfig under kBootArgsFlagCSRActiveConfig).

STATUS draft amendments: GAP-07 note must say "x86_64 T0 is exec-acceptable to a
RELEASE kernel; arm64 T0 needs DEVELOPMENT/DEBUG or a kernel-lane patchseries". The
new kernel-lane item reads: "stock tsc_init cannot run under TCG for any family
cpuid.c accepts except Penryn (wrong rate): Skylake group lacks leaf 15H, the
Nehalem..Broadwell path divides by MSR_PLATFORM_INFO's ratio (0 under TCG); needs
x86-cpu-vendor to use /efi/platform TSCFrequency/FSBFrequency." New loader open
item: /efi/platform system-id from SMBIOS type 1. New CI item: gates build ld64,
then drop the boot-t0 filter.
