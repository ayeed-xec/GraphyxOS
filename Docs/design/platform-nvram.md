<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Design: NVRAM, the boot waits and the clock (x86_64 and arm64)

Design date 2027-01-01. Branch `wp/platform-nvram` from `main` at `282262e1`. xnu is
`Kernel/xnu` (xnu-12377.121.6). It follows `Docs/design/w2d/design-platform-kexts.md`,
which left NVRAM out of the first boot on purpose (its 6.6 and ADR-P6). ADR-770 to ADR-773
in `Docs/DECISIONS.md` record the decisions.

## 1. What is wrong, as measured

The task said: every x86_64 boot stands still for about 30 seconds, and it is probably the
NVRAM wait. That was measured first, on `main` at `282262e1`, with a test program as the
first program (`Tests/images/nvram`) that prints the kernel's time since it started
(`mach_continuous_time`), the time of day and what the registry holds. QEMU was started
with `-rtc base=2031-03-04T05:06:07`.

| | x86_64 (q35, OVMF) | arm64 (`virt`, AAVMF) |
|---|---|---|
| Kernel's time at the first program | **31.818 s** | 6.832 s |
| Resource `IORTC` | published | published |
| Resource `IONVRAM` | **missing** | **missing** |
| Time of day against the machine clock | right (2 s after the base) | right (6 s after the base) |
| A variable set and synced | kept in memory only, sync fails | sync fails: "No _nvramController" |

What this shows:

- The wait is the one for `IONVRAM`, and only on x86_64. `bsd_init` calls
  `IOKitInitializeTime()` (`iokit/Kernel/IOStartIOKit.cpp:73-88`), which waits up to 30 s
  for the resource `IORTC` and, on x86 only, up to 30 s for `IONVRAM`. `IONVRAM` is
  published by `IOPlatformExpert::registerNVRAMController()`
  (`iokit/Kernel/IOPlatformExpert.cpp:1491-1541`), which nothing called.
- `ACPIRTC` and `PL031RTC` publish `IORTC` in time and give the right time of day. The
  clock needed no fix. The new test also sets the time and restarts; both drivers write it
  back to the device (section 7).
- arm64 spends no bounded wait at boot, but it has no variable store either: the loader
  passed a blank 8 KiB image and no driver could write it anywhere.

## 2. After the change

Same program, same machines, `Tests/boot/smoke-nvram.sh` (section 9).

| | x86_64 before | x86_64 after | arm64 before | arm64 after |
|---|---|---|---|---|
| Kernel's time at the first program, cold start | 31.818 s | **1.771 s** | 6.832 s | 6.848 s |
| The same, start after a restart | not possible | 1.810 s | not possible | 8.304 s (see below) |
| `IONVRAM` | missing | published | missing | published |
| Variables after a restart and after power off | lost | kept | lost | kept |
| Clock after `settimeofday` and a restart | not tested | goes on from the set time | not tested | goes on from the set time |

These are times under QEMU's emulation (TCG, no KVM) on a 4-core cloud machine; they
compare before and after on one machine and say nothing about real hardware. QEMU's arm64
machine does not reset the CPU's counter on a restart, so the second arm64 figure is the
kernel's time at the first program less its time at the restart, and it contains the
firmware and the loader as well.

## 3. What xnu expects

All facts are from the xnu source in the tree.

| # | Fact | Where |
|---|---|---|
| N1 | `/options` in the device tree becomes the NVRAM object. `IOPlatformExpertDevice::createNVRAM` makes a plain `IODTNVRAM` for it unless an `IODTNVRAM` is already there (`init_gIOOptionsEntry` casts what it finds). | `IOPlatformExpert.cpp:1148-1180`, `1477-1488`, `2193-2215` |
| N2 | `IODTNVRAM` has two lives. The field `x86Device` is `true` in the class and set to `false` only by `IODTNVRAM::init(old, plane)`. When it is still `true`, `IODTNVRAM::start` does nothing more: "to allow AppleEFIRuntime to proceed and take over operation". A subclass that does not call that `init` is the whole NVRAM. | `iokit/IOKit/IONVRAM.h:97`, `IONVRAM.cpp:1413-1455` |
| N3 | A kext can subclass `IODTNVRAM` but can call none of its methods: only the metaclass, constructor, destructor and vtable are exported. The subclass overrides every virtual the class declares. | `config/Unsupported.exports:43-58` |
| N4 | Without takeover, `IODTNVRAM` keeps its variables in a format handler (`IONVRAMV3Handler` or `IONVRAMCHRPHandler`) built from the image the boot loader passes as `/chosen/nvram-proxy-data`, with `nvram-bank-size`, `nvram-bank-count`, `nvram-current-bank` and `nvram-raw`. An image that is not a V3 store gives the CHRP handler. | `IONVRAM.cpp:1562-1622`, `1303-1344`; `IONVRAMV3Handler.cpp:266-372` |
| N5 | The handler writes through an `IONVRAMController`: `select(bank)`, `read`, `write(offset, bytes, length)`, `eraseBank()`, `sync()`. The V3 format appends records, marks an old record dead by clearing bits of one byte, and moves to the next bank, erased first, when one is full. This is the write pattern of NOR flash. When the store in the device is not valid, `setController` writes a fresh one (`reclaim`). | `iokit/IOKit/nvram/IONVRAMController.h`; `IONVRAMV3Handler.cpp:947-1058`, `1090-1200` |
| N6 | `IONVRAMController` is compiled and exported on arm64 only. | `iokit/conf/files.arm64:1`; `config/Private.arm64.exports:15-16` |
| N7 | x86_64: `registerNVRAMController` also publishes the platform UUID, from `/efi/platform/system-id`, or else from the NVRAM variable `platform-uuid`. | `IOPlatformExpert.cpp:1453-1475`, `2258-2300` |
| N8 | x86_64: the kernel maps the firmware's runtime regions (`efi_init`) where the loader told the firmware they would be (`SetVirtualAddressMap`, `Boot/loader/runtime.c`), and a kext calls a runtime service with `pal_efi_call_in_64bit_mode` through `gPEEFIRuntimeServices`. | `osfmk/i386/AT386/model_dep.c:417-510`; `osfmk/i386/pal_routines.c:146-187`; `config/Private.x86_64.exports:50`, `Unsupported.x86_64.exports:3` |
| N9 | arm64 xnu has no EFI support at all, and after `machine_lockdown` refuses any new executable kernel mapping. | no `efi` in `osfmk/arm64`, `pexpert/arm`; `osfmk/arm64/machine_routines.c:1953-1994` |
| C1 | The calendar is set once, in `clock_initialize_calendar`, from `PEGetUTCTimeOfDay` → the platform expert's `getUTCTimeOfDay`. Ours forwards to the `IORTC` resource. `settimeofday` goes back through `PESetUTCTimeOfDay`. | `osfmk/kern/clock.c`; `IOPlatformExpert.cpp:1407-1440`; `ACPIPlatformExpert.cpp:411-435`, `VirtBoardPlatformExpert.cpp:82-106` |

## 4. Where the variables live: the options

### 4.1 x86_64

| Option | For | Against |
|---|---|---|
| A. An `IODTNVRAM` subclass in takeover mode over the firmware's variable services (`GetVariable`, `SetVariable`, `GetNextVariableName`) | It is what xnu was written for (N2, N3) and what Intel Macs do. Variables are the firmware's own: what the firmware setup or the loader writes is what `nvram` reads. No xnu patch. | All of the `nvram` rules (names, types, who may write) are ours to write, since none of `IODTNVRAM`'s code can be called (N3). |
| B. A new format handler inside xnu that stores in EFI variables | Reuses `IODTNVRAM`'s rules. | A patch of several hundred lines to a vendored tree, in a class xnu keeps private. Not how Apple's x86 works. |
| C. The V3 image in flash with an `IONVRAMController`, as on arm64 | One design for both. | The controller class does not exist on x86 (N6). On q35 the second flash is the firmware's variable store from the first to the last byte. The firmware would not see our variables. |
| D. A driver that only publishes `IONVRAM` | Ends the wait. | Stores nothing. A workaround; refused (ADR-P6 already refused the RAM-only form). |

Chosen: A (ADR-770).

### 4.2 arm64 (the virtual board)

The board boots from UEFI firmware too, so the firmware's variable store exists. The
question is whether the kernel can use it.

| Option | For | Against |
|---|---|---|
| A. The same subclass over EFI runtime services | One driver for both architectures. | arm64 xnu has no EFI runtime (N9). It would need the firmware's code mapped executable in the kernel's address space and run at EL1 with the kernel's privileges, which xnu's arm64 design forbids after lockdown. A large patch against the grain of the kernel; Apple's arm64 has nothing like it. |
| B. Apple Silicon's way: the loader (in iBoot's place) reads the NVRAM image and passes it in `/chosen`; `IODTNVRAM` with the V3 handler holds the variables; an `IONVRAMController` driver writes the image to NOR flash | Exactly the path xnu has for arm64 (N4, N5, N6). No xnu patch. The V3 format is made for NOR flash. | The store is not the firmware's variable store: UEFI `Boot####` variables are not `nvram` variables. That is also true on a Mac with Apple silicon, where the NVRAM belongs to iBoot and the kernel. |
| C. A file or partition on the boot disk | No flash driver. | A store we invent, which depends on a disk and its driver being up; Apple has nothing like it. |

Chosen: B (ADR-771). The flash is the board's second NOR bank (QEMU `virt` `flash1`, 64 MiB at
`0x0400_0000`, CFI, Intel command set, 256 KiB erase blocks; `hw/arm/virt.c`). The firmware
keeps its variable store in the first 768 KiB of it (three blocks: store, and two for
fault-tolerant writes; edk2 `ArmVirtQemu`). The NVRAM partition is the **last two erase
blocks** of the bank, two V3 banks of 256 KiB. The firmware never writes there, and the
kernel never calls the firmware after the hand-off, so there is one writer at a time.

## 5. x86_64: `EFINVRAM`

In `Kernel/Extensions/ACPIPlatform`.

```
ACPIPlatformExpert::configure
   └─ EFINVRAM::create(/options)      before IODTPlatformExpert::configure
        init  : IOService::init(old, plane)   (not IODTNVRAM::init: takeover, N2)
                read every variable of the Apple GUID once into a dictionary
   └─ super::configure → processTopLevel → publishNVRAM finds it (N1)
   └─ registerNVRAMController(NULL)   → resource IONVRAM
```

Parts:

- `efi_variables.c` (C, no kernel headers): names and GUIDs (`GUID:name` keys, UTF-8 to
  UCS-2 and back), the type of a variable and the text form of booleans and numbers, and
  the walk over `GetNextVariableName`. It reaches the firmware through three function
  pointers, so the host suite runs it against a firmware that lies: names without an end,
  a name that repeats for ever, sizes that change between the two calls, sizes near
  2^64.
- `EFIRuntime.cpp`: the three calls through `pal_efi_call_in_64bit_mode`, one at a time
  under a mutex, with status mapped to `IOReturn`.
- `EFINVRAM.cpp`: the `IODTNVRAM` subclass. Every virtual is overridden (N3).

Rules, the same a user sees from `IODTNVRAM` on arm64 where that is possible:

- A plain name is a variable of Apple's NVRAM GUID `7C436110-AB2A-4BBB-A880-FE41995C9F82`.
  `GUID:name` names any other. Attributes written: non-volatile, boot-service and runtime
  access.
- The dictionary a client reads (`nvram -p`) is the plain names. They are read from the
  firmware once, at start; after that a read costs no firmware call, and a write goes to
  the firmware first and into the dictionary only when the firmware accepted it. A
  `GUID:name` read goes to the firmware each time.
- Types as in xnu's table (`boot-args` a string, `auto-boot?` a boolean, ...; anything
  else is data). Booleans are stored as `true`/`false`, numbers as text, strings without
  a terminator.
- Reading is open. Writing and deleting need the administrator privilege
  (`kIOClientPrivilegeAdministrator`), as `IODTNVRAM` asks; the kernel itself may always.
- `IONVRAM-DELETE-PROPERTY`, `IONVRAM-DELETEWRET-PROPERTY`, `IONVRAM-SYNCNOW-PROPERTY` and
  `IONVRAM-FORCESYNCNOW-PROPERTY` work as in `IODTNVRAM`. `sync` has nothing to do:
  `SetVariable` returns when the firmware has stored the value.
- `boot-args` longer than the kernel's boot line is refused, as in xnu.

One firmware call runs at a time (UEFI 2.10, 8.1: runtime services are not reentrant).

Limits, stated plainly:

- The firmware frees the room of replaced values only when it starts: edk2's variable
  driver does not reclaim after `ExitBootServices`. A machine that rewrites large
  variables many times in one boot gets "no space" from the firmware, which `EFINVRAM`
  passes on as an error; the room is back after a restart. The test rewrites a 3000-byte
  variable 20 times on x86_64 inside that room (100 times on arm64, where the kernel
  owns the store and moves to the other bank).
- The system partition (`IONVRAMSystemVariableList`, the `-z` flag of `nvram`), which on
  a Mac is a second GUID with its own rules for sealed systems, and entitlement checks
  beyond the administrator privilege are not done. They belong to the security work.
- The platform UUID: on x86 `registerNVRAMController` takes it from
  `/efi/platform/system-id` or the variable `platform-uuid` (N7). The loader passes no
  system-id yet, so a machine has a UUID only once that variable is set. Giving every
  machine one (from SMBIOS, as Apple's loader does) is loader work of its own.
- The cost of one write was not measured.

## 6. arm64: NVRAM in the board's flash

```
loader (Boot/loader/nvram.c, adt-arm64.c)
   FDT "cfi-flash", bank-width 4 → second unit → its last two erase blocks
   choose the bank as the kernel will: V3 signature and version, highest generation,
   the later bank on a tie
   /chosen: nvram-proxy-data (that whole bank), nvram-bank-size 0x40000,
            nvram-bank-count 2, nvram-current-bank, nvram-raw 1
   /arm-io/nvram: compatible "nvram,cfi-flash", reg = the flash unit,
            nvram-offset, nvram-size, bank-size
kernel
   IODTNVRAM + IONVRAMV3Handler      (xnu's own, unchanged)
   NORNVRAMController : IONVRAMController   (Kernel/Extensions/VirtBoardPlatform)
        matches /arm-io/nvram; the flash must answer the CFI query and have
        erase blocks of the bank's size where the banks are; then registerService(),
        which hands the controller to IODTNVRAM and publishes IONVRAM
```

- A bank is one erase block, and `nvram-raw` is 1: the V3 handler then writes as NOR
  flash wants it. It appends records into erased space, marks an old record dead by
  clearing bits of one byte in place, and when the bank is full erases the other one
  and copies the live variables there with the generation raised (N5). A power cut at
  any point leaves one whole bank.
- `cfi_flash.c` (C, no kernel headers): the CFI query, buffered program, block erase and
  unlock, the status checks, each wait bounded and backing off. It reaches the device
  through read and write function pointers; the host suite runs it against a model of an
  Intel-command-set flash that can fail every step. The flash answers the query only at
  its start, so the driver maps the whole unit and reads, programs and erases only the
  two banks.
- `NORNVRAMController`: `select` picks the bank, `read` copies from the array, `write`
  programs (NOR can only clear bits; a write that would need to set one is an error, not
  a silent miss) and reads back, `eraseBank` erases the block and checks it is blank.
- First start: the flash holds no store. The loader passes a fresh, empty V3 store, so
  xnu takes the V3 handler (N4); when the controller registers, xnu finds no store in
  the device and writes one (N5).
- The loader only reads the flash and trusts none of it. A bank with the signature but
  sizes that do not hold is passed on with the sizes mended, so its variables are not
  lost and the kernel writes a sound header at the next bank move. Flash that is not
  what `nvram.h` describes (other width, too small, not block-aligned, above RAM) is
  refused, the machine starts without a store, and the log says so.
- The `/arm-io` window now starts at the flash unit (`0x0400_0000`) instead of the
  interrupt controller (`0x0800_0000`) when the board has the flash.

## 7. The clock

`ACPIRTC` (CMOS, century byte from the FADT) and `PL031RTC` publish `IORTC`, and both
platform experts forward the time of day (C1). Measured (section 1), both were right
already. The boot test now holds them to it: QEMU starts with a fixed `-rtc base=`, the
kernel's time must be within 15 minutes after it; the program sets the time to
2000000000 and restarts, and the next start must go on from there, which it can only do
from the device. The power-off run uses another base, so a time that came from anywhere
but the machine clock fails.

## 8. Tests

- `Tests/host/efi-variables`: the C part of `EFINVRAM` against a firmware that lies
  (names without an end, a name that repeats for ever, sizes that change between two
  calls, sizes near 2^64). 100 checks.
- `Tests/host/cfi-flash`: the flash code against a flash model that can fail every
  step. 56 checks.
- `Tests/boot/nvram-store.sh`: the loader's choice and copy of the bank, with hostile
  images. 39 checks.
- `Tests/boot/fdt-adt.sh`: where the banks are, the device-tree nodes, and flash the
  loader must refuse.
- `Tests/boot/smoke-nvram.sh [x86_64|arm64]`: three starts of one machine with the same
  flash file. `Tests/images/nvram` is the first program; it speaks the I/O Kit MIG calls
  `nvram` uses. Start 1: clock, the two resources, variables of each type, a large one,
  a GUID-named one, a wrong type refused, a delete, a forced sync, `settimeofday`,
  restart. Start 2: everything kept, the clock went on, the large variable rewritten
  many times, changes. Start 3, after power off: the final state. The script also fails
  on a first program later than 25 s after the kernel and on any log line about waiting.
- `Boot/run-xnu.sh` and `Boot/run-xnu-arm64.sh` gained `--vars FILE` (the machine's
  variable flash, kept between runs) and `--restarts` (let the machine restart).

On `main` the boot test fails on both architectures: `IONVRAM` missing, the sync
refused, and on x86_64 the 31.8 s.
