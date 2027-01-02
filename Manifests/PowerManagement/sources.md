<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# PowerManagement: what is built, and what is not

Apple's PowerManagement-1846.120.8.0.1, whole and unchanged, is in `Services/PowerManagement`. Three
programs are built from it: `/System/Library/CoreServices/powerd.bundle/powerd`, `/usr/bin/pmset` and
`/usr/bin/caffeinate` (ADR-1276, ADR-1288). Their manifests list the files.

## Ours

| File in `src/` | Why |
|---|---|
| `OptionalSystemConfiguration.{h,c}` | SystemConfiguration.framework is opened when it is first needed, and a system without it still has power assertions |
| `OptionalSecurity.{h,c}` | the same for the two functions of Security.framework that read an entitlement. Without it nobody has one, and what needs one is refused |
| `audit_token.h` | reads the sender of a message; Apple uses libbsm |
| `ObjectLog.{h,c}` | writes the objects in a message of the log; our log has C conversions alone |
| `MessageShape.{h,c}` | the types of what a program sends |
| `powerd.defs` | the requests of IOKit.framework as `powerd` takes them: the release of a connection comes with its sender |
| `Info.plist` | the bundle of `powerd` |

## Not used

| Files of `pmconfigd/` | Why |
|---|---|
| `BatteryAuth`, `BatteryCapacity*`, `BatteryChargingStateManager`, `BatteryData*`, `BatteryGaugingAccuracyManager`, `BatteryTrustedData`, `chargeControl` | batteries of Apple's machines, and closed code |
| `PMExtendedBattery*`, `PMLowPowerModeService`, `PMPowerMode*`, `PMSmartPowerNap*`, `PMCoreSmartPowerNap*`, `PMXPCEventPublisher` | services of closed frameworks |
| `SleepWakeResourceMonitor`, `USBDeviceMode`, `MGWrapper` | closed statistics, hardware of phones, MobileGestalt |
| `ExternalMedia.c` | needs DiskArbitration |

Of the other directories, the kernel drivers, `LowPowerMode`, `carbonanalytics`, `migrateenergyprefs`,
`pmtool` and `swd` are not built.

## Parts that are left out

The patches put code that needs a missing library under a name that nothing defines. Each name comes
back with its library.

| Name | Missing |
|---|---|
| `HAVE_IOREPORT`, `HAVE_SYSTEMSTATS`, `HAVE_IMPRECISE_POWER_DATA` | statistics of the kernel: closed |
| `HAVE_SKYLIGHT`, `HAVE_DISPLAYSERVICES` | dimming and waking displays: closed; our window server needs its own way |
| `HAVE_HID_EVENT_SYSTEM`, `HAVE_PROXIMITY_WAKE` | the event system of IOKit (phase 4), and phones |
| `HAVE_RUNNINGBOARD`, `HAVE_CRASH_REPORTER_SUPPORT`, `HAVE_MOBILE_GESTALT`, `HAVE_SMC` | closed |
| `HAVE_BATTERY_HEALTH`, `HAVE_SMART_BATTERY`, `HAVE_EXTENDED_BATTERY` | Apple's batteries |
| `HAVE_LOW_POWER_MODE`, `HAVE_SMART_POWER_NAP`, `HAVE_LOCKDOWN_MODE`, `HAVE_BOOTPOLICY` | closed services and firmware |
| `HAVE_PRIVATE_MESSAGES` | messages whose names stand in no published header |
| `HAVE_DISK_ARBITRATION` | DiskArbitration.framework |
| `HAVE_CF_USER_NOTIFICATION`, `HAVE_DISTRIBUTED_NOTIFICATIONS` | not in our CoreFoundation yet (ADR-174) |
| `HAVE_OS_STATE`, `HAVE_OS_SIGNPOST` | not in our libsystem_trace |

## Patches

| Patch | What |
|---|---|
| `0001` | assertions without closed libraries |
| `0002` | power sources without the health of a battery |
| `0003` | displays without a client of the window server |
| `0004` | the rest of `powerd` without closed libraries |
| `0005` | `pmset` without closed libraries |
| `0006` | messages have to have the form that `powerd` reads |
| `0007` | requests are answered in every state, and nothing of a process is kept after its end |
| `0008` | a connection for sleep notifications is released by the process that created it |
