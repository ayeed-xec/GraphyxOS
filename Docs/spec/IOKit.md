<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit.framework: finding hardware and talking to it

`IOKit.framework` is the library with which a program finds a device in the kernel's registry, reads its
properties, opens its driver, calls it, shares memory with it and hears when it comes and goes. On top
of that it has the client side of power management, of input devices and of a dozen driver families.
This spec says what Apple's published source covers, what macOS 26.5 has beyond it, what we build and
in which order, and how each part is tested. It also covers the programs that come with the
framework (`ioreg`, `pmset`, `caffeinate`) and the power service, `powerd`.

**Status: design, nothing built.** The decisions are ADR-1270 to ADR-1285. Progress is in
[iokit-progress.md](iokit-progress.md).

## Sources

| Id | Source |
|---|---|
| T | this tree, by file. `Frameworks/IOKitUser` is IOKitUser-100231.120.3, which Apple's list of the sources of macOS 26.5 names (`distribution-macOS`, tag `macos-265`, `release.json`) |
| K | `Kernel/xnu` of this tree: `iokit/Kernel/IOUserClient.cpp`, `osfmk/device/device.defs`, `libkern/c++/OSSerialize*.cpp` |
| A1 | IOKitTools-125, github.com/apple-oss-distributions/IOKitTools, named by the same list |
| A2 | PowerManagement-1846.120.8.0.1, same place and same list |
| A3 | IOHIDFamily-2238.120.5, directory `IOHIDLib`, same place and same list; the kernel part is already `Kernel/Extensions/IOHIDFamily` |
| A4 | IOSerialFamily-93, github.com/apple-oss-distributions/IOSerialFamily. Apple's list for 26.5 does **not** name this project: it is the last one published |
| D1 | Apple's public documentation: I/O Kit Fundamentals, Accessing Hardware From Applications, HID Class Device Interface Guide, the reference of `IOKit.framework` |
| C1 | `Docs/spec/census`: Keynote, Gemini and Firefox |
| P | probes R560 to R579 below; **not written, not run yet** |
| M | measured for this design by compiling the published files against our headers with clang, syntax only, x86_64. Not a build and not a test |

A statement marked `pending-probe` is not known. Nothing is built on a guess of it.

## What macOS has

1. Install name `/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit`, current version 275.0.0,
   compatibility version 1.0.0 (T, target `IOKit` of `IOKitUser.xcodeproj`). That the shipped library
   has the same numbers is pending-probe R560.
2. It is one library for all subprojects. A program that links it gets the core, power, HID, graphics
   and the kernel extension functions together (T, same target: 110 source files).
3. The kernel side is one MIG interface, `osfmk/device/device.defs`, subsystem 2800, on the host's main
   I/O port (K). A program gets the port with `host_get_io_main`; `kIOMainPortDefault`, which is 0, makes
   the library do that.
4. Properties cross in one of two forms, chosen by the caller: the binary form of `OSSerializeBinary`
   and the XML form of `OSSerialize` (K). The library asks for the binary form and reads both (T).
5. A notification is a Mach message to a port of the program, with an `OSNotificationHeader64` and a
   type: matched, terminated, interest, or the completion of an asynchronous call (K).

## What the published source covers

`Frameworks/IOKitUser` holds 310 source, header and interface files. 44 of them are empty: Apple keeps
the name and removes the text. The table counts the 110 sources of the macOS target.

| Part | Files | State of the source |
|---|---|---|
| Core | `IOKitLib.c`, `IOCFSerialize.c`, `IOCFUnserialize.yacc`, `IOCFURLAccess.c`, `IOCFPlugIn.c`, `IODataQueueClient.c`, `IOCircularDataQueue.c`, `IOMIGMachPort.c`, `IOPlatformSupport.c` | complete. `IOKitLib.c` lacks one function of ours, `xpc_dictionary_dup_fd` in libxpc (M) |
| Power | `pwr_mgt.subproj` (7 files), `ps.subproj` (4) | complete, needs private interfaces of CoreFoundation, libxpc and energytrace (M) |
| HID devices | `IOHIDDevice`, `IOHIDManager`, `IOHIDElement`, `IOHIDQueue`, `IOHIDTransaction`, `IOHIDValue`, `IOHIDUserDevice` and their Objective-C bases | complete, needs headers from A3 and some closed parts removed (M) |
| HID event system | `IOHIDEvent*`, `IOHIDEventSystem*`, `IOHIDService*`, `IOHIDSession*`, `IOHIDNotification*` | **empty**, 40 files |
| HID system | `hidsystem.subproj`: `IOHIDLib.c`, `event_status_driver.c` | complete, but parts call the event system |
| USB, network, audio, graphics, display ports | `usb.subproj`, `network.subproj`, `audio.subproj`, `graphics.subproj`, `display_port.subproj`, `displayutils.subproj` | complete for what is public; of `IOUserEthernetController.c`, the `IOAV*` and the `IODP*` files only the licence notice is published |
| Kernel extensions | `kext.subproj`: `OSKext.c`, `KextManager.c`, `fat_util.c`, `macho_util.c`, `misc_util.c` and others | complete. `kernelmanagement_shims.c` forwards to a closed framework |
| Old Mach-O linker for extensions | `Kernel/xnu/libkern/kxld` | complete; needed by `OSKext.c` only for kernels that do not link extensions themselves |

The plug-in for HID devices, `IOHIDLib.plugin`, is not in this source. Apple publishes it in A3. The
plug-ins of USB (`IOUSBLib.bundle`), SCSI and FireWire come with their families.

## What macOS 26.5 exports beyond it

Apple publishes no list of exports. Two things are known without a Mac: names that a public header
declares and the source does not define (M), and names that programs bind (C1).

| Names | Declared where | What we do |
|---|---|---|
| `IOHIDEventSystemClientCreateSimpleClient`, `…CopyProperty`, `…SetProperty`, `…CopyServices`, `…GetTypeID` | public: `IOKit/hidsystem/IOHIDEventSystemClient.h` | our own code in phase 4, from the header and the documentation, over the registry (ADR-1278) |
| `IOHIDServiceClientCopyProperty`, `…SetProperty`, `…ConformsTo`, `…GetRegistryID` | public: `IOKit/hidsystem/IOHIDServiceClient.h` | the same |
| `IOHIDEventCreate…`, `IOHIDEventGet…`, `IOHIDEventSystem…` and the other private event functions | not public | absent. Nothing in the census binds them; the window server reads events from the kernel (ADR-622) |
| `IOEthernetController…` | private header | absent |
| `IOAV…`, `IODP…` | private headers | absent |

Names beyond those are found by comparing our list with the SDK's on a Mac (R560, by the check of
ADR-13: names only). Each name that turns up is then built from a permitted source, or recorded in
`Docs/spec/IOKit-exports.md` as absent with the reason. **A function that is absent has no symbol.**
There is no function that returns an error because we did not write it (ADR-1271).

Programs bind these, and each gets a test (C1):

| Program | Names |
|---|---|
| Keynote | `IOPMAssertionCreateWithProperties`, `IOPMAssertionRelease` |
| Gemini | `IOServiceMatching`, `IOServiceGetMatchingService`, `IOServiceClose`, `IORegistryEntryCreateCFProperty`, `IOObjectRelease`, `IONotificationPortSetDispatchQueue`, `IONotificationPortDestroy`, `kIOMainPortDefault`, `IORegisterForSystemPower`, `IODeregisterForSystemPower`, `IOAllowPowerChange`, `IOHIDManagerCreate`, `IOHIDManagerSetDeviceMatching`, `IOHIDManagerCopyDevices`, `IOHIDDeviceGetProperty`, `IOHIDDeviceCopyMatchingElements` |
| Firefox | `IOPMAssertionCreateWithName`, `IOPMAssertionRelease`, `IOPSNotificationCreateRunLoopSource`, `IODeregisterForSystemPower` |

## Licences

Every file was read by a script that looks for licence notices, and the rest by hand.

| Source | Files | Licence | Use |
|---|---|---|---|
| `Frameworks/IOKitUser` | 186 | APSL 2.0 notice | yes |
| | 18 | APSL 2.0 with the "operating system reference" notice | yes: the notice all of xnu carries (3502 files), accepted with the kernel |
| | 61, of them 20 in test directories | no notice; the project's `APPLE_LICENSE` at the root is APSL 2.0 (ADR-620) | yes, except tests we do not need |
| | 1 | copyright line only, same root licence | yes |
| | 44 | empty | nothing to use |
| | `IOCFUnserialize.tab.c` | GPL text from bison's skeleton | **no**. It is not in the tree. We generate the parser from the APSL `.yacc` file with byacc at build time |
| `Kernel/xnu/libkern/kxld` | 41 | APSL 2.0, with xnu | yes |
| A1, IOKitTools | 6 | APSL 2.0, root licence | yes: `ioreg`, `ioalloccount`, `ioclasscount` |
| A2, PowerManagement | 184 | 93 with an APSL 2.0 notice, 79 without a notice or with a copyright line only under the APSL 2.0 root licence, 12 empty | yes: `pmconfigd`, `pmset`, `caffeinate`, `common`. Not `AppleSmartBatteryManager` (a driver for hardware of Apple) |
| A3, `IOHIDLib` only | 20 | 18 APSL 2.0 notice, 2 under the APSL 2.0 root licence | yes |
| A3, the rest | | 12 files say "confidential" although they are published | not used, not vendored |
| A4, `IOSerialFamily` | headers | APSL 2.0, to be read file by file when it is vendored | `IOSerialKeys.h`, `ioss.h` |

No file is GPL or LGPL. Nothing comes from a closed part of macOS or from its SDK.

## What we build

### The library

One component, `IOKit`, builds the framework from Apple's files, file by file, with Apple's flags
from the Xcode project (`-DIOKIT -D__MigTypeCheck=1 -ObjC` and the rest). `Manifests/IOKit/sources.md`
lists each of the 110 files as in, patched or out, with the reason. Changes are patches in
`Manifests/IOKitUser/patches`; the vendored tree stays as Apple published it.

Generated at build time, from sources in the tree:

- `iokitmig64.c` from xnu's `device.defs` by our `mig`, for each architecture;
- `IOCFUnserialize.tab.c` from `IOCFUnserialize.yacc` by byacc;
- `powermanagement` client code from `powermanagement.defs`, and `kextmanager_mig` client code.

The library links CoreFoundation, libobjc, Foundation (for the HID bases), zlib and libSystem. It opens
SystemConfiguration when first needed, as Apple's source does (`IOSystemConfiguration.c`), because
SystemConfiguration links IOKit. Parts that depend on libraries we do not have are removed by a patch
that removes the use, not by an empty replacement library:

| Closed thing | Used for | What the patch does |
|---|---|---|
| DiagnosticMessagesClient, CoreAnalytics, HIDAnalytics | usage statistics to Apple | removes the reports. No caller sees a difference |
| energytrace | a trace of sleep assertions | removes the trace |
| KernelManagement | passes kext requests to `kernelmanagerd` | replaced in phase 6 by our client of our own service |
| TCC | asks the user before a program reads the keyboard | none: the code loads it at run time and handles its absence; see phase 4 |
| `libioav`, `libiodp` | display ports | the files are out |

### Headers

Programs include headers of the driver families from `IOKit.framework`: `IOKit/network`, `IOKit/storage`,
`IOKit/serial`, `IOKit/usb`, `IOKit/hid`, `IOKit/graphics`. Each family gets a header component like
`IOUSBFamily-headers` (ADR-96), and the framework's directory is the union of them. Two components that
bring the same file are an error of the build, so one file has one owner.

### Order

| Step | What | Depends on |
|---|---|---|
| 1a | the core: registry, properties, matching, calls, memory, notifications, data queues, family headers | CoreFoundation, libxpc |
| 1b | a test driver, boot tests on both architectures, the circular data queue | 1a |
| 2 | `ioreg`, `ioalloccount`, `ioclasscount`; then `iostat`, `zprint`, `nvram`, `iosim`, `shutdown`, `reboot`, `edt_fstab` | 1a |
| 3a | power sources, assertions, sleep and wake clients | 1a; the thermal and battery warnings answer once SystemConfiguration exists |
| 3b | `powerd`, then `pmset` and `caffeinate` | 3a |
| 4 | the plug-in loader, HID manager and devices, `IOHIDLib.plugin` | 1a, and the parts of `OSKext.c` that find a bundle |
| 5 | USB, storage, network, serial, graphics, audio | 1a, the families' drivers |
| 6 | `KextManager`, `OSKext` | 1a, `kernelmanagerd` |
| 7 | speed, and the fuzzing of every reader | grows with each step |

Each step ships in the library as soon as it works. A part that is not there yet is not exported.

SystemConfiguration needs step 1a for its network interfaces, so 1a comes first and alone.

## Behaviour that matters

### Objects and references

1. Every `io_object_t` is a Mach send right. The caller releases what a function gives it. The
   matching functions take over one reference of the dictionary, also when they fail (D1, T).
2. An iterator becomes invalid when the registry changes under it. `IOIteratorIsValid` says so and the
   caller resets it (D1).
3. A notification is armed only when the iterator has been emptied once (D1). A test arrives at this by
   not emptying it.

### What a driver or another program can send

These readers take data that this program did not make. They follow ADR-1116: limits before memory is
taken, no trust in a length or an index, and a fuzz target.

| Reader | Data from |
|---|---|
| `IOCFUnserializeBinary` | the kernel, and files and messages that hold that form |
| `IOCFUnserialize` (XML) | the same |
| `IODispatchCalloutFromMessage` | whoever can send to the notification port |
| `IODataQueue…`, `IOCircularDataQueue…` | memory that a driver writes at the same time |
| `_IOReadBytesFromFile`, `IOCFURLAccess` | files |
| HID report and element parsing in the plug-in | a device |
| `OSKext…`, `fat_util`, `macho_util`, kxld | bundles and Mach-O files |
| MIG and XPC requests to `powerd` | any program |
| power source dictionaries | `powerd`, and a program that makes a source |

Rules for all of them:

- A count, depth or length has a limit that is written beside the code, and the limit is above anything
  the kernel's own serialiser produces.
- Shared memory is read once into a local variable, checked, and then used.
- What does not parse gives the documented error. No partial object leaves the function.

Errors found in Apple's files are fixed by patches with a test for each. The list of patches is in
`Manifests/IOKit/sources.md`.

### Calls and entitlements

The framework decides nothing about permission. The kernel checks a program when it opens a driver, and
ADR-625 lists which HID doors are closed. The library passes the kernel's answer through unchanged:
`kIOReturnNotPermitted`, `kIOReturnNotPrivileged`. Services (`powerd`, `kernelmanagerd`) identify a
client by the audit token of the message, never by something the client says.

## Phase 3: power

### What is there

The kernel has Apple's power management (`IOServicePM`, `IOPMrootDomain`) whole (K). It sends the sleep
and wake messages and offers them through the root domain's user client. What is missing is under it: no
platform driver of ours can put the machine to sleep, and nothing publishes a battery.

| Missing in the kernel | Where it belongs | Without it |
|---|---|---|
| Sleep state S3 or S0 idle on a PC: `_S3`, `_S4` and `_PTS` objects of ACPI, which need an AML interpreter | `ACPIPlatform` | Once the system has said that it has started, the root domain takes a request to sleep and tells the programs, which `smoke-iokit` tests. No machine has gone to sleep and come back |
| Battery and power adapter: `_BST`, `_BIF`, `_PSR` | a driver over `ACPIPlatform` that publishes `IOPMPowerSource` | `IOPSCopyPowerSourcesInfo` says AC power and no battery, which is the truth on a desktop |
| Lid and power button events | `ACPIPlatform` | no clamshell sleep |
| Sleep on arm64 (`VirtBoard`): PSCI `SYSTEM_SUSPEND` | `VirtBoardPlatform` | the same |

Until a driver can do that, it has to say so: the root domain asks the platform with the function
`IOPMSetSleepSupported`, and an error for an answer makes it refuse every sleep. Today no driver of ours
knows the function, which the root domain takes for a yes. Nothing sets "System Boot Complete" yet, and
before that the kernel never sleeps, so no machine is lost by it now.

Phase 3 writes this out as a request for the owners of those drivers. It does not write the drivers.

### powerd

`powerd` is Apple's `pmconfigd` from A2, patched (ADR-1276). Its clients speak MIG
(`com.apple.PowerManagement.control`, subsystem 73000) and XPC (`com.apple.iokit.powerdxpc`), and both
client sides are in the published IOKit source, so the same service on the other end is the only way
for the wire to be right.

| Part of `pmconfigd` | Use |
|---|---|
| `pmconfigd.m`, `PMAssertions.c`, `PMAssertionLog.c`, `PMConnection.m`, `PMSettings.m`, `PMStore.c`, `PMSystemEvents.c`, `PMDisplay.m`, `SystemLoad.c`, `PrivateLib.m`, `AutoWakeScheduler.c`, `RepeatingAutoWake.c`, `TTYKeepAwake.c`, `BatteryTimeRemaining.m`, `UPSLowPower.c`, `StandbyTimer.c`, `HIDEventWatcher.c`, `Platform.c` | yes, without calls to closed frameworks |
| `PMExtendedBattery*`, `PMPowerMode*`, smart power nap, charge control, battery health, statistics, hang reports, `ExternalMedia.c` | no: closed frameworks and hardware of Apple; the last one waits for DiskArbitration |

`Manifests/PowerManagement/sources.md` has the whole list.

What `powerd` does less well until another service is there:

| Missing | Effect |
|---|---|
| `notifyd` | programs are not told of a change of power source, and `powerd` is not told of new settings before it starts again |
| `configd` | `pmset -g` has no settings in use to print, and the times to wake are not kept |
| Security.framework | every request that needs an entitlement is refused |
| a platform driver that sleeps | assertions are kept and reported, and there is no sleep for them to prevent |

Who may ask what:

- Any program may hold an assertion for itself and read power sources and settings.
- Changing settings needs root. `pmset` is run with `sudo`.
- Releasing or changing an assertion needs the process that made it. The process is the one of the audit
  token.
- Assertions of a process end when it ends; `powerd` watches it. The number for each process has a limit.
- The sources that power the machine come from root. Any program may tell of an accessory (ADR-1289).
- A connection for sleep notifications is released by the process that created it (ADR-1291).

The types of the values in a request are checked where it comes in (ADR-1288).

`powerd` is started by launchd on demand of its Mach service and at boot. Preferences are written in the
format of `com.apple.PowerManagement.plist`, through CFPreferences, as the client side does.

## Phase 4: input devices

`IOHIDDevice` loads a plug-in by the matching of the device (`IOCFPlugInTypes`) and calls the driver
through it. We vendor the plug-in from A3 at the version of our kernel driver, so both sides of the user
client agree. The kernel drivers belong to another session and are not changed.

`IOHIDManager` has one closed part, the store that keeps device properties between runs
(`IOHIDManagerPersistentProperties`). The option for it is public, so phase 4 writes the store from the
description in `IOHIDManager.h`, over CFPreferences.

**Security.** On macOS a program that opens a keyboard is asked about by TCC ("Input Monitoring"). We have
no such service. ADR-625 already has the kernel refuse a program that lacks the right, and the library
does not open a second way. Apple's code loads TCC when it is first needed. Where it cannot be loaded,
`IOHIDCheckAccess` answers `kIOHIDAccessTypeUnknown` and `IOHIDRequestAccess` answers false; that code stays as it is.
Nothing is granted because a service is missing (ADR-1279).

## Phase 5: families

| Family | Interface | Driver in the tree | Test |
|---|---|---|---|
| Storage | `IOMedia` properties, `IOKit/storage` keys, `IOBSDNameMatching` | IOStorageFamily, NVMe | find the boot disk by its BSD name, read its size |
| Network | `IONetworkOpen` and the rest of `IONetworkLib`, `kIOMACAddress` | IONetworkingFamily, IO82574L | find the card, compare the address with `ifconfig` |
| Graphics | `IOFramebuffer` calls, `IODisplay…`, `IOAccelSurfaceControl` without the constants Apple does not publish | IOGraphicsFamily, GOPFramebuffer, VirtIOGPU | read the modes of the display |
| USB | `IOUSBLib` plug-in (`IOUSBDeviceInterface`, `IOUSBInterfaceInterface`) | our xHCI driver, in work elsewhere. The plug-in's source is in IOUSBFamily-560, which is older than 26.5 | read the descriptor of a device of QEMU |
| Serial | keys and matching; the port itself is a `/dev/cu.*` file | none: no driver publishes `IOSerialBSDClient` | matching finds nothing and says so; the rest waits for a driver |
| Audio | `IOAudioLib.c` | the audio work | builds; the audio work tests it |

`IOCFPlugIn` is tested with a plug-in of our own for the test driver, which covers matching by probe
score, loading, reference counts and unloading.

## Phase 6: driver extensions

`KextManager…` and `OSKext…` are functions of the library; the decisions are made by the service
and the kernel. On macOS loading needs root and the entitlement, a valid signature, and the approval of
the user; the kernel takes requests only from the one trusted service. Ours is `kernelmanagerd`
(`Services/kernelmanagerd`). The library sends it the request and reports its answer.

- `KextManagerCopyLoadedKextInfo` reads the kernel's list and needs no right. Load addresses are hidden
  from it by the kernel.
- `KextManagerLoadKextWithIdentifier` and `…WithURL` need root (D1).
- Changes of the service are agreed with its owner first. Where it lacks a request, the progress file says so.

## Phase 7: speed

Measured in the running system with the test driver, each as a median of many runs, and written into the
progress file with the machine:

| Measure | Goal |
|---|---|
| `IOServiceGetMatchingService` by class | no more than 10 % above the bare MIG call it makes |
| `IORegistryEntryCreateCFProperties`, 50 properties | the kernel's work is larger than the library's |
| `IOConnectCallScalarMethod` | no more than 10 % above the bare MIG call |
| `ioreg -l` | compared with a Mac: R577 |

QEMU without hardware support measures ratios, not times. Times come from a machine with KVM or from a Mac.

## Tests

| Kind | What | Where |
|---|---|---|
| Host | the two readers of properties, the writers, both queues, the notification reader: Apple's files as patched, compiled for Linux under ASan and UBSan | `Tests/host/iokit_*` |
| Fuzz | each reader of the table above; 24 process-hours before its merge | `Tests/fuzz`, started by hand |
| Build | exports against `Docs/spec/IOKit-exports.md`, install name, versions, both architectures, `forge check-links` | gates |
| Userland | functions that need no driver, under the userland test runner | `Tests/userland/IOKit` |
| Boot | QEMU, x86_64 and arm64: a program runs against the real registry and a test driver, and prints a line for each check | `Tests/boot/smoke-iokit.sh`, `Tests/images/iokit` |
| Mac | the same program with Apple's library, as a probe | `Tests/probes/iokit` |

The **test driver** is a kernel extension that only test images carry. It publishes a service with
properties of every type, and a user client with: a scalar call, a structure call, one larger than a
message (out of line), an asynchronous call, a memory to map, a data queue with a notification port, and
a call that makes a child service appear and another that terminates it. It gives the boot test a known answer for
each function of the core, which no real device does. Shared memory with wrong contents needs no help of
the driver: the program spoils it through its own mapping. Wrong messages are for the host suites.

Two comparisons need no Mac: the property list that the library reads in the binary form must equal the
one it reads in XML form, for every entry of the registry; and `ioreg -a` must be a property list that
`plutil` accepts.

## Questions for a real Mac

| Probe | Question |
|---|---|
| R560 | names, versions and links of the shipped library (names only, ADR-13) |
| R561 | what the matching functions do with a NULL or wrong dictionary, and with unknown classes |
| R562 | order of first notifications, and a notification that was not armed |
| R563 | errors of `IOServiceOpen` and of calls after the service ended |
| R564 | property reads of a missing key, a wrong plane, a long path |
| R565 | `IONotificationPortSetDispatchQueue` and run loop source used together, and destroying a port inside its callout |
| R566 | output of `ioreg` for the options, on entries every Mac has |
| R567 | `IOPSCopyPowerSourcesInfo` with and without a battery |
| R568 | assertions: names, levels, time-outs, and what happens after the process ends |
| R569 | order of the sleep and wake messages, and the time a program has to answer |
| R570 | text of `pmset -g` and its options |
| R571 | `IOHIDManager` without consent: errors of open and of the access functions |
| R572 | `IOHIDDevice` properties and elements of a virtual device |
| R573 | order of `IOHIDManager` callbacks on arrival and removal |
| R574 | `IOCFPlugIn` probe scores and reference counts |
| R575 | `KextManager` answers without root |
| R576 | `IOHIDEventSystemClient` simple client: services and properties |
| R577 | times of the phase 7 measures |
| R578, R579 | free |

Each probe uses public functions only, changes no setting, and installs nothing.

## Open points

1. Whether the shipped version numbers equal the project file's (R560).
2. Whether `IOKitUser`'s private functions that other published projects call are a complete list. Found as those
   projects are built.
3. `powerd` against our launchd and libxpc: its XPC use is larger than that of any service in the tree. To
   be listed call by call at the start of phase 3.
4. Serial ports have no driver, sleep has no platform support. Both are requests to other work.
