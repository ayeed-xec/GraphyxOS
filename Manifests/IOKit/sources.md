<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit.framework sources

`Frameworks/IOKitUser` is Apple's pinned tree, tag `IOKitUser-100231.120.3` (APSL-2.0;
`Manifests/IOKitUser/PROVENANCE`). The target `IOKit` of its Xcode project, the one for macOS, compiles
110 files. Each is here.

## In the library: 7

| File | How |
|---|---|
| `IOKitLib.c` | patches 0001 and 0002 |
| `IOCFSerialize.c` | patches 0003 and 0005 |
| `IOCFUnserialize.yacc` | patch 0004; `byacc` makes `IOCFUnserialize.tab.c` while building (ADR-1272) |
| `IODataQueueClient.c` | patch 0006 |
| `IOCircularDataQueue.c` | as published; its code is xnu's `IOCircularDataQueueImplementation.h`, with the patch `circular-queue-answers` of `Manifests/xnu/patches` |
| `IOCFURLAccess.c`, `IOTrap.s` | as published |

`mig` makes `iokitmig64.c` from xnu's `osfmk/device/device.defs`, which Apple's project does in its target
`DeviceMIG`.

## Patches

`Manifests/IOKitUser/patches`, applied to the copy that is built. Each says why in its header.

| Patch | What | Test |
|---|---|---|
| 0001 | `IOServiceOpenAsFileDescriptor` is left out until libxpc has `xpc_dictionary_dup_fd` | the list of exports |
| 0002 | results of calls are checked before they are used; a notification is read only as far as it goes | `Tests/host/iokit_messages` |
| 0003 | the binary form of a property list: limits for depth, counts and references | `Tests/host/iokit_serialize` |
| 0004 | the XML form: the same | `Tests/host/iokit_serialize` |
| 0005 | writing: counts of sets, lengths that do not fit, a leak | `Tests/host/iokit_serialize` |
| 0006 | data queues: a size in shared memory is read once | `Tests/host/iokit_messages` |

## Not in the library yet: 103

The step is the one of `Docs/spec/IOKit.md`. A function of these files is not exported (ADR-1271).

| Step | Files | Why | Which |
|---|---|---|---|
| 3 | 1 | SystemConfiguration for the power preferences | `IOSystemConfiguration.c` |
| 3 | 1 | only the power parts use it | `platform.subproj/IOPlatformSupport.c` |
| 3 | 11 | power | `ps.subproj/IOPowerSources.c`, `ps.subproj/IOPowerSourcesPrivate.c`, `pwr_mgt.subproj/IOPMAssertions.c`, `pwr_mgt.subproj/IOPMAutoWake.c`, `pwr_mgt.subproj/IOPMEnergyPrefs.c`, `pwr_mgt.subproj/IOPMLib.c`, `pwr_mgt.subproj/IOPMLibPrivate.c`, `pwr_mgt.subproj/IOPMPowerNotifications.c`, `pwr_mgt.subproj/IOPMRepeatingPower.c`, `pwr_mgt.subproj/IOPMUPSPrefs.c`, `pwr_mgt.subproj/powermanagement.defs` |
| 4 | 31 | HID devices | `hid.subproj/HIDConnectionBase.m`, `hid.subproj/HIDDeviceBase.m`, `hid.subproj/HIDElementBase.m`, `hid.subproj/HIDEventBase.m`, `hid.subproj/HIDServiceBase.m`, `hid.subproj/HIDServiceClientBase.m`, `hid.subproj/HIDSessionBase.m`, `hid.subproj/IOHIDAnalytics.c`, `hid.subproj/IOHIDConnectionFilter.c`, `hid.subproj/IOHIDConnectionObjc.m`, `hid.subproj/IOHIDDevice.c`, `hid.subproj/IOHIDDeviceObjc.m`, `hid.subproj/IOHIDElement.c`, `hid.subproj/IOHIDElementObjc.m`, `hid.subproj/IOHIDEvent.c`, `hid.subproj/IOHIDEventLegacySupport.c`, `hid.subproj/IOHIDEventObjc.m`, `hid.subproj/IOHIDHelpersPrivate.c`, `hid.subproj/IOHIDLibPrivate.c`, `hid.subproj/IOHIDManager.c`, `hid.subproj/IOHIDPlugins.c`, `hid.subproj/IOHIDPreferences.c`, `hid.subproj/IOHIDQueue.c`, `hid.subproj/IOHIDServiceClientObjc.m`, `hid.subproj/IOHIDServiceObjc.m`, `hid.subproj/IOHIDSessionObjc.m`, `hid.subproj/IOHIDTransaction.c`, `hid.subproj/IOHIDUserDevice.c`, `hid.subproj/IOHIDValue.c`, `hidsystem.subproj/IOEventStatusAPI.c`, `hidsystem.subproj/IOHIDLib.c` |
| 4 | 1 | it finds plug-ins through `OSKext.c` | `IOCFPlugIn.c` |
| 4 | 1 | only the HID classes use it | `IOMIGMachPort.c` |
| 5 | 9 | USB, network and graphics | `graphics.subproj/IOAccelSurfaceControl.c`, `graphics.subproj/IODisplayLib.c`, `graphics.subproj/IOGraphicsLib.c`, `network.subproj/IONetworkLib.c`, `usb.subproj/IOUSBLib.c`, `usb_device.subproj/IOUSBDeviceController.c`, `usb_device.subproj/IOUSBDeviceControllerLib.c`, `usb_device.subproj/IOUSBDeviceData.c`, `usb_device.subproj/IOUSBDeviceDescription.c` |
| 6 | 16 | kernel extensions | `kext.subproj/AdjustForNewSegmentLocation.cpp`, `kext.subproj/Architectures.hpp`, `kext.subproj/FileAbstraction.hpp`, `kext.subproj/KextManager.c`, `kext.subproj/MachOFileAbstraction.hpp`, `kext.subproj/OSKext.c`, `kext.subproj/OSKextVersion.c`, `kext.subproj/Trie.hpp`, `kext.subproj/cross_link.c`, `kext.subproj/fat_util.c`, `kext.subproj/kernelmanagement_shims.c`, `kext.subproj/kextmanager_mig.defs`, `kext.subproj/kextsplit.h`, `kext.subproj/macho_util.c`, `kext.subproj/misc_util.c`, `kext.subproj/printPList_new.c` |
| never | 16 | empty: Apple keeps the name and removes the text | `hid.subproj/IOHIDEventQueue.c`, `hid.subproj/IOHIDEventServer.c`, `hid.subproj/IOHIDEventSystem.c`, `hid.subproj/IOHIDEventSystemClient.c`, `hid.subproj/IOHIDEventSystemClientMIG.defs`, `hid.subproj/IOHIDEventSystemConnection.c`, `hid.subproj/IOHIDEventSystemMIG.defs`, `hid.subproj/IOHIDEventSystemPrivate.c`, `hid.subproj/IOHIDNotification.c`, `hid.subproj/IOHIDService.c`, `hid.subproj/IOHIDServiceClient.c`, `hid.subproj/IOHIDServiceConnectionCache.c`, `hid.subproj/IOHIDServiceFilter.c`, `hid.subproj/IOHIDServiceKeys.c`, `hid.subproj/IOHIDSession.c`, `hid.subproj/IOHIDSessionFilter.c` |
| never | 16 | only the licence notice is published | `audio_video.subproj/IOAVAudioInterface.c`, `audio_video.subproj/IOAVControlInterface.c`, `audio_video.subproj/IOAVController.c`, `audio_video.subproj/IOAVDevice.c`, `audio_video.subproj/IOAVDisplayMemory.c`, `audio_video.subproj/IOAVLib.c`, `audio_video.subproj/IOAVLibUtil.c`, `audio_video.subproj/IOAVService.c`, `audio_video.subproj/IOAVVideoInterface.c`, `display_port.subproj/IODPController.c`, `display_port.subproj/IODPDevice.c`, `display_port.subproj/IODPHDMIController.c`, `display_port.subproj/IODPLib.c`, `display_port.subproj/IODPPort.c`, `display_port.subproj/IODPService.c`, `network.subproj/IOUserEthernetController.c` |

## Flags

From the project: `-DIOKIT -DAPPLE -D_ANSI_C_SOURCE -Dvolatile=__volatile -D__MigTypeCheck=1`,
`HAVE_CFURLACCESS` and `-std=gnu99`. `HAVE_CFPLUGIN` comes with `IOCFPlugIn.c`.
