<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Input: HID events, properties and permission

What IOHIDFamily and the programs above it agree on and Apple's release for macOS 26.5 does
not say: the layout of the events, the names of private properties, and who may read a
keyboard. `Kernel/Extensions/IOHIDFamily` implements it (ADR-622).

## Sources

| Id | Source |
|---|---|
| S1 | `Kernel/Extensions/IOHIDFamily`, IOHIDFamily-2238.120.5 |
| S2 | `Kernel/Extensions/IOHIDEventHeaders`, IOHIDFamily-1915.140.3 |
| S3 | `IOHIDFamily/AppleHIDUsageTables.h` of IOHIDFamily-1035.70.7, with the APSL notice |
| S4 | `Frameworks/IOKitUser/hidsystem.subproj/IOHIDLib.h` |

## Behavior

1. Event types 0 to 39 have the numbers of `IOHIDEventTypes.h` (S2); that macOS 26.5 has the
   same ones is pending-probe `iokit/hid-events:event`.
2. S1 uses a heart rate event, a roll angle of the digitizer, a usage of the collection event
   and a lower button of the game controller, which S2 does not have. Their numbers and
   places are pending-probe `iokit/hid-events:field`.
3. The usages of Apple's pages 0xFF00 (vendor), 0xFF01 (keyboard) and 0x00FF (top case) that S1
   uses for a keyboard have the values of S3, for example `kHIDUsage_AppleVendorKeyboard_Function`
   0x0003, `_Brightness_Up` 0x0020 and `_Brightness_Down` 0x0021, and
   `kHIDUsage_AV_TopCase_BrightnessUp` 0x0004.
4. `kIOHIDSupportsInputTopology`, `kIOHIDSupportsIOFastPathKey` and
   `kIOHIDSpatialBluetoothAccessoryKey` are used in S1 where its personalities match
   `SupportsHIDInputTopology`, `SupportsIOFastPath` and `IsSpatialBluetoothHID`. That these are
   their spellings is a conclusion; the spellings of the other private keys are pending-probe
   `iokit/hid-registry:property`.
5. A program may listen to a keyboard or post an event only after the user granted it.
   `IOHIDCheckAccess` says what holds and does not ask; `IOHIDRequestAccess` asks, and so do
   `IOHIDManagerOpen`, `IOHIDDeviceOpen` and `IOHIDPostEvent` for a program that did not (S4).
   The answer for a program that was never granted anything is pending-probe
   `iokit/hid-registry:access`.

## Open points

The usages of Apple's sensor, motion and event pages and the places of a heart rate sensor
have no published value and cannot be seen without such a device. A PC has none of them.
