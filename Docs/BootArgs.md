<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Boot arguments and the loader hand-off

The first part is the contract between `Boot/loader` and the kernel. The second lists
every boot argument the vendored kernel (xnu-12377.121.6) reads, with the file that
reads it: that file is the reference for what the argument does.

The command line comes from the firmware's load options or from the `boot-args` line of
the configuration file on the boot volume (see "boot_args fields").

## What the loader hands an x86_64 kernel

`Boot/loader` enters an x86_64 Mach-O kernel the way XNU's `osfmk/x86_64/start.s`
expects: 32-bit protected mode, paging off, `eax` holding the physical address of a
`boot_args` structure (`pexpert/pexpert/i386/boot.h`, version 2 revision 1). This
section is the contract for every field, the device tree and the memory around the
kernel. `Tests/boot/smoke-xnu-handoff.sh` boots the Mach-O test kernel
(`Boot/testkernel/kernel.c`), which checks each statement below that a kernel can
observe and refuses the hand-off otherwise; `Tests/boot/handoff-units.sh` covers the
arithmetic on the host.

An ELF test kernel (`Boot/run.sh --entry elf`, the default) gets the same device tree,
frequencies and random seed, but is loaded where the firmware allocates its pages and
gets no `SetVirtualAddressMap`: that path exists for the loader's own smokes.

### Placement

XNU for x86_64 is linked to run at `0xffffff8000200000` with `__HIB` at
`0xffffff8000100000`, and its physical address is the virtual one minus
`0xffffff8000000000`. The kernel runs at those addresses plus a slide, physical and
virtual together, and the loader chooses the slide (see "The slide" below). With
policy bit 3 (fixed address) in the boot manifest the slide is zero and every segment
lies at exactly the address it was linked for.

1. The range the kernel needs is `[kaddr, kaddr + ksize)` plus the pages XNU takes
   straight above it for its first page tables before it reads the memory map
   (`Idle_PTs_init` and `physmap_init` in `osfmk/i386/i386_init.c`): 1024 pages and
   2 more per GiB of physical memory.
2. The loader prints the firmware's memory map on serial, one line for each run of
   adjacent descriptors of one type, at most 192 lines:
   `LOADER mmap type=<hex> start=<hex> pages=<hex> attr=<hex>`, closed by
   `LOADER mmap-end descriptors=<n> runs=<n> printed=<n> descriptor-size=<n>`.
3. Each page of the range is classified from that map. Conventional memory is free.
   Boot-services code and data and loader code and data are reclaimable: the firmware
   gives them up at `ExitBootServices`. Anything else (reserved, ACPI NVS and reclaim,
   runtime code and data, MMIO, unusable, persistent, or a hole) blocks the placement.
4. A blocked placement is refused, before and again after `ExitBootServices`, with
   `LOADER ERR placement blocked start=<range> end=<range> at=<page> type=<type>`.
   That is the case for a fixed address only: a slide is chosen among the places that
   are not blocked. The loader never overwrites a page the firmware keeps.
5. Otherwise the loader builds the kernel and its arena in a staging area elsewhere
   below 4 GiB, allocates the free pages of the destination so the firmware cannot
   hand them out, calls `ExitBootServices`, and only then copies the staging area to
   the destination from the 32-bit hand-off code, with paging off. The serial line is
   `LOADER placement reclaim|free start= end= free-pages= reclaim-pages=`.

Under QEMU `q35` with OVMF the range always holds boot-services data (OVMF's own
pool at 9 MiB and above), so the staged copy is the normal case. While the machine
offers ACPI S3, OVMF also keeps `0x800000`-`0x8fffff` as ACPI NVS for good, and a
kernel whose range reaches 8 MiB is refused; the XNU platform therefore runs with
`-global ICH9-LPC.disable_s3=1` (`Boot/run-xnu.sh`, `Boot/run.sh --s3 off`).

### The slide

`Boot/loader/slide.c`, `Docs/design/BOOT-TRUST.md` section 10, ADR-820.

1. A slide is 1 to 255 steps of 2 MiB. A step is a choice when the range of point 1
   above, moved by it, is free or reclaimable and ends inside XNU's early map: XNU's
   first page tables describe everything below the first page it takes for itself, and
   there are 500 of them, for the first 1000 MiB (`Idle_PTs_init`, `NKPT`). The same
   bound holds at the fixed address (`LOADER ERR early-map`). The loader draws 64 random bits from the sources of the random
   seed, in a draw of their own, and takes one of the choices, each as likely as any
   other. No random source, or no choice: no boot (`LOADER ERR slide no-place`).
2. The loader then moves every address it keeps for the image, lays the arena out
   again above the moved image, and, once the image is in the staging area, adds the
   slide to every address the kernel proper holds. The kernel's own relocation records
   say where those are (`LC_DYSYMTAB`, local records, counted from the first writable
   segment): 8 bytes for an address the kernel runs at, 4 bytes for a physical one in
   the code that runs before paging is on. Before anything is moved every record is
   checked: a plain local address, in bytes the file provides, holding an address of
   the image itself.
3. `kslide` is the slide and `kaddr` the moved base; XNU compares the two
   (`i386_vm_init.c`). XNU moves the kexts' addresses itself, from the collection's
   chained fixups (`i386_slide_and_rebase_image`).
4. A kernel that cannot be moved (no records, not position independent, or kexts
   without chains) is started only with policy bit 3; otherwise
   `LOADER ERR slide fixed-kernel`. The loader's own test kernels are of that kind.
5. Serial: `LOADER slide choices=<n>` or `LOADER slide fixed`. Without developer mode
   the lines that would tell where the kernel lies (`LOADER arena`, `LOADER placement`,
   the addresses of `LOADER ebs-ok` and of the trust cache range) are not printed.

A slide is also the way to boot on a machine whose firmware keeps memory in the
kernel's linked range: only the fixed address is refused there.

What counts against the 1000 MiB is everything the loader hands over in one piece
from the kernel's first byte: the kernel collection, the arena above it (device tree,
memory map, runtime area, RAM disk, trust cache) and the pages XNU takes above that
for its first page tables. The RAM disk counts. Today that ends near 30 MiB (a
collection of 22 MiB, a RAM disk of one page). A boot that does not fit is refused by
name, with the sizes: `LOADER ERR early-map: ... end at mib=<n>, and xnu maps the
first mib=0x3e8 ...`. The bound is XNU's, not the loader's: it holds for a root on a
RAM disk, not for a root on a disk.

**arm64** (ADR-821). The kernel is loaded at one physical address and runs at the
virtual address `virtBase` gives it. The loader draws 1 to 255 steps of 32 MiB, adds
them to the address the collection was linked for, and XNU moves every address of the
collection itself, from the collection's chained fixups
(`arm_slide_rebase_and_sign_image`). Nothing the loader places moves, and the loader
prints no virtual address. Policy bit 3 gives the linked address; a collection without
chains starts only with it.

### The arena

Everything the loader builds for the kernel is in one arena, page-aligned, straight
after the kernel's last segment and inside `ksize`, so XNU's static map covers it and
its first free page (`kaddr + ksize`) is the one after it:

| Order | Content | Size |
|---|---|---|
| 1 | `boot_args` | 1 page |
| 2 | device tree | from the tree's content |
| 3 | EFI memory map | the firmware's map plus room for 64 more descriptors |
| 4 | EFI runtime window | one page for each page of an `EFI_MEMORY_RUNTIME` region, plus 64 |

Later stages put a RAM disk, driver images and kernel-collection parts between the
memory map and the runtime window and name each in `/chosen/memory-map`
(`RAMDisk`, `Driver-<address>`, and so on); `arena_layout` in
`Boot/loader/placement.c` is the one place that orders the arena.

### boot_args fields

| Field | Value | Why |
|---|---|---|
| `Revision`, `Version` | 1, 2 | Revision 1 is `kBootArgsRevision1` ("added KC_hdrs_addr", `pexpert/pexpert/i386/boot.h`): `i386_init.c` reads `KC_hdrs_vaddr` only when `Revision` is at least 1, so a later kernel-collection boot is honoured. Version 2 (`kBootArgsVersion`) is the layout XNU 12377 reads |
| `efiMode` | 64 | `kBootArgsEfiMode64`: 64-bit firmware, so XNU uses the 64-bit runtime tables |
| `debugMode`, `flags` | `debugMode` 0; `flags` is `kBootArgsFlagCSRActiveConfig` | no boot debugger; no reboot-on-panic request, no HiDPI or black-background display hint, no login, install or recovery boot. The CSR bit is always set, so the kernel reads `csrActiveConfig` and not a default |
| `CommandLine` | the command line of the signed boot manifest; when the manifest's policy has the operator arguments bit, the firmware's LoadOptions for the loader image, or else the `boot-args` line of `\boot.cfg`, is added after it | `set_command_line` in `Boot/loader/main.c`. Without the bit both are ignored and the loader says so. The joined line must pass the same policy check as the signed one, and a line that does not fit is refused, not cut |
| `MemoryMap`, `MemoryMapSize`, `MemoryMapDescriptorSize`, `MemoryMapDescriptorVersion` | the map `ExitBootServices` accepted, in the arena | the loader never calls `GetMemoryMap` after `ExitBootServices`; runtime descriptors carry the `VirtualStart` given to `SetVirtualAddressMap` |
| `VideoV1`, `Video` | the firmware's GOP mode, both layouts | XNU reads `Video` and falls back to `VideoV1` (`pexpert/i386/pe_init.c`); both are zero when there is no GOP or the framebuffer is above 4 GiB |
| `deviceTreeP`, `deviceTreeLength` | physical address and byte length of the flattened tree | length is the tree's, not the pages reserved |
| `kaddr` | physical address of the lowest segment | |
| `ksize` | from `kaddr` to the end of the arena | XNU's `physfree` starts at `kaddr + ksize` |
| `efiRuntimeServicesPageStart`, `PageCount` | the runtime window: first physical page and page count | see "EFI runtime services" |
| `efiRuntimeServicesVirtualPageStart` | the window's first virtual page (`0xffffff8000000000 + physical`, in pages) | |
| `efiSystemTable` | low 32 bits of the system table's virtual address after `SetVirtualAddressMap` | `efi_init` reads the table at `ml_static_ptovirt(efiSystemTable)` |
| `kslide` | the slide, 0 with policy bit 3 | see "The slide" |
| `performanceDataStart`, `performanceDataSize` | 0 | the loader records no boot performance data |
| `keyStoreDataStart`, `keyStoreDataSize` | 0 | no FileVault key store exists before the kernel |
| `bootMemStart`, `bootMemSize` | the arena | the memory the booter allocated beyond the kernel image |
| `PhysicalMemorySize` | sum of the map's RAM descriptors, including ACPI and firmware-reserved RAM types | installed memory, not the top address |
| `FSBFrequency` | the local APIC timer's input clock in Hz, as measured | see "Frequencies" |
| `pciConfigSpaceBaseAddress`, `StartBusNumber`, `EndBusNumber` | the ECAM window of the ACPI MCFG table | zero when the firmware has no MCFG |
| `csrActiveConfig`, `csrCapabilities` | `csrActiveConfig` from the manifest's policy: 0, plus `CSR_ALLOW_UNAUTHENTICATED_ROOT` with the unsealed root bit, plus bits 32-63 of the policy word with the integrity mask bit; `csrCapabilities` 0 | `bsd/kern/kern_csr.c` reads `csrActiveConfig` because `flags` has `kBootArgsFlagCSRActiveConfig`. The policy word is signed, so a relaxed configuration is read from an authenticated place only; a manifest under the production key may set no policy bit |
| `boot_SMC_plimit` | 0 | no SMC |
| `bootProgressMeterStart`, `bootProgressMeterEnd` | 0 | the loader draws no progress meter |
| `apfsDataStart`, `apfsDataSize` | 0 | no APFS volume keys are handed over |
| `KC_hdrs_vaddr` | 0 | a plain kernel has no collection header. A file-set collection is entered at its kernel's `LC_UNIXTHREAD` and this field must then hold the collection header's linked address; the collection stage sets it when XNU itself is linked into one |
| `arv*`, `bsARV*` | 0 | no authenticated root volume |

### What the loader proves

`Docs/design/BOOT-TRUST.md` is the design. The loader reads `\system\boot.manifest`,
checks its Ed25519 signature against a key compiled into the loader, and then uses the
kernel collection, the trust cache and the RAM disk only after the size and SHA-384
digest of each match the manifest. A file the manifest does not name is never opened.
A refusal is one line, `LOADER ERR trust <what> <why>`, and the loader returns
`EFI_SECURITY_VIOLATION`.

The manifest's policy word, not the command line, decides what is relaxed:

| Policy bit | x86_64 | arm64 |
|---|---|---|
| kernel debug (bit 2) | `debug=` is allowed on the command line | the same, and `/chosen/debug-enabled` is 1 |
| unsealed root (bit 4) | `CSR_ALLOW_UNAUTHENTICATED_ROOT` in `csrActiveConfig` | `/chosen/asmb` `lp-sip1` |
| integrity mask (bit 5) | bits 32-63 of the word go into `csrActiveConfig` | the same bits are `/chosen/asmb` `lp-sip0` |

`authenticated-root=0` on the command line sets nothing. No built-in command line
exists: an image with no manifest does not boot.

The epoch of the manifest must not be below the loader's own floor
(`Boot/include/boot_epoch.h`) nor below the epoch stored on the machine, a firmware
variable that only boot services can reach. Only a chain under the production key
writes that variable, after every file is proved and before `ExitBootServices`.

The loader tells the kernel what it proved:

| Node | Property | Value |
|---|---|---|
| `/chosen` | `boot-manifest-hash` | SHA-384 of the manifest, 48 bytes (xnu's `IOGetBootManifestHash`) |
| `/chosen/boot-policy` | `epoch`, `policy` | the manifest's, 8 bytes each |
| | `key-id` | 4 bytes: 1 the production key, 2 the key of one build |
| | `build-id` | the manifest's 16 bytes |
| | `developer` | 4 bytes: 1 when the policy has the developer bit |
| | `test-keys` | 4 bytes: 1 when the key is a test key. No production key exists, so it is 1 today |
| | `secure-boot` | 4 bytes: 1 when the firmware reports Secure Boot on |

Not done yet: a loader image the firmware itself verifies (stage 6 of the design),
and address randomisation (stage 5).

### Device tree

The tree is Apple's flattened format (`pexpert/pexpert/device_tree.h`), built by
`Boot/loader/dtree.c` and sized from its content.

| Node | Property | Value |
|---|---|---|
| `/` | `compatible` | `graphyx,vm`; no `model` is set |
| `/chosen` | `boot-args` | the command line |
| `/chosen` | `random-seed` | 64 bytes; see "Random seed" |
| `/chosen/memory-map` | `DeviceTree` | `{ uint32 physical address, uint32 length }` of the tree, the form `IODTGetLoaderInfo` (`iokit/Kernel/IODeviceTreeSupport.cpp`) reads for every entry of this node |
| `/efi` | `firmware-vendor` | the firmware's vendor string, UTF-16 |
| `/efi` | `firmware-revision` | `uint32` from the system table |
| `/efi` | `firmware-abi` | `EFI64` |
| `/efi/runtime-services` | `table` | `uint64` virtual address of the runtime-services table after `SetVirtualAddressMap` |
| `/efi/configuration-table/<GUID>` | `guid`, `table`, `alias` | one node for each firmware configuration table: the 16-byte GUID, the table's `uint64` physical address, and `alias` (`ACPI_20`, `ACPI`, `SMBIOS`, `SMBIOS3`) for the ones XNU's platform code looks up by name |
| `/efi/platform` | `FSBFrequency`, `TSCFrequency` | `uint64` Hz; see "Frequencies" |
| `/efi/platform` | `InitialTSC` | `uint64` TSC value when the loader started |
| `/efi/platform` | `ARTFrequency` | `uint64` Hz, only when CPUID leaf 15H reports a crystal frequency |
| `/efi/platform` | `system-id` (absent) | not published yet, deliberately: on x86_64 `IOPlatformExpert.cpp` derives `IOPlatformUUID` from this 16-byte value (else `/options` `platform-uuid`, also absent), and the only honest source is the SMBIOS type 1 UUID, which the loader does not parse yet. A constant or random value would give every machine, or every boot, a false identity. Until then `IOPlatformUUID` is unset; its only reader is `gethostuuid(2)` (`bsd/kern/sys_generic.c` through `IOBSDGetPlatformUUID`), a user-space request that then fails rather than lies. Open item for the loader: read SMBIOS type 1 from the `SMBIOS`/`SMBIOS3` table and publish it when it is not all zero or all ones |
| `/cpus/cpu@0` | `device_type`, `reg` | `cpu`, 0 |

`/chosen/memory-map` is where later stages add `RAMDisk`, `Driver-<address>` and the
kernel-collection entries, each `{address, length}`.

### EFI runtime services

`efi_init` (`osfmk/i386/AT386/model_dep.c`) maps each `EFI_MEMORY_RUNTIME` descriptor
at its `VirtualStart` with `pmap_map_bd`, which fills existing page-table entries and
cannot create any. The only kernel address range that has page tables that early is
the static map of `[0, kaddr + ksize)` at `0xffffff8000000000`. So the loader:

1. reserves the runtime window in the arena, one page for each runtime page;
2. gives every runtime descriptor a `VirtualStart` in that window, in map order, and
   leaves `VirtualStart` zero in every other descriptor;
3. computes where the system table and the runtime-services table will be, before the
   call, from the descriptors that hold them;
4. calls `SetVirtualAddressMap(MapSize, DescriptorSize, DescriptorVersion, Map)` once,
   after `ExitBootServices`, with the map `ExitBootServices` accepted.

The serial lines are one `LOADER rt type= phys= pages= virt=` for each region and
`LOADER svam-ok regions= pages= window= window-pages= system-table=
runtime-services=`. The test kernel maps the window with its own page tables, unmaps
the regions' physical addresses, checks both tables' signatures and CRC-32, and calls
`GetTime`, `GetNextVariableName` and `GetVariable` through the virtual addresses.

### Frequencies

XNU's `tsc_init` (`osfmk/i386/tsc.c`) needs the TSC frequency and the bus clock the
local APIC timer counts. Under TCG neither CPUID leaf 15H nor the platform MSRs give
them, so the loader measures both after `ExitBootServices`, against the ACPI PM
timer (3579545 Hz, found through the FADT) or the HPET when the FADT names no PM
timer, and uses CPUID 15H/16H only when the processor reports a crystal frequency.

- `TSCFrequency`: TSC ticks per second.
- `FSBFrequency` (device tree and `boot_args`): the local APIC timer's input clock in
  Hz, measured with the divide configuration at 1.
- The serial line `LOADER tsc source= hz= error-ppm= bus-hz= bus-error-ppm=
  initial=` states the bound of the measurement itself: each reference read is
  bracketed by two TSC reads and may lie anywhere between them, and the reference
  counts in whole ticks, so the bound is half of both brackets over the TSC interval
  plus two ticks over the reference interval. The interval is a twentieth of a
  second; under QEMU TCG the bound comes to 15 ppm for the TSC and 22 ppm for the
  bus clock. The reference oscillator's own tolerance is not in the figure: the
  kernel's clock is as accurate as the firmware's timer, no more.
- The test kernel measures both again against the 8254 timer and refuses a
  difference above 5000 ppm.

Stock `tsc_init` (`osfmk/i386/tsc.c`) never reads `TSCFrequency`. What it does
depends on the CPU family `cpuid.c` assigns, and under QEMU TCG every path but one
fails:

- A hypervisor that reports both frequencies in CPUID leaf 0x40000010 is used
  before any family check. Whether TCG offers that leaf is not verified.
- Skylake, Kaby Lake, Comet Lake, Ice Lake: TSC = ART × N / M from CPUID leaf 15H
  (`ARTFrequency` from `/efi/platform`, else a constant). TCG has no leaf 15H, so N
  and M are 0 and the conversion divides by zero.
- Every other family except Penryn (the `default:` case, Nehalem through Broadwell):
  reads `FSBFrequency` (falling back to `BASE_NHM_CLOCK_SOURCE` when it is 0, so it
  never reaches the `EFI not supported` panic) and takes the bus ratio from
  `MSR_PLATFORM_INFO` bits 15:8. QEMU 8.2.2 TCG reads that MSR as 0 (measured with a
  probe kernel: `platform_info=0x0000000000000000` on Penryn and Skylake-Client), so
  `tscGranularity` is 0 and `tsc.c` divides by it.
- Penryn: reads `FSBFrequency` and the ratio from `IA32_PERF_STS` bits 44:40. TCG
  reports `perf_sts=0x00000400000003e8`, ratio 4, so the kernel computes a TSC of
  4 × the loader's bus value; with the bus clock QEMU's TSC implies, the time base
  runs at the wrong rate (4 GHz assumed against ~2.3 GHz measured).

S06's `x86-cpu-vendor` patch is what makes the kernel prefer the two measured values.

### Random seed

`/chosen/random-seed` is 64 bytes, the XOR of every source that answers: the
firmware's `EFI_RNG_PROTOCOL`, `RDSEED` and `RDRAND`. The serial line
`LOADER random-seed sources=<mask>` names them (1, 2, 4). With no source the loader
refuses to boot (`LOADER ERR random-seed`): a constant or a clock is never a seed.
OVMF offers the protocol when the machine has a `virtio-rng-pci` device.

## Boot arguments XNU reads

Generated from the kernel sources by looking for `PE_parse_boot_arg*` and `TUNABLE*`
with a literal name: 657 names. An argument read under a computed name is not here,
and some are compiled in only for a DEVELOPMENT, DEBUG or KASAN kernel.

### bsd

| Argument | Read in |
|---|---|
| `-bsdmgroot` | `bsd/kern/bsd_init.c` |
| `-bsdmgroot-ramdisk` | `bsd/kern/imageboot.c` |
| `-disable_aslr` | `bsd/kern/bsd_init.c` |
| `-disable_syscallfilter` | `bsd/kern/kern_proc.c` |
| `-disable_user_faults` | `bsd/kern/kern_exit.c` |
| `-engineering_sample_hide_status` | `bsd/kern/kern_mib.c` |
| `-hide_process_traced` | `bsd/kern/bsd_init.c` |
| `-kill_on_no_paging_space` | `bsd/kern/kern_memorystatus.c` |
| `-l` | `bsd/kern/kdebug_common.c` |
| `-memorystatus-skip-fg-notify` | `bsd/kern/kern_memorystatus.c` |
| `-minimalboot` | `bsd/kern/bsd_init.c` |
| `-no_sigsys` | `bsd/kern/subr_xxx.c` |
| `-no_vnode_drain` | `bsd/vfs/vfs_subr.c` |
| `-no_vnode_jetsam` | `bsd/vfs/vfs_subr.c` |
| `-nobsdmgroot` | `bsd/kern/bsd_init.c` |
| `-novfscache` | `bsd/vfs/vfs_cache.c` |
| `-oslog_stream_verify` | `bsd/kern/subr_log_stream.c` |
| `-restore` | `bsd/kern/kern_csr.c`, `iokit/Kernel/IONVRAM.cpp` and others |
| `-rootdmg-ramdisk` | `bsd/kern/imageboot.c` |
| `-s` | `bsd/kern/bsd_init.c`, `iokit/bsddev/IOKitBSDInit.cpp` |
| `-vnode_cache_defeat` | `bsd/vfs/vfs_cache.c` |
| `-x` | `bsd/kern/bsd_init.c`, `iokit/Kernel/IOPlatformExpert.cpp` and others |
| `aio_new_workq` | `bsd/kern/kern_aio.c` |
| `allow_managed_mitigation` | `bsd/kern/kern_resource.c` |
| `alt-dyld` | `bsd/kern/bsd_init.c` |
| `amfi` | `bsd/kern/kern_codesigning.c` |
| `amfi_allow_any_signature` | `bsd/kern/kern_codesigning.c` |
| `amfi_dev_mode_policy` | `bsd/kern/kern_codesigning.c` |
| `amfi_get_out_of_my_way` | `bsd/kern/kern_codesigning.c` |
| `amfi_relax_profile_trust` | `bsd/kern/kern_codesigning.c` |
| `amfi_unrestrict_task_for_pid` | `bsd/kern/kern_codesigning.c` |
| `arp0` | `bsd/kern/imageboot.c` |
| `bingrade` | `bsd/kern/mach_loader.c` |
| `bpf_hdr_comp` | `bsd/net/bpf.c` |
| `bsdmgpath` | `bsd/kern/bsd_init.c` |
| `cs_debug` | `bsd/kern/kern_cs.c` |
| `cs_enforcement_disable` | `bsd/kern/kern_codesigning.c`, `bsd/kern/kern_cs.c` |
| `cs_enforcement_panic` | `bsd/kern/kern_cs.c` |
| `cs_integrity_skip` | `bsd/kern/kern_codesigning.c` |
| `cs_library_val_enable` | `bsd/kern/kern_cs.c` |
| `cs_relax_platform_task_ports` | `bsd/kern/kern_cs.c` |
| `defaults` | `bsd/kern/kern_sysctl.c` |
| `dext_panic_coredump` | `bsd/kern/kern_exec.c` |
| `dtrace_dof_mode` | `bsd/dev/dtrace/dtrace.c` |
| `dtrace_kernel_symbol_mode` | `bsd/dev/dtrace/dtrace.c` |
| `dyld_flags` | `bsd/kern/kern_sysctl.c` |
| `dyldsuffix` | `bsd/kern/bsd_init.c` |
| `ecore_verify_threads` | `bsd/vfs/vfs_cluster.c` |
| `enable_proc_exit_lpexit_spin` | `bsd/kern/kern_exit.c` |
| `enable_skstb` | `bsd/kern/kern_sysctl.c`, `bsd/kern/sys_sched.c` and others |
| `enable_skstsct` | `bsd/kern/sys_sched.c`, `osfmk/arm64/machine_routines.c` and others |
| `entitled_max_task_pmem` | `bsd/kern/kern_memorystatus.c` |
| `exe_boothash_salt` | `bsd/kern/kern_exec.c` |
| `execfailurecrashes` | `bsd/kern/kern_exec.c` |
| `fast_jetsam_enabled` | `bsd/kern/kern_memorystatus.c` |
| `firehose_chunk_count` | `bsd/kern/subr_log.c` |
| `firehose_io_pages` | `bsd/kern/subr_log.c` |
| `fq_codel_enable_pacing` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_codel_quantum` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_def_c_target_qdelay` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_def_c_update_interval` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_def_l4s_target_qdelay` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_def_l4s_update_interval` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_ll_c_target_qdelay` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_ll_c_update_interval` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_ll_l4s_target_qdelay` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fq_if_ll_l4s_update_interval` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `fsw_use_dual_sized_pool` | `bsd/skywalk/nexus/flowswitch/fsw.c` |
| `fsw_use_max_mtu_buffer` | `bsd/net/dlil.c` |
| `if_attach_nx` | `bsd/net/dlil.c` |
| `if_link_heuristics` | `bsd/net/dlil.c` |
| `if_management_verbose` | `bsd/net/if.c` |
| `ifa_debug` | `bsd/netinet/in_mcast.c`, `bsd/netinet/ip_output.c` and others |
| `ifcq_drr_max` | `bsd/net/pktsched/pktsched_fq_codel.c` |
| `ifma_debug` | `bsd/net/if.c` |
| `IgnoreFBTBlacklist` | `bsd/dev/dtrace/fbt_blacklist.c` |
| `in6_embedded_scope` | `bsd/netinet6/ip6_input.c` |
| `ina6ddr_nhash` | `bsd/netinet6/ip6_input.c` |
| `inaddr_nhash` | `bsd/netinet/ip_input.c` |
| `initmcl` | `bsd/kern/uipc_mbuf_mcache.c` |
| `intcoproc_unrestricted` | `bsd/net/if.c` |
| `io_throttle_period_tier1` | `bsd/miscfs/specfs/spec_vnops.c` |
| `io_throttle_period_tier2` | `bsd/miscfs/specfs/spec_vnops.c` |
| `io_throttle_period_tier3` | `bsd/miscfs/specfs/spec_vnops.c` |
| `io_throttle_window_tier1` | `bsd/miscfs/specfs/spec_vnops.c` |
| `io_throttle_window_tier2` | `bsd/miscfs/specfs/spec_vnops.c` |
| `io_throttle_window_tier3` | `bsd/miscfs/specfs/spec_vnops.c` |
| `iosched` | `bsd/miscfs/specfs/spec_vnops.c` |
| `ip6_checkinterface` | `bsd/netinet6/ip6_input.c` |
| `ip_checkinterface` | `bsd/netinet/ip_input.c` |
| `jetsam_high_relaunch_candidates_threshold_percent` | `bsd/kern/kern_memorystatus_policy.c` |
| `jetsam_idle_snapshot` | `bsd/kern/kern_memorystatus.c` |
| `jetsam_kill_on_low_swap` | `bsd/kern/kern_memorystatus.c` |
| `jetsam_proc_cause_panic` | `bsd/kern/kern_memorystatus.c` |
| `jetsam_proc_name_panic` | `bsd/kern/kern_memorystatus.c` |
| `jetsam_proc_size_panic` | `bsd/kern/kern_memorystatus.c` |
| `keepsyms` | `bsd/dev/dtrace/dtrace.c`, `libkern/c++/OSKext.cpp` and others |
| `kern.jetsam_user_freezer_snapshot` | `bsd/kern/kern_memorystatus.c` |
| `kern.swap_all_apps` | `bsd/kern/kern_memorystatus.c` |
| `kernelmanagerd` | `bsd/kern/kern_mib.c` |
| `kevent_debug` | `bsd/kern/kern_event.c` |
| `kmem` | `bsd/dev/mem.c` |
| `launchdsuffix` | `bsd/kern/kern_exec.c` |
| `legacy_footprint_entitlement_mode` | `bsd/kern/kern_exec.c` |
| `lo_txstart` | `bsd/net/if_loop.c` |
| `machine-timeouts` | `bsd/kern/kern_sysctl.c`, `osfmk/arm/arm_init.c` and others |
| `management_control_unrestricted` | `bsd/net/if.c` |
| `management_data_unrestricted` | `bsd/net/if.c` |
| `max_jetsam_threads` | `bsd/kern/kern_memorystatus.c` |
| `mbuf_debug` | `bsd/kern/uipc_mbuf_mcache.c` |
| `mbuf_limit` | `bsd/kern/uipc_mbuf.c` |
| `mbuf_pool` | `bsd/dev/unix_startup.c` |
| `mcache_flags` | `bsd/kern/mcache.c` |
| `memorystatus_aging_stuck_time_s` | `bsd/kern/kern_memorystatus.c` |
| `memorystatus_cache_purge_backoff_ns` | `bsd/kern/kern_memorystatus_policy.c` |
| `memorystatus_freeze_daemons_all_allowed` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freeze_last_processes_thawed_cache_size` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freeze_max_candidate_band` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freeze_prevent_refreeze_of_recently_thawed` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freeze_shared_memory` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freezer_use_demotion_list` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_freezer_use_ordered_list` | `bsd/kern/kern_memorystatus_freeze.c` |
| `memorystatus_idle_deferral_time_s` | `bsd/kern/kern_memorystatus.c` |
| `memorystatus_kill_on_sustained_pressure` | `bsd/kern/kern_memorystatus.c` |
| `memorystatus_log_level` | `bsd/kern/kern_memorystatus.c` |
| `memorystatus_pressure_config` | `bsd/kern/kern_memorystatus_notify.c` |
| `memstat_ballast_offset_mb` | `bsd/kern/kern_memorystatus.c` |
| `memstat_no_task_limit_increase` | `bsd/kern/kern_memorystatus.c` |
| `memstat_sustained_pressure_max_pri` | `bsd/kern/kern_memorystatus_notify.c` |
| `mleak_sample_factor` | `bsd/kern/uipc_mbuf_mcache.c` |
| `msgbuf` | `bsd/kern/subr_log.c` |
| `nbuf` | `bsd/kern/bsd_init.c` |
| `ncl` | `bsd/dev/unix_startup.c` |
| `ncsmr` | `bsd/vfs/vfs_cache.c` |
| `net_affinity` | `bsd/net/dlil.c` |
| `net_async` | `bsd/net/dlil.c` |
| `net_diagnose_on` | `bsd/net/init.c` |
| `net_rtref` | `bsd/net/dlil.c` |
| `net_rxpoll` | `bsd/net/dlil.c` |
| `no32exec` | `bsd/kern/bsd_init.c` |
| `no_paging_space_throttle_delay_ns` | `bsd/kern/kern_memorystatus.c` |
| `num_verify_threads` | `bsd/vfs/vfs_cluster.c` |
| `oslog_stream_csize` | `bsd/kern/subr_log_stream.c` |
| `oslog_stream_size` | `bsd/kern/subr_log_stream.c` |
| `pac_sigreturn_token` | `bsd/dev/arm/unix_signal.c` |
| `panic-on-proc-crash` | `bsd/kern/bsd_init.c` |
| `panic-on-proc-exit` | `bsd/kern/bsd_init.c` |
| `panic-on-proc-spawn-fail` | `bsd/kern/bsd_init.c` |
| `panic_on_crash_disabled` | `bsd/kern/kern_exit.c` |
| `panic_on_error_exit` | `bsd/kern/kern_exit.c` |
| `pmap_cs_allow_any_signature` | `bsd/kern/kern_codesigning.c` |
| `pmap_cs_allow_modified_code_pages` | `bsd/kern/kern_codesigning.c` |
| `pmap_cs_unrestrict_pmap_cs_disable` | `bsd/kern/kern_codesigning.c` |
| `policy_check` | `bsd/kern/bsd_init.c` |
| `rd` | `bsd/kern/bsd_init.c`, `iokit/bsddev/IOKitBSDInit.cpp` |
| `rootdmg-maxsize` | `bsd/kern/imageboot.c` |
| `rp` | `bsd/kern/imageboot.c` |
| `rp0` | `bsd/kern/imageboot.c`, `bsd/kern/netboot.c` |
| `rp1` | `bsd/kern/imageboot.c`, `bsd/kern/netboot.c` |
| `rte_debug` | `bsd/net/route.c` |
| `serial` | `bsd/kern/kern_mib.c`, `osfmk/arm/arm_init.c` and others |
| `sigrestrict` | `bsd/kern/kern_sig.c` |
| `sk_cksum_rx` | `bsd/skywalk/core/skywalk.c` |
| `sk_cksum_tx` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_aux_cell_rx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_aux_cell_tx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_awdl_rx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_awdl_tx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_rx_mbq_limit` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_txmodel` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_usb_eth_rx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_usb_eth_tx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_wap_rx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_wap_tx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_wif_rx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_compat_wif_tx_ring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_disable_llink` | `bsd/skywalk/nexus/netif/nx_netif_llink.c` |
| `sk_fsw_gso_mtu` | `bsd/skywalk/core/skywalk.c` |
| `sk_fsw_max_bufs` | `bsd/skywalk/core/skywalk.c` |
| `sk_fsw_rx_agg_tcp` | `bsd/skywalk/core/skywalk.c` |
| `sk_fsw_tx_agg_tcp` | `bsd/skywalk/core/skywalk.c` |
| `sk_guard` | `bsd/skywalk/core/skywalk.c` |
| `sk_headguard_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_ll_prefix` | `bsd/skywalk/core/skywalk.c` |
| `sk_max_flows` | `bsd/skywalk/core/skywalk.c` |
| `sk_min_pool_size` | `bsd/skywalk/core/skywalk.c` |
| `sk_native_txmodel` | `bsd/skywalk/core/skywalk.c` |
| `sk_net_rxring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_net_txring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_netif_direct` | `bsd/skywalk/core/skywalk.c` |
| `sk_netif_q_stats` | `bsd/skywalk/core/skywalk.c` |
| `sk_netif_rx_mit` | `bsd/skywalk/core/skywalk.c` |
| `sk_netif_tx_mit` | `bsd/skywalk/core/skywalk.c` |
| `sk_opp_defunct` | `bsd/skywalk/core/skywalk.c` |
| `sk_pp_min_striding_size` | `bsd/skywalk/packet/pbufpool.c` |
| `sk_rxring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_tailguard_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_ts_delay_timeout` | `bsd/skywalk/core/skywalk.c` |
| `sk_tx_delay_qlen` | `bsd/skywalk/core/skywalk.c` |
| `sk_txring_sz` | `bsd/skywalk/core/skywalk.c` |
| `sk_verbose` | `bsd/skywalk/core/skywalk.c` |
| `skmem_clear_min` | `bsd/skywalk/mem/skmem_cache.c` |
| `skmem_debug` | `bsd/skywalk/mem/skmem_cache.c` |
| `skmem_drv_buf_seg_size` | `bsd/skywalk/mem/skmem_region.c` |
| `skmem_md_seg_size` | `bsd/skywalk/mem/skmem_region.c` |
| `skmem_seg_size` | `bsd/skywalk/mem/skmem_region.c` |
| `skmem_usr_buf_seg_size` | `bsd/skywalk/mem/skmem_region.c` |
| `socket_debug` | `bsd/kern/uipc_socket.c` |
| `sosend_assert_panic` | `bsd/kern/uipc_socket.c` |
| `syscall_rejection_mode` | `bsd/kern/kern_debug.c` |
| `tcp_link_heuristics` | `bsd/netinet/tcp_subr.c` |
| `tcp_log` | `bsd/netinet/tcp_subr.c` |
| `tcp_rxt_seg_max` | `bsd/netinet/tcp_subr.c` |
| `trace` | `bsd/kern/kdebug_common.c` |
| `trace_panic` | `bsd/kern/kdebug_common.c` |
| `trace_typefilter` | `bsd/kern/kdebug_common.c` |
| `trace_wake` | `bsd/kern/kdebug_common.c` |
| `trace_wrap` | `bsd/kern/kdebug_common.c` |
| `udp_log` | `bsd/netinet/udp_usrreq.c` |
| `unentitled_ios_sim_launch` | `bsd/kern/kern_exec.c` |
| `uthread_iocount_trace` | `bsd/vfs/vfs_subr.c` |
| `vfs_purge_vm_pagers` | `bsd/vfs/vfs_syscalls.c` |
| `vlan` | `bsd/net/if_vlan.c` |
| `vm_pressure_notify_min_footprint_mb` | `bsd/kern/kern_memorystatus_notify.c` |
| `vm_shared_region_by_entitlement` | `bsd/kern/kern_exec.c` |
| `vm_shared_region_per_team_id` | `bsd/kern/kern_exec.c` |
| `vm_shared_region_reslide_aslr` | `bsd/kern/kern_exec.c` |
| `vm_shared_region_reslide_restrict` | `bsd/kern/kern_exec.c` |
| `vn_dealloc_level` | `bsd/vfs/vfs_subr.c` |
| `vnguard` | `bsd/kern/kern_guarded.c` |
| `vnode_iocount_trace` | `bsd/vfs/vfs_subr.c` |

### iokit

| Argument | Read in |
|---|---|
| `boot-uuid` | `iokit/bsddev/IOKitBSDInit.cpp` |
| `clamshell` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `corefile_size_mb` | `iokit/bsddev/IOKitBSDInit.cpp` |
| `darkwake` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `dart` | `iokit/Kernel/IOPlatformExpert.cpp` |
| `dextrelaunch` | `iokit/Kernel/IOService.cpp` |
| `disable_dext_crash_reboot` | `iokit/Kernel/IOUserServer.cpp` |
| `dk` | `iokit/Kernel/IOUserServer.cpp` |
| `dk_panic_on_setpowerstate_hang` | `iokit/Kernel/IOService.cpp` |
| `dk_panic_on_shutdown_hang` | `iokit/Kernel/IOService.cpp` |
| `dk_power_state_timeout_ms` | `iokit/Kernel/IOService.cpp` |
| `dk_shutdown_timeout_ms` | `iokit/Kernel/IOService.cpp` |
| `enforce-power-entitlement` | `iokit/Kernel/IOUserClient.cpp` |
| `enforce_platform_action_safety` | `iokit/Kernel/IOPlatformExpert.cpp` |
| `epdm-skip-nvram` | `iokit/Kernel/IONVRAM.cpp` |
| `exp` | `iokit/Kernel/IODeviceTreeSupport.cpp` |
| `halt_restart_timeout` | `iokit/Kernel/IOPlatformExpert.cpp` |
| `haltmslog` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `haltmspanic` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `hfile` | `iokit/Kernel/IOHibernateIO.cpp` |
| `interrupt_accounting` | `iokit/Kernel/IOInterruptAccounting.cpp` |
| `io` | `iokit/Kernel/IOKitDebug.cpp` |
| `iocthreads` | `iokit/Kernel/IOService.cpp` |
| `iokit_print_verbose_match_logs` | `iokit/Kernel/IOService.cpp` |
| `iotrace` | `iokit/Kernel/IOKitDebug.cpp`, `osfmk/kern/iotrace.c` |
| `kernPOST` | `iokit/Kernel/IOServicePM.cpp`, `osfmk/arm64/machine_routines.c` and others |
| `mseg` | `iokit/Kernel/IOMemoryCursor.cpp` |
| `network-type` | `iokit/bsddev/IOKitBSDInit.cpp` |
| `noidle` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `nvram-log` | `iokit/Kernel/IONVRAM.cpp` |
| `pmcallouttimer` | `iokit/Kernel/IOServicePM.cpp` |
| `pmtimeout` | `iokit/Kernel/IOServicePM.cpp` |
| `rootdev` | `iokit/bsddev/IOKitBSDInit.cpp` |
| `setpowerstate_log` | `iokit/Kernel/IOServicePM.cpp` |
| `setpowerstate_panic` | `iokit/Kernel/IOServicePM.cpp` |
| `swd_panic` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `swd_sleeptimeout` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `swd_timeout` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `swd_wakereason_panic` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `swd_waketimeout` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `test_sleep_in_vm` | `iokit/Kernel/IOPMrootDomain.cpp` |
| `wdt` | `iokit/bsddev/IOKitBSDInit.cpp`, `osfmk/arm/arm_init.c` and others |

### libkern

| Argument | Read in |
|---|---|
| `-nokcmismatchpanic` | `libkern/c++/OSKext.cpp` |
| `daily_max_dext_crashes` | `libkern/c++/OSKext.cpp` |
| `kextlog` | `libkern/c++/OSKext.cpp` |
| `lq_nslots` | `libkern/os/log_queue.c` |
| `lq_size_order` | `libkern/os/log_queue.c` |
| `rlog` | `libkern/os/refcnt.c` |

### osfmk

| Argument | Read in |
|---|---|
| `-cpuid` | `osfmk/i386/cpuid.c` |
| `-disable_atm` | `osfmk/atm/atm.c` |
| `-disable_cseg_write_protection` | `osfmk/vm/vm_compressor.c` |
| `-disable_exclave_stackshot` | `osfmk/kern/kern_stackshot.c` |
| `-disable_freezer_cseg_acct` | `osfmk/vm/vm_compressor.c` |
| `-disable_mtx_chk` | `osfmk/i386/locks_i386_opt.c`, `osfmk/kern/lock_mtx.c` |
| `-disable_x86_64h` | `osfmk/i386/cpuid.c` |
| `-enable_x86_64h` | `osfmk/i386/cpuid.c` |
| `-enforce_strict_reply` | `osfmk/ipc/ipc_policy.c` |
| `-fp_exceptions` | `osfmk/arm64/sleh.c` |
| `-interrupt_latency_assert_enable` | `osfmk/i386/trap.c` |
| `-ipcpv_telemetry_enabled` | `osfmk/ipc/ipc_policy.c` |
| `-kernel_text_ps_4K` | `osfmk/x86_64/pmap.c` |
| `-kt-shared` | `osfmk/kern/kalloc.c` |
| `-no-precise-pmcs` | `osfmk/kern/recount.c` |
| `-no_corpses` | `osfmk/corpses/corpse.c` |
| `-no_shared_cr3` | `osfmk/x86_64/pmap.c` |
| `-no_slto_panic` | `osfmk/kern/startup.c` |
| `-nomsr35h` | `osfmk/i386/cpuid.c` |
| `-nomt_core` | `osfmk/x86_64/cpc_x86_64.c` |
| `-panic_on_exception_triage` | `osfmk/kern/exception.c` |
| `-pmap_disable_kheap_nx` | `osfmk/x86_64/pmap.c` |
| `-pmap_disable_kstack_nx` | `osfmk/x86_64/pmap.c` |
| `-pmap_pagetable_corruption_deassert` | `osfmk/i386/pmap_internal.h` |
| `-pmap_pcid_disable` | `osfmk/x86_64/pmap_pcid.c` |
| `-pmap_smap_disable` | `osfmk/x86_64/pmap.c` |
| `-pmap_smep_disable` | `osfmk/x86_64/pmap.c` |
| `-pmap_trace` | `osfmk/x86_64/pmap.c` |
| `-qos-policy-allow` | `osfmk/kern/thread_policy.c` |
| `-rt-allow_policy-enable` | `osfmk/kern/thread_policy.c` |
| `-show_pointers` | `osfmk/kern/startup.c` |
| `-topo` | `osfmk/i386/cpu_threads.c` |
| `-vm_compressor_hybrid` | `osfmk/vm/vm_compressor_algorithms.c` |
| `-vm_compressor_wk` | `osfmk/vm/vm_compressor_algorithms.c` |
| `-zc` | `osfmk/kern/zalloc.c` |
| `-zt` | `osfmk/kern/zalloc.c` |
| `_fpu` | `osfmk/i386/cpuid.c` |
| `_panicd_corename` | `osfmk/kdp/kdp_udp.c` |
| `_panicd_ip` | `osfmk/kdp/kdp_udp.c` |
| `_router_ip` | `osfmk/kdp/kdp_udp.c` |
| `allow_legacy_mach_msg` | `osfmk/ipc/ipc_policy.c` |
| `alternate_debugger_init` | `osfmk/arm64/alternate_debugger.c` |
| `alternate_debugger_init_pages` | `osfmk/arm64/alternate_debugger.c` |
| `alternate_debugger_pause_for_load_at_boot` | `osfmk/arm64/alternate_debugger.c` |
| `arm64_maxoffset` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `arm_maxoffset` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `atm_diagnostic_config` | `osfmk/atm/atm.c` |
| `avx512` | `osfmk/i386/fpu.c` |
| `bg_preempt` | `osfmk/kern/sched_prim.c` |
| `bootprofile_buffer_size` | `osfmk/kern/bootprofile.c` |
| `bootprofile_interval_ms` | `osfmk/kern/bootprofile.c` |
| `bootprofile_proc_name` | `osfmk/kern/bootprofile.c` |
| `bootprofile_stackshot_flags` | `osfmk/kern/bootprofile.c` |
| `bootprofile_type` | `osfmk/kern/bootprofile.c` |
| `bpret` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` |
| `c_debug_events` | `osfmk/vm/vm_compressor.c` |
| `c_ripe_age_s` | `osfmk/vm/vm_compressor.c` |
| `c_segment_mprotect` | `osfmk/vm/vm_compressor.c` |
| `clump_size` | `osfmk/vm/vm_resident.c` |
| `cluster_power` | `osfmk/arm64/machine_routines.c` |
| `colors` | `osfmk/vm/vm_resident.c` |
| `compress_mte` | `osfmk/vm/vm_object.c` |
| `coredump_encryption` | `osfmk/kdp/kdp_core.c` |
| `corpse_for_fatal_memkill` | `osfmk/corpses/corpse.c` |
| `corpse_threshold_system_limit` | `osfmk/corpses/corpse.c` |
| `cpu_boot_timeout_secs` | `osfmk/kern/processor.c` |
| `cpulimit_affects_quantum` | `osfmk/kern/sched_prim.c` |
| `cpumask` | `osfmk/arm64/machine_routines.c` |
| `cpus` | `osfmk/arm64/machine_routines.c`, `osfmk/i386/i386_init.c` |
| `cpus_defeatures` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` |
| `cpus_per_pset` | `osfmk/i386/cpu_topology.c` |
| `cv_notif_port_required_enforced` | `osfmk/ipc/ipc_policy.c` |
| `cwad` | `osfmk/i386/cpuid.c` |
| `cwae` | `osfmk/i386/cpuid.c` |
| `dataconstro` | `osfmk/x86_64/pmap.c` |
| `debug` | `osfmk/kern/debug.c` |
| `debug4k_filter` | `osfmk/vm/vm_map.c` |
| `delay_above_gb` | `osfmk/vm/vm_resident.c` |
| `diag` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` and others |
| `direct_handoff` | `osfmk/kern/sched_prim.c` |
| `disable_conclave_taint` | `osfmk/kern/task.c` |
| `disable_exc_resource` | `osfmk/kern/task.c` |
| `disable_exc_resource_during_audio` | `osfmk/kern/task.c` |
| `disable_NO_SMT_threads` | `osfmk/kern/sched_dualq.c` |
| `disable_persona_propagate_check` | `osfmk/bank/bank.c` |
| `drain_uart_sync` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` and others |
| `enable_copyout_shim` | `osfmk/kern/copyout_shim.c` |
| `enable_pac_exception` | `osfmk/kern/task.c` |
| `enable_sme` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` |
| `enable_wakeup_reports` | `osfmk/kern/task.c` |
| `exc_on_frozen_swapin` | `osfmk/vm/vm_compressor.c` |
| `exc_resource_threads_enabled` | `osfmk/kern/thread.c` |
| `exc_via_corpse_forking` | `osfmk/corpses/corpse.c` |
| `exception_log_max_pid` | `osfmk/kern/exception.c` |
| `exclaves_debug` | `osfmk/kern/exclaves.c` |
| `exclaves_entitlement_flags` | `osfmk/kern/exclaves.c` |
| `exclaves_ipcb_cache` | `osfmk/kern/exclaves_xnuproxy.c` |
| `expecting_ipi_wfe_timeout_usec` | `osfmk/arm64/cpu.c` |
| `fastipi` | `osfmk/arm64/machine_routines.c` |
| `fastipitimeout` | `osfmk/arm64/machine_routines.c` |
| `fbdp_no_panic4` | `osfmk/vm/vm_object.c` |
| `fill` | `osfmk/vm/vm_resident.c` |
| `fpsimd_fault_popc` | `osfmk/i386/fpu.c` |
| `gobj_do_simulated_crashes` | `osfmk/vm/vm_map.c` |
| `gobj_telemetry_threshold` | `osfmk/vm/vm_map.c` |
| `hcalls` | `osfmk/i386/cpuid.c` |
| `himemory_mode` | `osfmk/i386/i386_init.c` |
| `hwm_user_cores` | `osfmk/kern/task.c` |
| `immediate_NMI` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` and others |
| `imp_interactive_receiver` | `osfmk/kern/task_policy.c` |
| `insn_capcnt` | `osfmk/i386/i386_init.c` |
| `intcpumax` | `osfmk/i386/lapic_native.c` |
| `interrupt_latency_cap_us` | `osfmk/i386/trap.c` |
| `interrupt_watchdog` | `osfmk/i386/mp.c` |
| `io_telemetry_limit` | `osfmk/kern/task.c` |
| `iokit_iomd_setownership_enabled` | `osfmk/vm/vm_init.c` |
| `iotrace_epc` | `osfmk/kern/iotrace.c` |
| `ipc_control_port_options` | `osfmk/ipc/ipc_policy.c` |
| `ipc_portbt` | `osfmk/ipc/ipc_port.c` |
| `jtag` | `osfmk/arm64/cpu.c` |
| `kasan_zrecs` | `osfmk/kern/zalloc.c` |
| `kdp_crashdump_pkt_size` | `osfmk/kdp/kdp_udp.c` |
| `kdp_ip_addr` | `osfmk/kdp/kdp_udp.c` |
| `kdp_match_name` | `osfmk/kdp/kdp_udp.c`, `osfmk/kern/debug.c` |
| `kern.compressor_pool_multiplier` | `osfmk/vm/vm_compressor.c` |
| `kern.perf_tg_no_dipi` | `osfmk/kern/thread_group.c` |
| `kern.thread_group_extra_bytes` | `osfmk/kern/thread_group.c` |
| `kern.thread_group_set_by_bankvoucher` | `osfmk/kern/thread_group.c` |
| `kernel_stack_pages` | `osfmk/kern/stack.c` |
| `kperf` | `osfmk/kperf/kperf.c` |
| `kt` | `osfmk/kern/kalloc.c` |
| `kt_fixed_zones` | `osfmk/kern/kalloc.c` |
| `kt_var_heaps` | `osfmk/kern/kalloc.c` |
| `kt_var_ptr_heaps` | `osfmk/kern/kalloc.c` |
| `lapic_dont_panic` | `osfmk/i386/lapic_native.c` |
| `lbr_support` | `osfmk/i386/i386_init.c` |
| `lck_rw_recursive_shared_assert` | `osfmk/kern/lock_rw.c` |
| `lcks` | `osfmk/kern/locks.c` |
| `longterm` | `osfmk/kern/timer_call.c` |
| `lw_corpses` | `osfmk/corpses/corpse.c` |
| `malloc_no_cow` | `osfmk/vm/vm_map.c` |
| `malloc_no_cow_except_fork` | `osfmk/vm/vm_map.c` |
| `max_cpumon_interval` | `osfmk/kern/task_policy.c` |
| `max_cpumon_percentage` | `osfmk/kern/task_policy.c` |
| `max_unsafe_fixed_quanta` | `osfmk/kern/sched_prim.c` |
| `max_unsafe_rt_quanta` | `osfmk/kern/sched_prim.c` |
| `max_valid_dma_addr` | `osfmk/i386/i386_vm_init.c` |
| `max_wfe_us` | `osfmk/arm64/machine_routines.c` |
| `maxloreserve` | `osfmk/i386/i386_vm_init.c` |
| `maxmem` | `osfmk/arm/arm_init.c`, `osfmk/arm64/sptm/arm_init_sptm.c` and others |
| `memmap` | `osfmk/i386/i386_vm_init.c` |
| `meter` | `osfmk/console/video_console.c` |
| `ml-timeout-global-scale` | `osfmk/kern/machine.c` |
| `ml-timeout-report-phy-read-delay` | `osfmk/kern/machine.c` |
| `ml-timeout-report-phy-write-delay` | `osfmk/kern/machine.c` |
| `mte_ts_compressor` | `osfmk/vm/vm_mteinfo.c` |
| `mte_ts_grab` | `osfmk/vm/vm_mteinfo.c` |
| `mte_ts_grab_rsv` | `osfmk/vm/vm_mteinfo.c` |
| `mte_ts_vmtag` | `osfmk/vm/vm_mteinfo.c` |
| `mtxspin` | `osfmk/arm64/machine_routines.c`, `osfmk/i386/machine_routines.c` |
| `mutex-spin` | `osfmk/arm64/machine_routines.c` |
| `my_zone_make_ro` | `osfmk/kern/zalloc_ro_shim.h` |
| `nested_panic_max` | `osfmk/kern/debug.c` |
| `nointr_consio` | `osfmk/console/serial_console.c` |
| `nonurgent_preemption_timer` | `osfmk/kern/sched_prim.c` |
| `npvhash` | `osfmk/x86_64/pmap.c` |
| `nvram_paniclog` | `osfmk/i386/AT386/model_dep.c` |
| `ool_port_array_enforced` | `osfmk/ipc/ipc_policy.c` |
| `oslog_exclaves` | `osfmk/kern/exclaves_log.c` |
| `pac_replace_ptrs_user` | `osfmk/kern/exception.c` |
| `page_worker_table_size` | `osfmk/vm/vm_object.c` |
| `panic_clmismatch` | `osfmk/i386/i386_init.c` |
| `panic_io_port` | `osfmk/i386/panic_notify.c` |
| `panic_object_not_alive` | `osfmk/vm/vm_fault.c` |
| `panic_on_cs_killed` | `osfmk/vm/vm_fault.c` |
| `panic_on_dyld_issue` | `osfmk/vm/vm_shared_region.c` |
| `panic_on_jit_guard` | `osfmk/arm64/sleh.c` |
| `panic_on_mlock_failure` | `osfmk/vm/vm_map.c` |
| `panic_on_no_footprint_for_debug` | `osfmk/vm/vm_memory_entry.c` |
| `panic_on_trap_mask` | `osfmk/i386/i386_init.c` |
| `panic_on_trap_procname` | `osfmk/i386/i386_init.c` |
| `panic_on_unsigned_execute` | `osfmk/vm/vm_map.c` |
| `panic_restart_timeout` | `osfmk/i386/machine_routines.c` |
| `panicd_port` | `osfmk/kdp/kdp_udp.c` |
| `phyreadmaxus` | `osfmk/i386/machine_routines.c` |
| `phys_carveout_core` | `osfmk/kern/debug.c` |
| `phys_carveout_mb` | `osfmk/kern/debug.c` |
| `phywritemaxus` | `osfmk/i386/machine_routines.c` |
| `pmap_asid_plru` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `pmap_asserts` | `osfmk/x86_64/pmap.c` |
| `pmap_inp_max` | `osfmk/x86_64/pmap_pcid.c` |
| `pmap_ledgers_panic` | `osfmk/kern/ledger.c` |
| `pmap_ledgers_panic_leeway` | `osfmk/kern/ledger.c` |
| `pmap_panic_dev_wimg_on_managed` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `pmap_stats_assert` | `osfmk/x86_64/pmap.c` |
| `pmap_trace` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `pmsafe_debug` | `osfmk/i386/AT386/model_dep.c` |
| `poll` | `osfmk/kern/sched_prim.c` |
| `preempt` | `osfmk/kern/sched_prim.c` |
| `prioritize_launch` | `osfmk/ipc/ipc_port.c` |
| `processor_exit` | `osfmk/kern/processor.c` |
| `pvpanic_io_port` | `osfmk/i386/panic_notify.c` |
| `pvticket` | `osfmk/arm/locks_arm.c`, `osfmk/i386/locks_i386.c` |
| `qos_override_mode` | `osfmk/kern/thread_policy.c` |
| `restricted_data_mode` | `osfmk/kern/kalloc.c` |
| `rt_allow_limit_interval` | `osfmk/kern/thread_policy.c` |
| `rt_allow_limit_percent` | `osfmk/kern/thread_policy.c` |
| `rt_ini_count` | `osfmk/kern/remote_time.c` |
| `safe_fixed_multiplier` | `osfmk/kern/sched_prim.c` |
| `safe_rt_multiplier` | `osfmk/kern/sched_prim.c` |
| `sched_clutch_bucket_group_interactive_pri` | `osfmk/kern/sched_clutch.c` |
| `sched_debug` | `osfmk/kern/sched_prim.c` |
| `sched_decay_penalty` | `osfmk/kern/sched_prim.c` |
| `sched_decay_usage_age_factor` | `osfmk/kern/sched_prim.c` |
| `sched_pri_decay_limit` | `osfmk/kern/sched_prim.c` |
| `secluded_for_apps` | `osfmk/vm/vm_resident.c` |
| `secluded_for_filecache` | `osfmk/vm/vm_resident.c` |
| `secluded_for_iokit` | `osfmk/vm/vm_resident.c` |
| `secluded_shutoff_mb` | `osfmk/vm/vm_resident.c` |
| `secure_coredump` | `osfmk/kdp/sk_core.c` |
| `serverperfmode` | `osfmk/kern/startup.c` |
| `shmem_timeout_sec` | `osfmk/kdp/output_stages/out_shmem.c` |
| `slto_us` | `osfmk/arm64/machine_routines.c`, `osfmk/i386/machine_routines.c` |
| `smr_call_cnt_cap` | `osfmk/kern/smr.c` |
| `smr_call_size_cap` | `osfmk/kern/smr.c` |
| `smr_wait_spin_us` | `osfmk/kern/smr.c` |
| `sop_kstack_reduce` | `osfmk/arm64/sop.c` |
| `specres_debug` | `osfmk/arm/pmap/pmap.c` |
| `sptm_stability_hacks` | `osfmk/arm64/sptm/arm_init_sptm.c` |
| `stackshot_maxsz` | `osfmk/kern/kern_stackshot.c` |
| `stackshot_single_thread` | `osfmk/kern/kern_stackshot.c` |
| `startup_debug` | `osfmk/kern/startup.c` |
| `support_bootcpu_shutdown` | `osfmk/kern/processor.c` |
| `task_exc_guard_default` | `osfmk/kern/task.c` |
| `task_iomon_interval_secs` | `osfmk/kern/task.c` |
| `task_iomon_limit_mb` | `osfmk/kern/task.c` |
| `task_policy_suppression_flags` | `osfmk/kern/task_policy.c` |
| `task_refgrp` | `osfmk/kern/task_ref.c` |
| `task_wakeups_monitor_interval` | `osfmk/kern/task.c` |
| `task_wakeups_monitor_rate` | `osfmk/kern/task.c` |
| `telemetry_buffer_size` | `osfmk/kern/telemetry.c` |
| `telemetry_kernel_buffer_size_pow_2` | `osfmk/kern/telemetry.c` |
| `telemetry_mss_fault_period` | `osfmk/kern/telemetry.c` |
| `telemetry_mss_grab_period` | `osfmk/kern/telemetry.c` |
| `telemetry_notification_leeway` | `osfmk/kern/telemetry.c` |
| `text_corruption_panic` | `osfmk/vm/vm_fault.c` |
| `thid_should_crash` | `osfmk/kern/ipc_tt.c` |
| `timebase_offset` | `osfmk/arm64/cpu.c` |
| `timebase_validation` | `osfmk/arm/rtclock.c` |
| `timer_scan_interval_us` | `osfmk/kern/timer_call.c` |
| `timer_scan_limit_us` | `osfmk/kern/timer_call.c` |
| `tlbto_us` | `osfmk/i386/machine_routines.c` |
| `tlto_us` | `osfmk/arm64/machine_routines.c` |
| `tracephyreadus` | `osfmk/i386/machine_routines.c` |
| `tracephywriteus` | `osfmk/i386/machine_routines.c` |
| `trap_telemetry_disable_all` | `osfmk/kern/trap_telemetry.c` |
| `trap_telemetry_disable_ca` | `osfmk/kern/trap_telemetry.c` |
| `trap_telemetry_dump_code` | `osfmk/kern/trap_telemetry.c` |
| `trap_telemetry_dump_type` | `osfmk/kern/trap_telemetry.c` |
| `ts_htable_buckets` | `osfmk/kern/turnstile.c` |
| `TSC_deadline_timer` | `osfmk/i386/rtclock_native.c` |
| `TSC_sync_margin` | `osfmk/i386/mp.c` |
| `tss_should_crash` | `osfmk/kern/thread_act.c` |
| `turnstile_max_hop` | `osfmk/kern/turnstile.c` |
| `ugo` | `osfmk/kern/thread.c` |
| `uncore_pmi_mask` | `osfmk/arm64/monotonic_arm64.c` |
| `unrestrict_coalition_syscalls` | `osfmk/kern/coalition.c` |
| `up_style_idle_exit` | `osfmk/arm/caches.c` |
| `urgency_notification_abstime` | `osfmk/i386/i386_init.c` |
| `use_contiguous_hint` | `osfmk/arm64/arm_vm_init.c` |
| `validation_disables` | `osfmk/kern/debug.c` |
| `verbose_panic_flow_logging` | `osfmk/kern/debug.c` |
| `vm_cf_max_buf_size` | `osfmk/vm/vm_map.c` |
| `vm_chead_rehint` | `osfmk/vm/vm_object.c` |
| `vm_chead_select` | `osfmk/vm/vm_object.c` |
| `vm_cheads` | `osfmk/vm/vm_object.c` |
| `vm_check_refs_on_alloc` | `osfmk/vm/vm_resident.c` |
| `vm_compression_limit` | `osfmk/vm/vm_compressor.c` |
| `vm_compressor_codec` | `osfmk/vm/vm_compressor_algorithms.c` |
| `vm_compressor_minor_frag_threshold_pct` | `osfmk/vm/vm_compressor.c` |
| `vm_compressor_scavenger_enabled` | `osfmk/vm/vm_pageout.c` |
| `vm_compressor_segment_buffer_size` | `osfmk/vm/vm_compressor.c` |
| `vm_compressor_validation` | `osfmk/vm/vm_compressor.c` |
| `vm_deactivate_behind` | `osfmk/vm/vm_fault.c` |
| `vm_deactivate_behind_min_resident_ratio` | `osfmk/vm/vm_fault.c` |
| `vm_debug` | `osfmk/vm/vm_map.c` |
| `vm_footprint_suspend_allowed` | `osfmk/arm/pmap/pmap.c`, `osfmk/arm64/sptm/pmap/pmap.c` |
| `vm_lock_contention_debug` | `osfmk/vm/vm_map.c` |
| `vm_log_debug` | `osfmk/vm/vm_pageout.c` |
| `vm_log_to_serial` | `osfmk/vm/vm_pageout.c` |
| `vm_map_debug_apple_protect` | `osfmk/vm/vm_map.c` |
| `vm_map_debug_fourk` | `osfmk/vm/vm_map.c` |
| `vm_map_executable_immutable` | `osfmk/vm/vm_map.c` |
| `vm_map_kernel_alloc_limit_mode` | `osfmk/vm/vm_map.c` |
| `vm_map_range_overflows_log` | `osfmk/vm/vm_map.c` |
| `vm_max_num_swap_files` | `osfmk/vm/vm_compressor_backing_store.c` |
| `vm_memory_malloc_no_cow_mask` | `osfmk/vm/vm_map.c` |
| `vm_object_pagein_throttle` | `osfmk/vm/vm_fault.c` |
| `vm_object_tracking` | `osfmk/vm/vm_object.c` |
| `vm_object_upl_throttle_delay_us` | `osfmk/vm/vm_pageout.c` |
| `vm_page_bg_exclude_external` | `osfmk/vm/vm_resident.c` |
| `vm_page_bg_mode` | `osfmk/vm/vm_resident.c` |
| `vm_page_bg_target` | `osfmk/vm/vm_resident.c` |
| `vm_page_donate_mode` | `osfmk/vm/vm_resident.c` |
| `vm_page_max_speculative_age_q` | `osfmk/vm/vm_pageout.c` |
| `vm_protect_privileged_from_untrusted` | `osfmk/vm/vm_fault.c` |
| `vm_reclaim_abandonment_threshold` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_autotrim_pct_critical` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_autotrim_pct_normal` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_autotrim_pct_pressure` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_chunk_size` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_debug` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_enabled` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_panic_on_kill` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_sampling_period_critical_ns` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_sampling_period_normal_ns` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_sampling_period_pressure_ns` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_wma_denom` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_wma_weight_base` | `osfmk/vm/vm_reclaim.c` |
| `vm_reclaim_wma_weight_cur` | `osfmk/vm/vm_reclaim.c` |
| `vm_restricted_to_single_processor` | `osfmk/vm/vm_pageout.c` |
| `vm_rtfault_records` | `osfmk/vm/vm_fault.c` |
| `vm_sanitize_telemeter_to_serial` | `osfmk/vm/vm_sanitize.c` |
| `vm_shared_region_destroy_delay` | `osfmk/vm/vm_shared_region.c` |
| `vm_swapfile_creation_delay_ns` | `osfmk/vm/vm_compressor_backing_store.c` |
| `vmcomp_ecluster` | `osfmk/vm/vm_pageout.c` |
| `vmcomp_threads` | `osfmk/vm/vm_pageout.c` |
| `vmpgo_pcluster` | `osfmk/vm/vm_pageout.c` |
| `vmpgo_protect_realtime` | `osfmk/vm/vm_pageout.c` |
| `vmpgoi_maxlaundry` | `osfmk/vm/vm_pageout.c` |
| `vmtaglog` | `osfmk/vm/vm_resident.c` |
| `vps_dynamic_priority_enabled` | `osfmk/vm/vm_pageout.c` |
| `vti` | `osfmk/i386/machine_routines.c` |
| `waitq_flush_excess_threads` | `osfmk/kern/waitq.c` |
| `waitq_flush_excess_time_mt` | `osfmk/kern/waitq.c` |
| `waitq_set_unlink_batch` | `osfmk/kern/waitq.c` |
| `wfe_events_sec` | `osfmk/arm64/machine_routines.c` |
| `wfe_mode` | `osfmk/arm64/cpu.c` |
| `wfi` | `osfmk/arm64/cpu.c` |
| `workaround_41447923` | `osfmk/vm/vm_object.c` |
| `wpkernel` | `osfmk/x86_64/pmap.c` |
| `wqsize` | `osfmk/kern/waitq.c` |
| `x2apic` | `osfmk/i386/lapic_native.c` |
| `xnu_restricted` | `osfmk/arm64/sptm/pmap/pmap.c` |
| `yield` | `osfmk/i386/AT386/model_dep.c` |
| `yield_delay_us` | `osfmk/arm64/machine_routines.c`, `osfmk/i386/machine_routines.c` |
| `zc_mag_size` | `osfmk/kern/zalloc.c` |
| `zet` | `osfmk/kern/zalloc.c` |
| `zlfreq` | `osfmk/kern/zalloc.c` |
| `zlog` | `osfmk/kern/zalloc.c` |
| `zlsize` | `osfmk/kern/zalloc.c` |
| `zone_early_thres_mul` | `osfmk/kern/zalloc.c` |
| `zone_map_jetsam_limit` | `osfmk/kern/zalloc.c` |
| `zrecs` | `osfmk/kern/zalloc.c` |
| `zsize` | `osfmk/kern/zalloc.c` |
| `zzc_rate` | `osfmk/kern/zalloc.c` |

### pexpert

| Argument | Read in |
|---|---|
| `-enable_kprintf_spam` | `pexpert/arm/pe_kprintf.c` |
| `-noprogress` | `pexpert/arm/pe_init.c` |
| `-noprogressonce` | `pexpert/arm/pe_init.c` |
| `-progress` | `pexpert/arm/pe_init.c` |
| `assertions` | `pexpert/gen/pe_gen.c` |
| `cpu-factor` | `pexpert/gen/pe_gen.c` |
| `diagnostic_api` | `pexpert/gen/pe_gen.c` |
| `disable-uart-irq` | `pexpert/arm/pe_serial.c` |
| `mmio_uart` | `pexpert/i386/pe_serial.c` |
| `panic_trace` | `pexpert/arm/hwtrace/hwtrace.c` |
| `panic_trace_debug` | `pexpert/arm/hwtrace/hwtrace.c` |
| `pcie_mmio_uart` | `pexpert/i386/pe_serial.c` |
| `serial-device` | `pexpert/arm/pe_serial.c` |
| `serial-device-name` | `pexpert/arm/pe_serial.c` |
| `serialbaud` | `pexpert/i386/pe_serial.c` |
| `statistics` | `pexpert/gen/pe_gen.c` |
| `stop_clocks` | `pexpert/arm/hwtrace/hwtrace.c` |

### san

| Argument | Read in |
|---|---|
| `-ubsan_force_panic` | `san/memory/ubsan_minimal.c` |
| `kasan` | `san/memory/kasan.c` |
| `kasan.bl` | `san/memory/kasan_dynamic_denylist.c` |
| `kasan.checks` | `san/memory/kasan.c` |
| `ksancov.on_demand` | `san/coverage/kcov_ksancov.c` |
