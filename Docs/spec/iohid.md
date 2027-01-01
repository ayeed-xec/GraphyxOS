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
| S5 | `Tests/probes/results/20261231T105334Z-Mac15,6-25D125-disk.txt`, macOS 26.3 (25D125), arm64 (R130, R131) |

## Behavior

1. Event types 0 to 39 have the numbers of `IOHIDEventTypes.h` (S2). There are four more: 40
   without a name, 41 `ForceStage`, 42 `TouchSensitiveButton` and 43 `HeartRate`. Type 8 and
   those from 44 on cannot be created (S5). S1 uses 43 and not the other three.
2. An event has these fields, which S2 does not have or has otherwise. Places are bytes from
   the start of the event (S5):

   | Event | Size | Field and place |
   |---|---|---|
   | collection, 37 | 24 | 0 usage page, 16 bits at 16; 1 usage, 16 bits at 18; 2 ungroup, bit 0 at 20 |
   | heart rate, 43 | 40 | 0 rate, 32 bits at 16; 1 confidence, a double at 24; 2 location, 16 bits at 32; 3 generation count, 32 bits at 36 |
   | game controller, 35 | 112 | 19 L4 at 88; 20 R4 at 92; 21 to 24 the lower buttons M1 to M4 at 96, 100, 104 and 108; all 16.16 |
   | digitizer, 11 | 104 | 23 roll, in the place of 12 twist, 16.16 at 60; 30 estimated mask, sets bits 28 to 31 of the event mask |

   The probe shows numbers and not names. That heart rate field 2 is the location and 3 the
   count, that 21 to 24 are M1 to M4 in this order, and that bit 31 is the roll, is a
   conclusion from S1. All other fields of types 0 to 39 are where S2 has them.
   `Tests/host/iohid_events` compares each field with S5.
3. The usages of Apple's pages 0xFF00 (vendor), 0xFF01 (keyboard) and 0x00FF (top case) that S1
   uses for a keyboard have the values of S3, for example `kHIDUsage_AppleVendorKeyboard_Function`
   0x0003, `_Brightness_Up` 0x0020 and `_Brightness_Down` 0x0021, and
   `kHIDUsage_AV_TopCase_BrightnessUp` 0x0004.
4. The private property keys that S1 uses and does not define:
   - seen in the registry (S5): `ExtendedData`, `RequiresTCCAuthorization`, `RegisterService`,
     `Privileged`, `DeviceTypeHint` and `HIDDKStart`. Which constant has which spelling is a
     conclusion from the names;
   - matched by the personalities of S1: `ProtectedAccess`, `SupportsIOFastPath`,
     `SupportsHIDInputTopology` and `IsSpatialBluetoothHID`, again a conclusion;
   - not seen: the keys for time synchronization, game controller support, a new match of the
     interfaces, a suspended user device, several interfaces, the state of a restricted
     device, a headset, blessed usages and the dispatch of digitizer collections, two option
     bits of `IOHIDDeviceOpen` and the option bit of a synthetic event. Patch 0007 gives them
     words and numbers of ours. A program that uses Apple's gets no effect.
5. A program may listen to a keyboard or post an event only after the user granted it.
   `IOHIDCheckAccess` says what holds and does not ask; `IOHIDRequestAccess` asks, and so do
   `IOHIDManagerOpen`, `IOHIDDeviceOpen` and `IOHIDPostEvent` for a program that did not (S4).
   The answer for a program that was never granted anything is 2, `kIOHIDAccessTypeUnknown`,
   for both (S5).

   Our kernel has nobody to ask, so the answer is no for every program that is not root and has
   no entitlement. ADR-625 has the list of what is closed and to whom.

6. The settings of `IOHIDSystem` have these values on macOS 26.3 (S5), and the constants of S1
   are the same where it has them: `HIDClickTime` and `HIDInitialKeyRepeat` 500,000,000 ns,
   `HIDKeyRepeat` 83,333,333 ns, `HIDPointerAcceleration` 45,056 and `HIDScrollAcceleration`
   20,480 in 16.16, `HIDPointerButtonMode` 2 and `HIDFKeyMode` 0. A user can have changed them on
   the machine of the probe.

7. A reader that is too slow (S1, and `Tests/boot/smoke-input.sh` in our system). The queue of an
   event service has 16,384 bytes, room for 255 key events. When it is full the next event is
   dropped and the reader is woken. What was there stays, in order, and nothing in the queue says
   that something is missing. A reader that finds the queue more than half full has to expect a
   loss. It then reads until the queue is empty and asks the driver for each key that it holds as
   down (method 2 of the connection, with a keyboard event that names the key): the answer is the
   state now and not the one in the queue. For a pointer there is no such answer, so its buttons
   count as released.

## Open points

S5 is macOS 26.3. That 26.5 answers the same is not shown.

The usages of Apple's sensor, motion and event pages and the places of a heart rate sensor
have no published value and cannot be seen without such a device. A PC has none of them.
