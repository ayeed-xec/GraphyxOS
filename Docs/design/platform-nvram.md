<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Design: NVRAM, the boot waits and the clock (x86_64 and arm64)

Design date 2027-01-01. Branch `wp/platform-nvram` from `main` at `282262e1`. xnu is
`Kernel/xnu` (xnu-12377.121.6). It follows `Docs/design/w2d/design-platform-kexts.md`,
which left NVRAM out of the first boot on purpose (its 6.6 and ADR-P6). ADR-770 to ADR-778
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
  UCS-2 and back), the type of a variable and the text form of booleans and numbers, the
  walk over `GetNextVariableName`, and the room a program's write must leave (5.3). It
  reaches the firmware through function pointers, so the host suite runs it against a
  firmware that lies: names without an end, a name that repeats for ever, sizes that
  change between the two calls, sizes near 2^64.
- `nvram_rules.c` (C, no kernel headers): who may read, write and delete what (5.2).
- `EFIRuntime.cpp`: `GetVariable`, `GetNextVariableName`, `SetVariable` and
  `QueryVariableInfo` through `pal_efi_call_in_64bit_mode`, with status mapped to
  `IOReturn`.
- `EFINVRAM.cpp`: the `IODTNVRAM` subclass. Every virtual is overridden (N3).

Rules, the same a user sees from `IODTNVRAM` on arm64 where that is possible:

- A plain name is a variable of Apple's NVRAM GUID `7C436110-AB2A-4BBB-A880-FE41995C9F82`.
  `GUID:name` names any other. Attributes written: non-volatile, boot-service and runtime
  access.
- The dictionary a client reads (`nvram -p`) is the plain names. They are read from the
  firmware once, at start; after that a read costs no firmware call, and a write goes to
  the firmware first and into the dictionary only when the firmware accepted it. A
  `GUID:name` read goes to the firmware each time and nothing of it is kept: the value
  is the caller's own object. So `copyProperty` answers for every variable, and
  `getProperty`, which hands out a pointer without a reference, only for the plain
  names the dictionary holds; that pointer is good until the variable is next written,
  as with any registry property. (The first version kept each `GUID:name` value read
  under the key as the caller spelled it. That grew without bound and a second read
  released the object a first reader might still use. It is gone.)
- The walk at start steps over a name too long to show (256 UCS-2 units or more, up to
  32768) and goes on behind it; it used to end there. The log says how many.
- Types as in xnu's table (`boot-args` a string, `auto-boot?` a boolean, ...; anything
  else is data). Booleans are stored as `true`/`false`, numbers as text, strings without
  a terminator.
- Who may do what: xnu's rules, 5.2.
- `IONVRAM-DELETE-PROPERTY`, `IONVRAM-DELETEWRET-PROPERTY`, `IONVRAM-SYNCNOW-PROPERTY` and
  `IONVRAM-FORCESYNCNOW-PROPERTY` work as in `IODTNVRAM`. `sync` has nothing to do:
  `SetVariable` returns when the firmware has stored the value.
- `boot-args` longer than the kernel's boot line is refused, as in xnu.

One firmware call runs at a time (UEFI 2.10, 8.1: runtime services are not reentrant).

### 5.1 The firmware's runtime pages (loader)

xnu maps each runtime region of the firmware's memory map by its type (`efi_init`,
`osfmk/i386/AT386/model_dep.c`): `EfiRuntimeServicesCode` readable and executable, every
other runtime region readable and writable, and the kernel runs with write protection
on. Firmware built from edk2 reports its runtime images, code and data sections
together, as code. Measured on the firmware CI boots (OVMF 2024.02, `LOADER rt` and
`LOADER mat` lines of the serial log):

| Source | Region | Pages | Says |
|---|---|---:|---|
| memory map | `0x7f9ed000`, type 5 (code) | 0x100 | the one runtime code region |
| attributes table | `0x7f9ed000` | 0xd8 | neither read-only nor no-execute (no image there) |
| attributes table | `0x7fac5000`..`0x7faed000`, 20 entries | 0x28 | alternating no-execute (headers, data) and read-only (code) |

So of the 0x100 pages the kernel used to map read-and-execute, 0x11 are code and 0xef
are not, and a runtime service that stored into one of its own variables would have
taken a write fault in the kernel. That no fault was seen in the first version's runs
(several hundred variable calls) only says that the calls used there keep their state
in pool memory, which is runtime data. Not verified: which firmware calls do write
their image's data. Nothing promised it.

The loader now makes the map right before the kernel sees it (`runtime_split`,
`Boot/loader/runtime.c`, ADR-775). It reads the firmware's `EFI_MEMORY_ATTRIBUTES_TABLE`
and rewrites each runtime code descriptor into pieces: a piece the table calls
read-only and does not forbid executing stays code; every other piece becomes runtime
data (written, never executed). That is the kernel's own rule, no page both written and
executed. On the measured firmware the one region becomes 21 descriptors (0x11 code
pages, 0xef data pages). `SetVirtualAddressMap` gets the map as the firmware gave it;
the split is done after it and keeps each piece's virtual address in step.

When the firmware has no such table, the table does not read as one, or a page of a code
region is not in it, the loader cannot know what is safe. It then says so on the
console (`LOADER WARN runtime services withheld ...`) and hands the kernel a system
table without runtime services. There is no xnu patch.

Such a machine still has an NVRAM object, and no wait (ADR-778, decided by the user).
`EFINVRAM` then runs over a store in memory (`efi_memory_store.c`, plain C, the same
four calls the firmware would answer, so all the code above it is the same): programs
read and set variables, the rules of 5.2 hold including the guard on `boot-args` and
the csr variables, and `IONVRAM` is published. It does not pretend to be more. The log
says "NVRAM variables are kept in memory and lost at the next restart", and `/options`
answers true for the property `IONVRAMVolatile`, which a store that keeps its values
does not have.

`efi-runtime=0` in the boot arguments asks the loader for the same thing on any
firmware: the firmware is not called once the kernel runs. The boot test uses it.

Measured on the CI firmware with `efi-runtime=0`: before this store the first program
started 31.8 s after the kernel (the `IONVRAM` wait, sat out) and xnu's own object held
`/options` with no guard on `boot-args`; with it, 2.6 s, 57 checks of the rules pass,
and the next start finds none of the variables.

Not done: a store that lasts for such firmware. It would need a device of its own.

### 5.2 Who may do what

The rules are xnu's (`IONVRAM.cpp`: `gVariablePermissions`, `gVariableEntitlements`, the
system variable list, `verifyPermission`, `handleSpecialVariables`). They are private to
that file and `EFINVRAM` replaces `IODTNVRAM` as a whole, so `nvram_rules.c` writes them
out again: the tables entry for entry as an x86_64 build has them, the decision step for
step (ADR-776). `Tests/host/nvram-rules` reads xnu's tables from its source and fails
when one entry differs, so the two cannot drift apart.

What that gives, the same on both architectures:

- A name without an entry is read by anyone and changed by an administrator
  (`kIOClientPrivilegeAdministrator`) or a holder of the NVRAM write entitlement.
- Listed names follow their entry: root-required names are not shown to other users,
  kernel-only names and everything starting `krn.` are the kernel's alone, `boot-image`
  is written by any program, never-delete names are never deleted, reset-only names go
  only with a reset.
- A variable with its own entitlement (the Find My and wireless network entries, ...)
  is closed without it for the operations its entry names, to root as well.
- The GUID of system variables names the same variables as Apple's NVRAM GUID, as on
  every machine without a system partition, and the stricter rules for it apply.
- Setting `ResetNVRam` or `ObliterateNVRam` makes no variable: it clears the variables
  of Apple's GUID the caller may clear that way. The firmware's own variables and other
  vendors' are never cleared by it.

One rule is added to xnu's. `csr-active-config`, `csr-data` and `boot-args` are changed
only by the kernel, or by an administrator on a machine whose configuration allows it
(`csr_check(CSR_ALLOW_UNRESTRICTED_NVRAM)`). On a Mac that guard is in Apple's own
NVRAM driver, which is not published; the three names are our reading of what it has to
cover, and the list is one line to extend.

The entitlement paths run in the guest as well. The test image holds the test program
a second time as `/bin/entitled`, signed with the NVRAM read and write entitlements
and the Find My one. Run as an ordinary user it changes an unlisted variable, reads a
root-required one, and sets and reads the Find My variable; kernel-only names stay
closed to it, and on x86_64 `boot-args` too. Root without the entitlement can neither
set nor delete the Find My variable. The other per-variable entitlements and the three
system ones are covered by the host suite only.

### 5.3 Room for the kernel's own variables

A program could write the firmware's store full and leave the kernel unable to store
its own variables (the sleep image's keys go in pieces of about 1.9 KiB). A write that
does not come from the kernel therefore has to leave a reserve free: the smaller of
16 KiB and an eighth of the store, by `QueryVariableInfo`. Below that the program gets
"no space" and the firmware is not called. Deleting always works. Firmware without
`QueryVariableInfo`, or one that cannot answer, holds nothing back and its own refusal
is the only limit.

A replace is counted at its full size, also when the variable already holds a value of
that size. The firmware writes a new record and marks the old one dead, and after
`ExitBootServices` edk2 neither reclaims dead records nor leaves them out of what
`QueryVariableInfo` reports. Measured on the boot tests' firmware: each replace of one
3000-byte variable took 3080 bytes off the remaining room and none came back, and a
delete gives nothing back either. Counting only the growth would let a program replace
one variable until the reserve is gone. On firmware that does reclaim while running the
rule refuses a little early near the reserve, which costs a program an error and the
kernel nothing.

Known gaps, stated plainly:

- The firmware frees the room of replaced values only when it starts: edk2's variable
  driver does not reclaim after `ExitBootServices`. A machine that rewrites large
  variables many times in one boot gets "no space" from the firmware, which `EFINVRAM`
  passes on as an error; the room is back after a restart. The test rewrites a 3000-byte
  variable 20 times on x86_64 inside that room (100 times on arm64, where the kernel
  owns the store and moves to the other bank).
- There is no system partition and no separate store for system variables (5.2):
  system variables live beside the common ones, and `nvram -z` acts on the same store.
- x86_64 firmware without usable runtime services gets the memory-only store (5.1):
  variables do not last over a restart there. A lasting store for such machines (a file
  the loader reads and the system writes) is not designed.
- No panic log is kept in NVRAM on x86_64: `savePanicInfo` stores nothing. A panic's
  record needs a write path that works with the machine stopped, which the firmware's
  services are not.
- A firmware call that never returns hangs every caller behind it: the calls run under
  one lock and the kernel cannot take a runtime service back. Nothing bounds it.
- xnu's own debug logging of NVRAM (development kernels) prints variable names.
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
  and copies the live variables there with the generation raised (N5).
- Power cuts. xnu hands the controller the new bank as one write from offset 0, header
  first. Programmed in that order, a cut would leave a sound header with the higher
  generation over half-written variables, and the next start would choose it. The
  controller therefore programs everything behind the first word of the bank, and the
  first word, which holds the store's signature, last (`nvram_flash_write`, ADR-774). A
  bank without the signature is not a store, so until the very last program the old
  bank is the one chosen. Erasing goes the same way round: the first word is programmed
  to zero before the block is erased, so a half-erased bank is never taken for a store.
  The host suite cuts the power after every single step of a bank move, programs and
  erase pieces alike, and each time the loader's choice has to be the whole old set or
  the whole new one.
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
  lost and the kernel writes a sound header at the next bank move. The records are
  walked as well: from the first one that does not hold (no start mark, a length past
  the bank, a name without its end, bytes behind the last record that are not erased)
  the copy the kernel gets is erased flash, and the log gives the offset (`cut=`). The
  kernel reads names as C strings, so a name without an end at the end of the bank
  would otherwise be read past the bank. Flash that is not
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
  (names without an end, a name that repeats for ever, names too long, sizes that change
  between two calls, sizes near 2^64), the reserve against a store that fills up, and
  the memory store. 135 checks.
- `Tests/host/nvram-rules`: the access rules against xnu's tables read from its source,
  and the decision for each kind of caller. 86 checks.
- `Tests/host/cfi-flash`: the flash code against a flash model that can fail every
  step, and a bank move with the power cut after every step. 59 checks.
- `Tests/boot/nvram-store.sh`: the loader's choice and copy of the bank, with hostile
  images and records, checked against what the kernel's reader would touch. 52 checks.
- `Tests/boot/handoff-units.sh`: the split of the runtime regions, with the measured
  table and hostile ones (entries that overlap, wrap, are not whole pages, 2^32-1
  entries, a map buffer one descriptor short).
- `Tests/boot/fdt-adt.sh`: where the banks are, the device-tree nodes, and flash the
  loader must refuse.
- `Tests/boot/smoke-nvram.sh [x86_64|arm64]`: three starts of one machine with the same
  flash file. `Tests/images/nvram` is the first program; it speaks the I/O Kit MIG calls
  `nvram` uses. Start 1: clock, the two resources; the access rules from a program that
  is not root and from root (xnu's own test names, so arm64 runs the same checks against
  xnu's code and x86_64 against ours), and from `/bin/entitled`, an ordinary user's
  program that holds entitlements (5.2); obliterate and reset; four programs setting
  variables at once; variables of each type, a large one, a GUID-named one, a wrong
  type refused, a delete, a forced sync; on x86_64 the store written until the reserve
  refuses; `settimeofday`, restart. Start 2: everything kept, the clock went on, the
  large variable rewritten many times, changes. Start 3, after power off: the final
  state. The script also fails on a first program later than 25 s after the kernel and
  on any log line about waiting. On x86_64 two more starts follow with
  `efi-runtime=0`: NVRAM without the firmware (no wait, the rules, the volatile
  property), and a start after it that must find nothing kept. `BOOT_CPUS` sets the
  number of processors; CI runs x86_64 with two.
- `Boot/run-xnu.sh` and `Boot/run-xnu-arm64.sh` gained `--vars FILE` (the machine's
  variable flash, kept between runs) and `--may-restart` (let the machine restart).

On `main` the boot test fails on both architectures: `IONVRAM` missing, the sync
refused, and on x86_64 the 31.8 s.
