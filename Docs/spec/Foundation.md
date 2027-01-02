<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Foundation 26.5

The parity target is macOS 26.5's `Foundation.framework` on x86_64 and arm64: the
same public API, binary interface, class ownership, bridging, errors and behavior.
F0 is design only. It adds no framework code; F1 waits for the owner's review of
this document and for PR 19 (the O3 bridge) on `main` (ADR-302).

## What Apple ships

Foundation is not one self-contained library of NS classes. The library image
that owns a class decides where it is built, and each binary binds a symbol to
one image. The Mac probe `foundation/classes` measures that image with
`class_getImageName()`. On macOS 26.3 (25D125), arm64, the 274 Objective-C
classes below are in four libraries: Foundation 213, CoreFoundation 31,
CFNetwork 29 and libobjc 1 (O1, `class`; O9 repeats it). That result decides the
library for now; the probe runs again on 26.5 and any difference is corrected
then (ADR-290).

The boundaries are:

- `NSObject` is a class in `libobjc` (objc4, `NSObject.mm`). CoreFoundation adds
  a category (`NSObject (CoreFoundation)`) for the bridge; Foundation adds only
  its own categories. Foundation does not define `NSObject` (ADR-292).
- CoreFoundation already supplies `NSException`, `NSNull`, `NSBlock`, and the
  `__NSCF*` concrete classes in PR 19's O3 work. `__NSCFType`,
  `__NSCFString`, `__NSCFConstantString`, `__NSCFBoolean` and `__NSCFNumber`
  are not in Apple's public class index, so they are not rows in the table below;
  they are recorded in the bridge section.
- CoreFoundation owns the Objective-C bridge seam: `CF_IS_OBJC`,
  `CF_OBJC_FUNCDISPATCHV`, the CF type-ID to class mapping, CF retain/release
  interoperability, tagged-pointer recognition, and CF-function dispatch to NS
  objects (ADR-272, ADR-293).
- CFNetwork owns the URL loading, cookie, cache, credential, host and Bonjour
  classes. It is a framework of its own, not a part of Foundation (ADR-313).
- Foundation declares the complete public Objective-C interfaces; CoreFoundation
  sends only the messages named in its `CFBridgedClasses.h` contract (ADR-311).
  A class is implemented once, in the image the Mac probe reports. A public
  header may live in the Foundation framework even when the class image is
  CoreFoundation, CFNetwork or libobjc (ADR-312).

## Sources

The probe files name the macOS version they ran on: 26.3 (25D125), not the 26.5
target (`macos.target-match: no`). Rows marked Rosetta ran with `translated=1`;
they are recorded and settle no x86_64 claim (`Tests/probes/REQUESTS.md`).

| Id | Source |
|---|---|
| O1 | probe `Tests/probes/foundation/classes`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/classes arch=arm64 translated=0` |
| O2 | probe `Tests/probes/foundation/classes`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/classes arch=x86_64 translated=1` |
| O3 | probe `Tests/probes/foundation/values`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/values arch=arm64 translated=0` |
| O4 | probe `Tests/probes/foundation/values`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/values arch=x86_64 translated=1` |
| O5 | probe `Tests/probes/foundation/errors`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/errors arch=arm64 translated=0` |
| O6 | probe `Tests/probes/foundation/errors`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/errors arch=x86_64 translated=1` |
| O7 | probe `Tests/probes/foundation/archives`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/archives arch=arm64 translated=0` |
| O8 | probe `Tests/probes/foundation/archives`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261229T085442Z-Mac15,6-25D125-disk.txt`, section `foundation/archives arch=x86_64 translated=1` |
| O9 | probe `Tests/probes/foundation/classes`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261229T085920Z-Mac15,6-25D125-disk.txt`, section `foundation/classes arch=arm64 translated=0` |
| O10 | probe `Tests/probes/foundation/classes`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261229T085920Z-Mac15,6-25D125-disk.txt`, section `foundation/classes arch=x86_64 translated=1` |
| O11 | probe `Tests/probes/foundation/nslog`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt`, section `foundation/nslog arch=arm64 translated=0` |
| O12 | probe `Tests/probes/foundation/nslog`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt`, section `foundation/nslog arch=x86_64 translated=1` |
| O13 | probe `Tests/probes/foundation/f1a`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt`, section `foundation/f1a arch=arm64 translated=0` |
| O14 | probe `Tests/probes/foundation/f1a`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T173430Z-Mac15,6-25D125-disk.txt`, section `foundation/f1a arch=x86_64 translated=1` |
| O15 | probe `Tests/probes/foundation/uuid`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/uuid arch=arm64 translated=0` |
| O16 | probe `Tests/probes/foundation/uuid`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/uuid arch=x86_64 translated=1` |
| O17 | probe `Tests/probes/foundation/decimal`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/decimal arch=arm64 translated=0` |
| O18 | probe `Tests/probes/foundation/decimal`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/decimal arch=x86_64 translated=1` |
| O19 | probe `Tests/probes/foundation/decimal-number`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/decimal-number arch=arm64 translated=0` |
| O20 | probe `Tests/probes/foundation/decimal-number`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/decimal-number arch=x86_64 translated=1` |
| O21 | probe `Tests/probes/foundation/affine-transform`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/affine-transform arch=arm64 translated=0` |
| O22 | probe `Tests/probes/foundation/affine-transform`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/affine-transform arch=x86_64 translated=1` |
| O23 | probe `Tests/probes/foundation/invocation`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/invocation arch=arm64 translated=0` |
| O24 | probe `Tests/probes/foundation/invocation`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/invocation arch=x86_64 translated=1` |
| O25 | probe `Tests/probes/foundation/proxy`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/proxy arch=arm64 translated=0` |
| O26 | probe `Tests/probes/foundation/proxy`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/proxy arch=x86_64 translated=1` |
| O27 | probe `Tests/probes/foundation/notifications`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/notifications arch=arm64 translated=0` |
| O28 | probe `Tests/probes/foundation/notifications`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/notifications arch=x86_64 translated=1` |
| O29 | probe `Tests/probes/foundation/undo`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/undo arch=arm64 translated=0` |
| O30 | probe `Tests/probes/foundation/undo`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/undo arch=x86_64 translated=1` |
| O31 | probe `Tests/probes/foundation/kvc`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/kvc arch=arm64 translated=0` |
| O32 | probe `Tests/probes/foundation/kvc`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/kvc arch=x86_64 translated=1` |
| O33 | probe `Tests/probes/foundation/kvo`, macOS 26.3 (25D125), Mac15,6, arm64, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/kvo arch=arm64 translated=0` |
| O34 | probe `Tests/probes/foundation/kvo`, macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output `Tests/probes/results/20261230T184848Z-Mac15,6-25D125-disk.txt`, section `foundation/kvo arch=x86_64 translated=1` |

## Class table and availability

The parity snapshot `Docs/spec/parity/foundation.md` is a 27.x documentation
index snapshot dated 2026-12-10 and records 637 class nodes. Apple's public
documentation index fetched on 2026-12-29 has the same 637 class nodes. The
nodes are not 637 distinct classes: they collapse to 285 class pages, carrying
274 Objective-C class names and 11 Swift-only class pages; 100 pages have a
Swift name different from the Objective-C name. The `27.x nodes` column counts
every index occurrence, so its sum is 637 and every index node is accounted for.

Availability comes from each class page's `metadata.platforms` macOS
`introducedAt` value in Apple's public documentation:

- **in 26.5** — available in macOS 26.5 (281 pages). These are eligible for
  their phase below.
- **newer** — introduced in macOS 27.0 (2 pages: `ProgressManager`,
  `ProgressReporter`). Not built.
- **unknown** — no macOS availability is published (2 pages:
  `NSBundleResourceRequest`, `UnitEnergy.EnergyKit`). Not built.

The `Library` column is the arm64 result on macOS 26.3 (25D125) (O1). Two things
stay `pending-probe`: the same column on 26.5, and every x86_64 value, because the
x86_64 sections ran under Rosetta (O2, O10). Those sections name the same library
for all 274 classes. `NSBundleResourceRequest` exists on 26.3, in Foundation, but
its documentation gives no macOS availability, so it stays not built (ADR-301).
The Swift-only rows stay `pending-probe`: the probe asks for Objective-C names only.
`NSBlock` and the `__NSCF*` classes are private-to-the-framework images and
appear in the bridge section rather than this public class table.

Phase assignment follows the order in the Foundation plan: F1 root and
collections, F2 runtime services, F3 text and locale, F4 files and serialization,
F5 archives, F6 concurrency and processes, F7 predicates/scripting/remaining
local classes, F8 daemon-dependent services, F9 networking and Security. A
class is built in the library its row names, whichever phase it is in: phases F1
to F4, F6 and F8 have 31 classes in CoreFoundation, two of them already there
(`NSException`, `NSNull`), and F9 builds
`CFNetwork.framework`, which holds every F9 class except `NSURLHandle`.
Swift-only pages are `Swift after F<n>` and are not Objective-C classes; they
are not built in F1-F9 (ADR-305). `objc4` is already on `main` from PR 16.

### Class and library table

| Class | Swift name | 27.x nodes | Availability | Phase | Library | Notes |
|---|---|---:|---|---|---|---|
| `JSONDecoder` | `JSONDecoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `JSONEncoder` | `JSONEncoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `NotificationCenter.Notifications` | `NotificationCenter.Notifications` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C class |
| `NSAffineTransform` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSAppleEventDescriptor` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSAppleEventManager` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSAppleScript` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSArchiver` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSArray` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSAssertionHandler` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSAttributedString` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSAttributedStringMarkdownParsingOptions` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSAttributedStringMarkdownSourcePosition` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSAutoreleasePool` | — | 1 | in 26.5 | F1 | Foundation | — |
| `NSBackgroundActivityScheduler` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSBlockOperation` | `BlockOperation` | 4 | in 26.5 | F6 | Foundation | — |
| `NSBundle` | `Bundle` | 2 | in 26.5 | F4 | Foundation | — |
| `NSBundleResourceRequest` | — | 2 | unknown | not built | Foundation | no macOS availability in Apple docs; not built |
| `NSByteCountFormatter` | `ByteCountFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSCache` | — | 2 | in 26.5 | F6 | CoreFoundation | — |
| `NSCachedURLResponse` | `CachedURLResponse` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSCalendar` | — | 2 | in 26.5 | F3 | CoreFoundation | — |
| `NSCalendarDate` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSCharacterSet` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSClassDescription` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCloneCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCloseCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCoder` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSComparisonPredicate` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCompoundPredicate` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCondition` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSConditionLock` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSConnection` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSConstantString` | — | 1 | in 26.5 | F1 | Foundation | — |
| `NSCountCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSCountedSet` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSCreateCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSData` | — | 2 | in 26.5 | F1 | CoreFoundation | — |
| `NSDataDetector` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSDate` | — | 2 | in 26.5 | F3 | CoreFoundation | — |
| `NSDateComponents` | — | 2 | in 26.5 | F3 | CoreFoundation | — |
| `NSDateComponentsFormatter` | `DateComponentsFormatter` | 4 | in 26.5 | F3 | Foundation | — |
| `NSDateFormatter` | `DateFormatter` | 4 | in 26.5 | F3 | Foundation | — |
| `NSDateInterval` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSDateIntervalFormatter` | `DateIntervalFormatter` | 4 | in 26.5 | F3 | Foundation | — |
| `NSDecimalNumber` | — | 3 | in 26.5 | F1 | Foundation | — |
| `NSDecimalNumberHandler` | — | 7 | in 26.5 | F1 | Foundation | — |
| `NSDeleteCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSDictionary` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSDictionary.Iterator` | `NSDictionary.Iterator` | 2 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C class |
| `NSDimension` | `Dimension` | 2 | in 26.5 | F3 | Foundation | — |
| `NSDirectoryEnumerator` | `FileManager.DirectoryEnumerator` | 4 | in 26.5 | F4 | Foundation | — |
| `NSDistantObject` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSDistantObjectRequest` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSDistributedLock` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSDistributedNotificationCenter` | `DistributedNotificationCenter` | 2 | in 26.5 | F8 | Foundation | — |
| `NSEnergyFormatter` | `EnergyFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSEnumerator` | — | 2 | in 26.5 | F1 | CoreFoundation | — |
| `NSError` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSException` | — | 2 | in 26.5 | F1 | CoreFoundation | already in CoreFoundation (PR 19) |
| `NSExistsCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSExpression` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSExtensionContext` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSExtensionItem` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSFileAccessIntent` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSFileCoordinator` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSFileHandle` | `FileHandle` | 2 | in 26.5 | F4 | Foundation | — |
| `NSFileManager` | `FileManager` | 4 | in 26.5 | F4 | Foundation | — |
| `NSFileProviderService` | — | 4 | in 26.5 | F8 | Foundation | — |
| `NSFileSecurity` | — | 2 | in 26.5 | F4 | CoreFoundation | — |
| `NSFileVersion` | — | 6 | in 26.5 | F4 | Foundation | — |
| `NSFileWrapper` | `FileWrapper` | 2 | in 26.5 | F4 | Foundation | — |
| `NSFormatter` | `Formatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSGarbageCollector` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSGetCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSHashTable` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSHost` | `Host` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSHTTPCookie` | `HTTPCookie` | 4 | in 26.5 | F9 | CFNetwork | — |
| `NSHTTPCookieStorage` | `HTTPCookieStorage` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSHTTPURLResponse` | `HTTPURLResponse` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSIndexPath` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSIndexSet` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSIndexSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSInflectionRule` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSInflectionRuleExplicit` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSInputStream` | `InputStream` | 2 | in 26.5 | F4 | CoreFoundation | — |
| `NSInvocation` | — | 1 | in 26.5 | F2 | CoreFoundation | — |
| `NSInvocationOperation` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSISO8601DateFormatter` | `ISO8601DateFormatter` | 4 | in 26.5 | F3 | Foundation | — |
| `NSItemProvider` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSJSONSerialization` | `JSONSerialization` | 2 | in 26.5 | F4 | Foundation | — |
| `NSKeyedArchiver` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSKeyedUnarchiver` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSKeyValueObservation` | `NSKeyValueObservation` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C class |
| `NSKeyValueSharedObservers` | — | 2 | in 26.5 | F2 | Foundation | — |
| `NSKeyValueSharedObserversSnapshot` | — | 2 | in 26.5 | F2 | Foundation | — |
| `NSLengthFormatter` | `LengthFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSLinguisticTagger` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSListFormatter` | `ListFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSLocale` | — | 6 | in 26.5 | F3 | CoreFoundation | — |
| `NSLocalizedNumberFormatRule` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSLock` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSLogicalTest` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSMachBootstrapServer` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSMachPort` | — | 3 | in 26.5 | F6 | CoreFoundation | — |
| `NSMapTable` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSMassFormatter` | `MassFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSMeasurement` | — | 3 | in 26.5 | F3 | Foundation | — |
| `NSMeasurementFormatter` | `MeasurementFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSMessagePort` | `MessagePort` | 3 | in 26.5 | F6 | Foundation | — |
| `NSMessagePortNameServer` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSMetadataItem` | — | 4 | in 26.5 | F4 | Foundation | — |
| `NSMetadataQuery` | — | 4 | in 26.5 | F4 | Foundation | — |
| `NSMetadataQueryAttributeValueTuple` | — | 4 | in 26.5 | F4 | Foundation | — |
| `NSMetadataQueryResultGroup` | — | 4 | in 26.5 | F4 | Foundation | — |
| `NSMethodSignature` | — | 1 | in 26.5 | F2 | CoreFoundation | — |
| `NSMiddleSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSMorphology` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSMorphologyCustomPronoun` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSMorphologyPronoun` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSMoveCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSMutableArray` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSMutableAttributedString` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSMutableCharacterSet` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSMutableData` | — | 2 | in 26.5 | F1 | CoreFoundation | — |
| `NSMutableDictionary` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSMutableIndexSet` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSMutableOrderedSet` | — | 2 | in 26.5 | F1 | CoreFoundation | — |
| `NSMutableSet` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSMutableString` | — | 3 | in 26.5 | F1 | Foundation | — |
| `NSMutableURLRequest` | — | 3 | in 26.5 | F9 | CFNetwork | — |
| `NSNameSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSNetService` | `NetService` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSNetServiceBrowser` | `NetServiceBrowser` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSNotification` | — | 2 | in 26.5 | F2 | Foundation | — |
| `NSNotificationCenter` | `NotificationCenter` | 2 | in 26.5 | F2 | Foundation | — |
| `NSNotificationQueue` | `NotificationQueue` | 2 | in 26.5 | F2 | Foundation | — |
| `NSNull` | — | 2 | in 26.5 | F1 | CoreFoundation | already in CoreFoundation (PR 19) |
| `NSNumber` | — | 3 | in 26.5 | F1 | Foundation | — |
| `NSNumberFormatter` | `NumberFormatter` | 4 | in 26.5 | F3 | Foundation | — |
| `NSObject` | — | 2 | in 26.5 | objc4 | libobjc | class in libobjc; CoreFoundation adds a category |
| `NSOperation` | `Operation` | 4 | in 26.5 | F6 | Foundation | — |
| `NSOperationQueue` | `OperationQueue` | 4 | in 26.5 | F6 | Foundation | — |
| `NSOrderedCollectionChange` | — | 5 | in 26.5 | F1 | Foundation | — |
| `NSOrderedCollectionDifference` | — | 5 | in 26.5 | F1 | Foundation | — |
| `NSOrderedSet` | — | 2 | in 26.5 | F1 | CoreFoundation | — |
| `NSOrthography` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSOutputStream` | `OutputStream` | 2 | in 26.5 | F4 | CoreFoundation | — |
| `NSPersonNameComponents` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSPersonNameComponentsFormatter` | `PersonNameComponentsFormatter` | 1 | in 26.5 | F3 | Foundation | — |
| `NSPipe` | `Pipe` | 2 | in 26.5 | F6 | Foundation | — |
| `NSPointerArray` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSPointerFunctions` | — | 6 | in 26.5 | F6 | Foundation | — |
| `NSPort` | `Port` | 2 | in 26.5 | F6 | CoreFoundation | — |
| `NSPortCoder` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSPortMessage` | `PortMessage` | 3 | in 26.5 | F6 | Foundation | — |
| `NSPortNameServer` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSPositionalSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSPredicate` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSPresentationIntent` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSProcessInfo` | `ProcessInfo` | 4 | in 26.5 | F6 | Foundation | — |
| `NSProgress` | `Progress` | 2 | in 26.5 | F6 | Foundation | — |
| `NSPropertyListSerialization` | `PropertyListSerialization` | 2 | in 26.5 | F4 | Foundation | — |
| `NSPropertySpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSProtocolChecker` | — | 3 | in 26.5 | F2 | Foundation | — |
| `NSProxy` | — | 2 | in 26.5 | F2 | Foundation | — |
| `NSPurgeableData` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSQuitCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSRandomSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSRangeSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSRecursiveLock` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSRegularExpression` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSRelativeDateTimeFormatter` | `RelativeDateTimeFormatter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSRelativeSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSRunLoop` | `RunLoop` | 2 | in 26.5 | F6 | CoreFoundation | — |
| `NSScanner` | `Scanner` | 2 | in 26.5 | F3 | Foundation | — |
| `NSScriptClassDescription` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptCoercionHandler` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptCommandDescription` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptExecutionContext` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptObjectSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptSuiteRegistry` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSScriptWhoseTest` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSSecureUnarchiveFromDataTransformer` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSSet` | — | 3 | in 26.5 | F1 | CoreFoundation | — |
| `NSSetCommand` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSSimpleCString` | — | 1 | in 26.5 | F1 | Foundation | — |
| `NSSocketPort` | `SocketPort` | 2 | in 26.5 | F6 | Foundation | — |
| `NSSocketPortNameServer` | — | 2 | in 26.5 | F6 | Foundation | — |
| `NSSortDescriptor` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSSpecifierTest` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSSpellServer` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSStream` | `Stream` | 2 | in 26.5 | F4 | CoreFoundation | — |
| `NSString` | — | 3 | in 26.5 | F1 | Foundation | — |
| `NSTask` | `Process` | 4 | in 26.5 | F6 | Foundation | — |
| `NSTermOfAddress` | — | 1 | in 26.5 | F3 | Foundation | — |
| `NSTextCheckingResult` | — | 2 | in 26.5 | F3 | Foundation | — |
| `NSThread` | `Thread` | 2 | in 26.5 | F6 | Foundation | — |
| `NSTimer` | `Timer` | 4 | in 26.5 | F6 | CoreFoundation | — |
| `NSTimeZone` | — | 2 | in 26.5 | F3 | CoreFoundation | — |
| `NSUbiquitousKeyValueStore` | — | 4 | in 26.5 | F8 | Foundation | — |
| `NSUnarchiver` | — | 2 | in 26.5 | F5 | Foundation | — |
| `NSUndoManager` | `UndoManager` | 2 | in 26.5 | F2 | Foundation | — |
| `NSUniqueIDSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSUnit` | `Unit` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitAcceleration` | `UnitAcceleration` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitAngle` | `UnitAngle` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitArea` | `UnitArea` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitConcentrationMass` | `UnitConcentrationMass` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitConverter` | `UnitConverter` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitConverterLinear` | `UnitConverterLinear` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitDispersion` | `UnitDispersion` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitDuration` | `UnitDuration` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitElectricCharge` | `UnitElectricCharge` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitElectricCurrent` | `UnitElectricCurrent` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitElectricPotentialDifference` | `UnitElectricPotentialDifference` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitElectricResistance` | `UnitElectricResistance` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitEnergy` | `UnitEnergy` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitFrequency` | `UnitFrequency` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitFuelEfficiency` | `UnitFuelEfficiency` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitIlluminance` | `UnitIlluminance` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitInformationStorage` | `UnitInformationStorage` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitLength` | `UnitLength` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitMass` | `UnitMass` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitPower` | `UnitPower` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitPressure` | `UnitPressure` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitSpeed` | `UnitSpeed` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitTemperature` | `UnitTemperature` | 2 | in 26.5 | F3 | Foundation | — |
| `NSUnitVolume` | `UnitVolume` | 2 | in 26.5 | F3 | Foundation | — |
| `NSURL` | — | 2 | in 26.5 | F4 | CoreFoundation | — |
| `NSURLAuthenticationChallenge` | `URLAuthenticationChallenge` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLCache` | `URLCache` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLComponents` | — | 2 | in 26.5 | F4 | Foundation | — |
| `NSURLConnection` | — | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLCredential` | `URLCredential` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLCredentialStorage` | `URLCredentialStorage` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLDownload` | — | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLHandle` | — | 2 | in 26.5 | F9 | Foundation | — |
| `NSURLProtectionSpace` | `URLProtectionSpace` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLProtocol` | `URLProtocol` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLQueryItem` | — | 4 | in 26.5 | F4 | Foundation | — |
| `NSURLRequest` | — | 3 | in 26.5 | F9 | CFNetwork | — |
| `NSURLResponse` | `URLResponse` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSession` | `URLSession` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionConfiguration` | `URLSessionConfiguration` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionDataTask` | `URLSessionDataTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionDownloadTask` | `URLSessionDownloadTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionStreamTask` | `URLSessionStreamTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionTask` | `URLSessionTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionTaskMetrics` | `URLSessionTaskMetrics` | 6 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionTaskTransactionMetrics` | `URLSessionTaskTransactionMetrics` | 6 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionUploadTask` | `URLSessionUploadTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionWebSocketMessage` | — | 1 | in 26.5 | F9 | CFNetwork | — |
| `NSURLSessionWebSocketTask` | `URLSessionWebSocketTask` | 2 | in 26.5 | F9 | CFNetwork | — |
| `NSUserActivity` | — | 4 | in 26.5 | F8 | Foundation | — |
| `NSUserAppleScriptTask` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSUserAutomatorTask` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSUserDefaults` | `UserDefaults` | 2 | in 26.5 | F8 | CoreFoundation | — |
| `NSUserNotification` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSUserNotificationAction` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSUserNotificationCenter` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSUserScriptTask` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSUserUnixTask` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSUUID` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSValue` | — | 2 | in 26.5 | F1 | Foundation | — |
| `NSValueTransformer` | `ValueTransformer` | 2 | in 26.5 | F7 | Foundation | — |
| `NSWhoseSpecifier` | — | 2 | in 26.5 | F7 | Foundation | — |
| `NSXMLDocument` | `XMLDocument` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXMLDTD` | `XMLDTD` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXMLDTDNode` | `XMLDTDNode` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXMLElement` | `XMLElement` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXMLNode` | `XMLNode` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXMLParser` | `XMLParser` | 2 | in 26.5 | F4 | Foundation | — |
| `NSXPCCoder` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSXPCConnection` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSXPCInterface` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSXPCListener` | — | 2 | in 26.5 | F8 | Foundation | — |
| `NSXPCListenerEndpoint` | — | 2 | in 26.5 | F8 | Foundation | — |
| `ProgressManager` | `ProgressManager` | 1 | newer | not built | — | Swift overlay; not an Objective-C class; introduced in 27.0; not built |
| `ProgressReporter` | `ProgressReporter` | 1 | newer | not built | — | Swift overlay; not an Objective-C class; introduced in 27.0; not built |
| `PropertyListDecoder` | `PropertyListDecoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `PropertyListEncoder` | `PropertyListEncoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `Timer.TimerPublisher` | `Timer.TimerPublisher` | 2 | in 26.5 | Swift after F6 | pending-probe | Swift overlay; not an Objective-C class |
| `UnitEnergy.EnergyKit` | `UnitEnergy.EnergyKit` | 1 | unknown | not built | — | Swift overlay; not an Objective-C class; no macOS availability in Apple docs; not built |

## Protocol table and availability

The same 27.x documentation index snapshot has 142 protocol nodes. They collapse
to 79 protocol pages: 45 Objective-C protocols and 34 Swift-only protocol pages.
The `27.x nodes` column counts every index occurrence, so its sum is 142 and
every protocol node is accounted for. Availability uses the same macOS
`introducedAt` rule: 78 pages are in 26.5 and 1 page (`ProgressManager.Property`,
introduced in 27.0) is newer. `NSObjectProtocol` lists macOS without an
`introducedAt` value and is treated as available in 26.5; its Objective-C
protocol name is `NSObject` (`@protocol NSObject`). Every Objective-C protocol's
definition library is `pending-probe`. The `foundation/classes` probe prints a
`name-image` for a protocol, the image that holds its name string, and that is
not proof of the library that defines it: on 26.3 the name `NSKeyedArchiverDelegate`
is in AppKit and `NSURLConnectionDataDelegate` in PassKitCore (O1,
`image-protocol`). No row is filled from it.

| Protocol | Swift name | 27.x nodes | Availability | Phase | Library | Notes |
|---|---|---:|---|---|---|---|
| `AttributedStringAttributeMutation` | `AttributedStringAttributeMutation` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `AttributedStringKey` | `AttributedStringKey` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `AttributedStringProtocol` | `AttributedStringProtocol` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `AttributeScope` | `AttributeScope` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `ContiguousBytes` | `ContiguousBytes` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `CustomLocalizedStringResourceConvertible` | `CustomLocalizedStringResourceConvertible` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `CustomNSError` | `CustomNSError` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `DataProtocol` | `DataProtocol` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `DecodableAttributedStringKey` | `DecodableAttributedStringKey` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `DecodableWithConfiguration` | `DecodableWithConfiguration` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C protocol |
| `DecodingConfigurationProviding` | `DecodingConfigurationProviding` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C protocol |
| `DiscreteFormatStyle` | `DiscreteFormatStyle` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `EncodableAttributedStringKey` | `EncodableAttributedStringKey` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `EncodableWithConfiguration` | `EncodableWithConfiguration` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C protocol |
| `EncodingConfigurationProviding` | `EncodingConfigurationProviding` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C protocol |
| `Error` | `Error` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `FormatStyle` | `FormatStyle` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `LocalizedError` | `LocalizedError` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `MarkdownDecodableAttributedStringKey` | `MarkdownDecodableAttributedStringKey` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `MutableDataProtocol` | `MutableDataProtocol` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `NotificationCenter.AsyncMessage` | `NotificationCenter.AsyncMessage` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C protocol |
| `NotificationCenter.MainActorMessage` | `NotificationCenter.MainActorMessage` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C protocol |
| `NotificationCenter.MessageIdentifier` | `NotificationCenter.MessageIdentifier` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C protocol |
| `NSCacheDelegate` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSCoding` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSConnectionDelegate` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCopying` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSDecimalNumberBehaviors` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSDiscardableContent` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSExtensionRequestHandling` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSFastEnumeration` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSFileManagerDelegate` | `FileManagerDelegate` | 4 | in 26.5 | F4 | pending-probe | — |
| `NSFilePresenter` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSItemProviderReading` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSItemProviderWriting` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSKeyedArchiverDelegate` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSKeyedUnarchiverDelegate` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSKeyValueObservingCustomization` | `NSKeyValueObservingCustomization` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C protocol |
| `NSLocking` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSMachPortDelegate` | — | 3 | in 26.5 | F6 | pending-probe | — |
| `NSMetadataQueryDelegate` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSMutableCopying` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSNetServiceBrowserDelegate` | `NetServiceBrowserDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSNetServiceDelegate` | `NetServiceDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSObject` | `NSObjectProtocol` | 2 | in 26.5 | F1 | pending-probe | Objective-C Runtime module; declared `@protocol NSObject`; macOS listed without introducedAt |
| `NSPortDelegate` | `PortDelegate` | 3 | in 26.5 | F6 | pending-probe | — |
| `NSPredicateValidating` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSProgressReporting` | `ProgressReporting` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSSecureCoding` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSSpellServerDelegate` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSStreamDelegate` | `StreamDelegate` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSURLAuthenticationChallengeSender` | `URLAuthenticationChallengeSender` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLConnectionDataDelegate` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLConnectionDelegate` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLConnectionDownloadDelegate` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLDownloadDelegate` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLHandleClient` | — | 1 | in 26.5 | F9 | pending-probe | — |
| `NSURLProtocolClient` | `URLProtocolClient` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionDataDelegate` | `URLSessionDataDelegate` | 4 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionDelegate` | `URLSessionDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionDownloadDelegate` | `URLSessionDownloadDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionStreamDelegate` | `URLSessionStreamDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionTaskDelegate` | `URLSessionTaskDelegate` | 6 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionWebSocketDelegate` | `URLSessionWebSocketDelegate` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSUserActivityDelegate` | — | 8 | in 26.5 | F8 | pending-probe | — |
| `NSUserNotificationCenterDelegate` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXMLParserDelegate` | `XMLParserDelegate` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXPCListenerDelegate` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXPCProxyCreating` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `ObjectiveCConvertibleAttributedStringKey` | `ObjectiveCConvertibleAttributedStringKey` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `ParseableFormatStyle` | `ParseableFormatStyle` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `ParseStrategy` | `ParseStrategy` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `PredicateCodableKeyPathProviding` | `PredicateCodableKeyPathProviding` | 1 | in 26.5 | Swift after F7 | pending-probe | Swift overlay; not an Objective-C protocol |
| `PredicateExpression` | `PredicateExpression` | 1 | in 26.5 | Swift after F7 | pending-probe | Swift overlay; not an Objective-C protocol |
| `ProgressManager.Property` | `ProgressManager.Property` | 1 | newer | not built | — | Swift overlay; not an Objective-C protocol; introduced in 27.0; not built |
| `RecoverableError` | `RecoverableError` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `ReferenceConvertible` | `ReferenceConvertible` | 1 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C protocol |
| `SortComparator` | `SortComparator` | 1 | in 26.5 | Swift after F3 | pending-probe | Swift overlay; not an Objective-C protocol |
| `StandardPredicateExpression` | `StandardPredicateExpression` | 1 | in 26.5 | Swift after F7 | pending-probe | Swift overlay; not an Objective-C protocol |

## Observed on macOS 26.3

Every line here is from arm64 on 26.3 (25D125). It informs the phases and does not
finalize 26.5 parity (ADR-308). Apart from the unstable values listed at the end
and the total of loaded classes, the x86_64 Rosetta sections print the same results
(O2, O4, O6, O8, O10); the x86_64 claims stay `pending-probe`.

Foundation's dylib has current version 4302.0.0 and compatibility version 300.0.0;
CoreFoundation's has 4302.0.0 and 150.0.0 (O1, `framework-version`; ADR-304).
The 26.5 SDK has current version 5026.5.4 for both (probe `sdk/tbd`), which ours carry.

Concrete classes (O1, `cluster`):

| Object | Concrete class | Library |
|---|---|---|
| empty string literal | `__NSCFConstantString` | CoreFoundation |
| one-character string from `stringWithFormat:` | `NSTaggedPointerString` | CoreFoundation |
| mutable string | `__NSCFString` | CoreFoundation |
| empty array literal | `__NSArray0` | CoreFoundation |
| one-element constant array literal | `NSConstantArray` | CoreFoundation |
| mutable array | `__NSArrayM` | CoreFoundation |
| empty dictionary literal | `__NSDictionary0` | CoreFoundation |
| one-entry constant dictionary literal | `NSConstantDictionary` | CoreFoundation |
| mutable dictionary | `__NSDictionaryM` | CoreFoundation |
| one-element set | `__NSSingleObjectSetI` | CoreFoundation |
| mutable set | `__NSSetM` | CoreFoundation |
| empty data | `_NSZeroData` | Foundation |
| number from `numberWithInt:` | `__NSCFNumber` | CoreFoundation |
| one-index path | `NSIndexPath` | Foundation |

Tagged pointers (O9, `tagged`). Number and string literals are constant objects
and print `tagged=0`, with the classes `NSConstantIntegerNumber` and
`NSConstantDoubleNumber` (Foundation), `__NSCFBoolean` and `__NSCFConstantString`
(CoreFoundation). These samples are made at run time:

| Sample | Tagged | Class | Library |
|---|---|---|---|
| `numberWithInt:` 1 | yes | `__NSCFNumber` | CoreFoundation |
| `numberWithLongLong:` 1 | yes | `__NSCFNumber` | CoreFoundation |
| `numberWithLongLong:` `INT64_MAX` | no | `__NSCFNumber` | CoreFoundation |
| `numberWithDouble:` 2.5 | no | `__NSCFNumber` | CoreFoundation |
| `numberWithBool:` `YES` | no | `__NSCFBoolean` | CoreFoundation |
| `stringWithFormat:`, 3 ASCII characters | yes | `NSTaggedPointerString` | CoreFoundation |
| `stringWithFormat:`, 33 ASCII characters | no | `__NSCFString` | CoreFoundation |
| `stringWithFormat:`, 4 characters, one not ASCII | no | `__NSCFString` | CoreFoundation |
| `dateWithTimeInterval:sinceDate:`, 1 s after the reference date | yes | `__NSTaggedDate` | CoreFoundation |
| `indexPathWithIndex:` 1 | yes | `NSIndexPath` | Foundation |

So CoreFoundation owns the tagged number, string and date classes and Foundation
owns the tagged index path. Where tagging stops, in magnitude, length or number of
indexes, is not measured.

Values (O3), errors (O5) and archives (O7) hold the expected outputs for F1, F3, F4
and F5. The lines that a design could easily get wrong are:

- `NSDecimalRound` rounds `down` and `up` toward negative and positive infinity, not
  toward and away from zero: -1.235 at 2 places gives -1.24 and -1.23 (`round`).
- `en_US_POSIX` formats 1234567.891 without grouping and does not parse `1,234.5`
  (`format`).
- Dividing an `NSDecimalNumber` by zero raises
  `NSDecimalNumberDivideByZeroException` (`round divide-zero`).
- `objectForKey:` with a nil key on an empty dictionary does not raise; adding nil
  to an array raises `NSInvalidArgumentException` (`exception`).
- A missing file gives `NSCocoaErrorDomain` 260 when read and 4 when removed, each
  with an underlying error (`file-missing`). Bad JSON and property lists give 3840
  and bad archives 4864 (`json`, `plist`, `unarchive`).
- Unarchiving a class outside the allow list, or one the runtime does not have, gives
  nil and 4864 (`allow-list`). With an *empty* allow list, an archived `NSString` still
  decodes, without an error (`malformed case=empty-allow-list`).

Never expected values, because they are addresses or change between sections or runs:

- the pointers printed in `NSIndexPath` and `NSUnderlyingError` descriptions;
- `[[NSNull null] hash]` and the hash of an `NSValue` holding a range;
- the `low-bit` and `high-bit` of a tagged pointer. Only `tagged` is a result, and the
  encoding stays private (ADR-296).

## Bridge boundary with O3

PR 19 (branch `wp/objc-3-neighbours`) is the O3 work described by ADR-272. It is
the only implementation of the CoreFoundation bridge; Foundation does not add a
second one. The seam it establishes, which F1 consumes without changing, is:

- `CFRuntimeBase` carries `_cfisa`, the class pointer a CF object presents to
  the Objective-C runtime. `__CFInitializeObjC()` installs the CF classes and
  the ZeroingWeak bridge before the first CF object exists.
- `CF_IS_OBJC(typeID, obj)` is true for a tagged pointer, or when an object's
  `_cfisa` is neither the CF isa for `typeID`, nor the constant-string class,
  nor zero. An uninitialized static instance therefore stays a CF object.
- `CFTYPE_IS_OBJC` and `CFTYPE_OBJC_FUNCDISPATCH0/1` dispatch messages through
  the Objective-C runtime. `CF_OBJC_CALLV` and `CF_OBJC_FUNCDISPATCHV` do the
  same for the per-type CF functions: a CF function called with an NS object
  sends the corresponding message instead of reading CF storage.
- `CFRetain`, `CFRelease`, `CFAutorelease` and retain-count queries route
  through `-retain`, `-release`, `-autorelease` and the runtime when the object
  is an Objective-C instance. `CF_IS_OBJC`, `CF_OBJC_FUNCDISPATCHV` and the
  runtime check use only public objc4 APIs; nothing writes objc4's private
  structures.
- CoreFoundation owns the concrete CF-backed classes, including the `__NSCF*`
  cluster members (`__NSCFType`, `__NSCFString`, `__NSCFConstantString`,
  `__NSCFBoolean`, `__NSCFNumber`), `NSNull`, `NSException` and `NSBlock`. It
  also owns the `NSObject (CoreFoundation)` and `NSObject (CFBridging)`
  categories and the `CFBridgedClasses.h` minimal message contracts. Foundation
  does not declare duplicate `__NSCF*` classes or redefine those categories.
- CoreFoundation declares only the messages it sends to bridged classes;
  Foundation owns the complete public headers. A class is implemented in the
  library its row names: Foundation, CoreFoundation or CFNetwork. A public
  header can still live in Foundation's SDK headers in each case (ADR-312).
- CFNetwork is a neighbour of this seam, not a second owner of it. Its 29 classes
  use CoreFoundation's bridge as it is and define no `CF_IS_OBJC` or bridge macro of
  their own; a message CoreFoundation must send to one of them is added to
  `CFBridgedClasses.h` like any other (ADR-293, ADR-313). Which of them are
  toll-free bridged to a CFNetwork C type, and how Foundation and CFNetwork link to
  or re-export each other, are not measured.
- One object has one storage. `CFArray` functions on an `NSArray`, an
  `NSArray` message on a `CFArray`, and subclasses that implement only the
  primitive methods all reach the same concrete object. There are no wrapper
  objects for a bridged type.
- Tagged pointers: `CF_IS_OBJC` treats a tagged pointer as Objective-C.
  Foundation's clusters must accept tagged instances and must not assume an
  object header. The class that registers each tagged class
  (`_objc_registerTaggedPointerClass`) is the library the Mac probe says owns
  that class: CoreFoundation for numbers, strings and dates, Foundation for
  `NSIndexPath` (O9). Foundation never parses or publishes the tag encoding.

Foundation's side of the seam is therefore limited to: public class/category
interfaces, class clusters whose concrete classes are in the measured image,
tagged-pointer registration where the measured owner is Foundation, and the
public NS primitives that CF's `CFBridgedClasses.h` contract expects. If a
future class needs a new bridge message, it is added to the CoreFoundation
contract and reviewed with O3, not added as a private Foundation shortcut.

## Dependencies

| Phase | Classes | Depends on |
|---|---|---|
| F1 | Root, collections, strings, numbers, data, exceptions, errors, pools, assertions | libobjc (NSObject), CoreFoundation + O3, ICU through CF |
| F2 | Runtime services, KVC/KVO, notifications, undo, invocation | F1, objc4 public runtime API, CFRunLoop where waiting |
| F3 | Text, locale, dates, calendars, formatters, sort descriptors | F1, CoreFoundation, ICU |
| F4 | URLs, files, bundles, streams, property lists, JSON, XML | F1, CoreFoundation, libSystem file APIs |
| F5 | Archives and secure coding | F1, F4 (property-list/XML support), objc4 runtime |
| F6 | Threads, locks, run loops, timers, operations, processes, caches, tables | F1, libdispatch, CoreFoundation run loop, pthreads, posix_spawn |
| F7 | Predicates, expressions, orthography, scripting, local services | F1-F6 |
| F8 | User defaults, XPC, distributed notifications, file coordination, extensions | launchd and cfprefsd; absent until they exist |
| F9 | `CFNetwork.framework`: URL loading and session, cookies, caches, credentials, hosts, network services; Foundation: `NSURLHandle` | F1, F2, F4, F6, networking and Security; absent until they exist |

No phase re-implements what CoreFoundation, ICU, libdispatch or objc4 already
does: `NSRunLoop` is on `CFRunLoop`, formatters on CF and ICU, `NSOperationQueue`
on libdispatch, and `NSObject` memory methods on objc4. F1 starts only after the
owner reviews F0 and PR 19 is on `main`; there is no bridge-free partial F1
(ADR-302).

## Memory rules

Every Foundation manifest file declares either manual retain/release or ARC,
never both. Files in the class-cluster implementations, any bridge-adjacent
categories that manage ownership directly, and any object with known-size inline
storage use manual retain/release. Categories, parsers, formatters, file and
process services, and other ordinary Objective-C code use ARC. The manifest
groups sources by setting `-fno-objc-arc` or `-fobjc-arc`; a file placed in both
groups fails the manifest check.

CoreFoundation owns the storage of CF-backed objects. Foundation never retains
or releases that storage separately; it uses the bridged ownership semantics
(`retain`/`release`/`autorelease` and `CFRetain`/`CFRelease`) so the object has
one refcount. Immutable copy of an immutable cluster object is a retain; mutable
copy creates an independent object. Copying never shares mutable storage.
`NSAutoreleasePool` uses the runtime/CF pool primitives; Foundation does not
implement a second autorelease pool. Out-of-memory paths return
`NSMallocException` where Cocoa raises, or an `NSError` where the API reports
one, and never leave a partially initialized object reachable.

## Thread rules

Objects that are immutable after publication are safe to share across threads
without a lock. Mutable objects are not internally synchronized unless the
class is explicitly documented as thread-safe (for example `NSCache`,
`NSNotificationCenter`, `NSOperationQueue`, `NSUserDefaults`, `NSProgress` and
`NSFileHandle`); every other mutable class requires the caller to serialize
access. Each class header or manifest comment records its rule when the class
is added. Foundation-owned locks are `os_unfair_lock`
(`os_unfair_recursive_lock` where recursion is required); no message or callback
is sent while a lock is held. A global lock is never placed on a common path.

## Errors and security

Programmer mistakes raise exceptions with Apple's names (`NSInvalidArgumentException`,
`NSRangeException`, `NSGenericException`, `NSInternalInconsistencyException`,
`NSMallocException`, and the class-specific names where Apple documents one).
Runtime failures return `NSError` with the Cocoa domain, documented code, and
relevant underlying error and user-info keys. Foundation does not substitute an
exception for an `NSError` API or return `nil` without an error where Cocoa
does not.

Archives, property lists, JSON, XML and plists are hostile input. Every parser
bounds depth, input size and collection counts without rejecting input that
macOS accepts. Secure-coding keyed archives enforce `NSSecureCoding` and an
explicit class allow list, and reject unknown or disallowed classes with a
documented error; the legacy unarchiving calls without an allow list behave as
they do on macOS (ADR-300). Decoders never allocate from an untrusted length
without checking the remaining input. Fuzzers cover every parser and unarchiver,
and ASan/UBSan runs are part of the phase gates.

## Order of the remaining work

The phase of a class in the table says what it belongs to; the work goes in this order, one
pull request per step, because of what depends on what and of what AppKit, CFNetwork,
QuartzCore and Swift need first.

1. Key-value observing (F2, rest).
2. Threads and the run loop (F6): the locks, `NSCondition`, `NSThread`, `NSRunLoop`, `NSTimer`,
   `NSPort`, `NSMachPort`, `NSProcessInfo`.
3. Dates and character sets (F3): `NSDate`, `NSTimeZone`, `NSCharacterSet`, `NSLocale`,
   `NSCalendar`, `NSDateComponents`, `NSScanner`. Files, URLs, property lists and archiving
   need them.
4. URLs, files and bundles (F4): `NSURL`, `NSURLComponents`, `NSURLQueryItem`, `NSFileManager`,
   `NSFileHandle`, `NSDirectoryEnumerator`, `NSBundle`, `NSPropertyListSerialization`,
   `NSJSONSerialization`, the streams, and the file methods of the collections.
   Then, before step 5, `NSAttributedString` and `NSMutableAttributedString` (F3) without the
   formatters: string drawing in AppKit and CoreText's bridge to `CFAttributedString` wait for
   them.
5. Operations and the other collections (F6): `NSOperation` and its queue, `NSHashTable`,
   `NSMapTable`, `NSPointerArray`, `NSPointerFunctions`, `NSCache`, `NSProgress`, `NSPipe`,
   `NSTask`.
6. Archiving (F5), with `initWithCoder:` and `encodeWithCoder:` on every class so far.
7. `NSUserDefaults` (F8), and Foundation's side of CFNetwork: the plain link to it and the
   re-export of its names one by one, so that a program built with `-framework Foundation`
   binds `NSURLSession` (ADR-530).
8. Text and formatting (F3): `NSRegularExpression`, the formatters,
   measurements and units, `NSSortDescriptor`, text checking, linguistic tagging, morphology.
9. Predicates and expressions (F7), and the predicate methods of the collections.
10. XML, metadata and file coordination (F4, F8).
11. Ports between processes and XPC (F6 rest, F8): message and socket ports, name servers,
    distributed lock and notifications, the XPC classes, user activity, item providers,
    extensions, background activity, the ubiquitous store, user notifications.
12. `NSURLHandle` (F9), the one class of that phase that is Foundation's.
13. Scripting and distributed objects (F7 rest).

The networking classes are not in this order: the class table gives CFNetwork as the library
of every F9 class but `NSURLHandle` (requests, responses, cookies, credentials, caches,
sessions, connections, `NSHost`, `NSNetService`), and they are built in `Frameworks/CFNetwork`
(ADR-313, ADR-530). Foundation gives that work `NSURL` and the streams (step 4) and
`NSOperationQueue` (step 5).

## Test plan

The Mac probes ran on macOS 26.3 (O1 to O10). They run again on macOS 26.5 with:

```sh
Tests/probes/run.sh foundation/classes foundation/values foundation/errors foundation/archives
```

`run.sh` records `macos.version` and `macos.target-match`; a run on 26.3 is kept
as a result but marked as not from 26.5. Every result is scrubbed of the user
name, home directory, host name and serial number. A class that a probe expects
but cannot find is printed as `class-missing`, never dereferenced or treated as
a crash.

For each class: normal use, limits, wrong input, subclassing with primitives
only, bridging in both directions, and many threads. Host tests run with the
sanitizers where the code allows it. On GRAPHYX the same tests run from the
userland image in `Tests/boot/smoke-userland.sh` on x86_64 and arm64. Those of
Apple's objc4 tests that use Foundation run in `Tests/boot/smoke-objc.sh`;
`Tests/conformance/objc4/known-failures.txt` names what the others wait for. `Tools/ci/objc-exports.sh` checks
that library, stub and spec agree; `Tools/ci/check-parity.sh` checks that the
Foundation parity ratchet rises and never falls. Benchmarks begin in F1 using
the same source on GRAPHYX and on a Mac; emulator results are reported only as
instruction counts and regressions, never as Mac-equivalent times.

## Open points

- The probes run again on macOS 26.5, and any library, class or value that differs
  from 26.3 is corrected then (ADR-290, ADR-308).
- Every x86_64 claim waits for a `translated=0` run on an Intel Mac. The Rosetta
  sections agree with arm64 and settle nothing.
- The library that defines each protocol is not measured; `name-image` is not proof.
- For CFNetwork, the dylib versions, the exports, the CF bridge types and the linking
  with Foundation are not measured.
- An empty allow list still decodes an `NSString` on 26.3. F5 must find out which
  classes macOS accepts without a listing before it enforces ADR-300.
- The limits of tagging are not measured.
- `NSBlock` and the `__NSCF*` classes are not in the 27.x public class index;
  their ownership follows PR 19 and the probe's image results.
- F8 and F9 remain blocked on launchd, cfprefsd, networking and Security, and
  are listed with their reasons rather than stubbed.
- Swift-only pages and Swift overlay names are documented in the table but
  deferred; no Swift runtime or overlay is faked in F1-F9 (ADR-305).
- PR 19's O3 work is on `main` and the 26.3 results are merged, so F1 may start on
  them after the owner's review of F0 (ADR-290, ADR-302). It does not wait for 26.5.

## F1a root design

The settled choices for F1a are recorded as ADR-314 to ADR-328. The concrete points:

### Superclasses and the CoreFoundation bridge

CoreFoundation defines `__NSCFString`, `__NSCFConstantString`, `__NSCFNumber`,
`__NSCFBoolean` and `__NSCFError`; Foundation defines `NSString`, `NSMutableString`,
`NSNumber` and `NSError`. CoreFoundation links Foundation upward and names these classes as
the superclasses of its own (`__NSCFString : NSMutableString`, `__NSCFConstantString :
__NSCFString`, `NSTaggedPointerString : NSString`, `__NSCFNumber : NSNumber`,
`__NSCFBoolean : __NSCFNumber`, `__NSCFError : NSError`), so dyld binds them and nothing is
changed at run time (ADR-327). Every process with CoreFoundation has Foundation: measured on
macOS 26.3 (arm64) with a C program that links CoreFoundation alone, where Foundation is loaded
before `main`, a string is `__NSCFString NSMutableString NSString NSObject`, a number
`__NSCFNumber NSNumber NSValue NSObject`, and they answer `hasPrefix:` and `stringValue`
(`Tests/probes/results/20261231-25D125-typed.txt`; R84 asks the same on 26.5).

dyld runs CoreFoundation's initializers, and those of a program that links it alone, before
Foundation's. What Foundation needs before its first use is therefore done by `+initialize`,
not by an initializer of the library.

The superclass of `__NSCFBoolean` is an assumption until R84 answers.

### Constant objects

Constant strings use clang's 32-byte CFString constant layout
(`isa`, `flags`, `bytes`, `length`), class `__NSCFConstantString` in CoreFoundation.
`NSConstantString` with the older 24-byte layout is not built (ADR-315). Constant numbers
(`NSConstantIntegerNumber`, `NSConstantFloatNumber`, `NSConstantDoubleNumber`) are
not built in F1a: the pinned `llvmorg-21.1.6` clang does not emit them and their
layout has not been measured on a Mac; they stay out of headers, sources and exports
until the `foundation/values` probe records the layout. Constant arrays and
dictionaries are `NSConstantArray` and `NSConstantDictionary` in CoreFoundation and are
left out for the same reason (ADR-498). The layout source is
`clang/lib/CodeGen/CGObjCMac.cpp`, `CGObjCCommonMac::GenerateConstantObject`
(llvm-project commit `154d2267b897`); number/array/dictionary constants remain an
open point, with the probes recording the class and first words on macOS.

### Owners

CoreFoundation owns `NSException`, `NSNull` and the four `__NSCF*` classes in F1a;
they are changed only in `Manifests/CoreFoundation/src`. Foundation owns `NSString`,
`NSMutableString`, `NSNumber`, `NSValue`, `NSConcreteValue`,
`NSError`, `NSAutoreleasePool` and `NSAssertionHandler` in `Frameworks/Foundation/src`.
libobjc owns `NSObject`.

### Tagged pointers

CoreFoundation registers the number, string and date classes; Foundation registers
`NSIndexPath` in F1b. The 26.3 samples show runtime small integers (`__NSCFNumber`),
short ASCII strings (`NSTaggedPointerString`) and dates (`__NSTaggedDate`) tagged,
while constant numbers, booleans, doubles, large integers, long strings and non-ASCII
strings are not tagged. F1a tags only ASCII strings of at most 7 bytes and small
signed integers (40 bits); dates are not built in F1a. The exact thresholds are an
open point.

### NSLog

`NSLog` writes one line per call to standard error. The system log is an open point
until there is a daemon to receive the message. Formatting is
delegated to CoreFoundation (ADR-318, ADR-319). On macOS 26.3 the line is
`2026-12-30 23:04:35.419 foundation-nslog-arm64[68841:817081] graphyx-nslog 42` (O11,
`nslog-begin`): the local date and time with three digits after the second, the program,
the process and thread numbers in brackets, and the message. The same on 26.5 is open
(ADR-319).

### What the Mac answered to the assumptions of F1a

Request R15 asked for the values that the F1a programs mark as assumed. On macOS 26.3
(O13) these were not what F1a had, and the code and its tests now have the Mac's. The same run
on 26.5 has to confirm them. Not every marked value has been compared yet.

| Question | macOS 26.3 | F1a had |
|---|---|---|
| `[string hasPrefix:@""]` (`string-empty`) | NO | YES |
| `[value isEqual:number]`, both holding the int 5 (`value-equal`) | YES; the reverse is NO | NO both ways |
| Two bytes of UTF-16 without a mark, `NSUnicodeStringEncoding` (`mark case=utf16-none`) | read as big-endian | read in the order of the machine |

`hasSuffix:@""` is now NO too, which is assumed: `CFStringHasSuffix` in the published source says
so. R15 asks it since.

## F1c values

`NSUUID`, `NSDecimal` with its twelve C functions, `NSDecimalNumber`,
`NSDecimalNumberHandler`, `NSDecimalNumberBehaviors`, `-[NSNumber decimalValue]` and
`NSAffineTransform`. The decisions are ADR-545 to ADR-549. The expected values were measured
on macOS 26.3 (25D125), arm64 and x86_64 under Rosetta, with the probes `foundation/uuid`,
`foundation/decimal`, `foundation/decimal-number` and `foundation/affine-transform` (O15 to
O22, requests R60 to R63); 26.5 and a native x86_64 Mac are not measured.

### Parts

| File in `Frameworks/Foundation/src` | What it holds |
|---|---|
| `Decimal.c`, `Decimal.h` | the arithmetic, in plain C without any system type of Foundation |
| `Allocation.m` | makes an object or raises `NSMallocException` |
| `NSDecimal.m` | the exported C functions and the text with a locale |
| `NSDecimalNumber.m` | the number, its placeholder, the handler, `decimalValue` of `NSNumber` |
| `NSUUID.m` | `NSUUID` and the hidden class `__NSConcreteUUID` that `+alloc` gives |
| `NSAffineTransform.m` | the transform |

`NSDecimalNumber` is an `NSNumber` that CoreFoundation reads through `_cfNumberType` and
`_getValue:forType:`, the two messages of ADR-321, so `CFNumberGetValue` and `CFEqual` work
without a change to CoreFoundation.

### Rules

- **NSDecimal.** 20 bytes: a signed exponent of 8 bits, a length of 4 bits, sign, compact flag,
  18 reserved bits and eight 16-bit words, lowest first. Length 0 with the sign set is NaN.
- **Adding** brings both numbers to one exponent (`NSDecimalNormalize`): the number with the
  higher exponent is scaled up as far as 128 bits hold it exactly; if they do not, it is scaled
  by 10^38, 33, 28, 24, 19, 14, 9, 4 or 0, by its length in words, and the other one loses its
  last digits. Only then is loss of precision reported, and only by adding and normalizing.
- **Multiplying and dividing** keep 128 bits and cut off the rest. A quotient is the left mantissa
  times 10^38 divided by the right one.
- **The rounding mode** given to the arithmetic functions has no effect; `NSDecimalRound` alone
  rounds. `NSRoundDown` goes to minus infinity, `NSRoundUp` to plus infinity.
- **A power** of 2^63 or more is a negative one: 2 to `NSUIntegerMax` is 0.5.
- **NaN** is below every other `NSDecimalNumber` and equal to itself. Against any other number an
  `NSDecimalNumber` compares as its `doubleValue` does (ADR-322).
- **Reading a double** has two rules. `+[NSDecimalNumber numberWithDouble:]` scales it in steps of
  ten to 64 bits, so 1/3 is 0.333333333333333248. `-[NSNumber decimalValue]` takes 16 significant
  digits, 7 for a float, so 1/3 is 0.3333333333333333.
- **`longLongValue`** and its unsigned and long forms scale the low 64 bits of the mantissa, so
  the value of 9223372036854775807.9 is 0 and that of NaN is 9. `doubleValue` goes in steps of
  ten and is not always the nearest double: 1e23 reads 9.9999999999999992e22.
- **Behaviors.** The scale is asked first, then the mode, then the operation runs, and an error is
  put to the behavior. A nil behavior means scale 0. The default behavior belongs to a thread.
- **NSUUID** reads exactly 36 characters 8-4-4-4-12, prints capitals, compares unsigned bytes and
  hashes them as `CFHashBytes`. A subclass does not store bytes: its two initializers return nil.
- **NSAffineTransform.** Translating, scaling and rotating come before what is there. A
  determinant of at most 2^-52 has no inverse and raises `NSGenericException`.

### Where the expected values come from

| Expected values | Origin |
|---|---|
| layout, encoding and constants of `NSDecimal`; canonical results; every rule above | measured |
| parsing, texts, conversions, hashes, exceptions with name and reason, order of the behavior's calls | measured |
| UUID forms accepted and refused, version and variant, subclasses, nil arguments | measured |
| products, inverse, its limit, nil arguments, hash and texts of the transform | measured |
| fused products on arm64, unfused on x86_64 | measured, x86_64 under Rosetta |
| multiplying or raising to an exponent below -128 is NaN with `NSCalculationUnderflow` | documented |
| rounding modes and calculation errors as named values | documented |
| powers of 2^63 and the scale `NSIntegerMin` | assumed: the same rule as their neighbours |
| words of the mantissa past the length are never read | assumed |
| lengths over 8 count as 8 | assumed |
| a `NULL` decimal is not allowed and ends the program | assumed |
| out of memory raises `NSMallocException` | assumed, as `NSString` and `NSValue` do |

### Differences from macOS

Meant:

1. Multiplying and raising to a power below the least exponent give NaN and
   `NSCalculationUnderflow`. macOS wraps the exponent: 1e-128 times 1e-128 is 1 there (ADR-546).
2. The scale `NSIntegerMin` and the power 2^63 give a result. macOS traps (ADR-546).
3. Conversions out of range give the arm64 result on x86_64 too (ADR-547).
4. Words past the length are ignored. macOS reads them in some functions (ADR-548).
5. A zero with a length above 0, which no function makes, is added as a plain zero; macOS leaves
   the compact flag of the sum set.
6. The classes that hold static numbers and the bridge to Swift do not exist, and the sizes of
   the objects differ: 32 bytes for a number and 16 for a handler, 16 and 32 on macOS.
7. `NSString` is not accepted as an operand. macOS does, through a method it does not document.
8. A mixed comparison of an integer and a decimal is exact in the sense of ADR-322.
9. `-[NSDecimalNumber isEqualToValue:]` of nil is NO. macOS crashes.
10. `-[NSUUID compare:]` of nil compares with sixteen zero bytes, as on arm64. On x86_64 macOS
    the result for the zero UUID differs, so it appears to depend on bytes it never set.
11. `+notANumber` is one object from the first call on. On macOS threads that ask for it first at
    the same time can get different ones.
12. Clang's constant numbers do not exist here. On macOS `[@(1.0 / 3) decimalValue]` of such a
    constant follows the rule of `numberWithDouble:`; here it follows that of `NSNumber`.
13. A decimal separator that is also an exponent mark or a sign ("e", "E", "-", "+", "e-") is read
    as the separator wherever one may stand. macOS reads the mark: with the separator "e",
    "6045e072" is 6045e72 there and 6045.072 here, and with "-", "1-5" is 1 there and 1.5 here.

Copied although they look like mistakes, for the owner to know: the two readings of a double,
the wrapped exponent of doubles near 1e-110, the low 64 bits in `longLongValue`, a quotient too
small to hold that reads as NaN without an error, 0 to a negative power as NaN without an error,
1 divided by 1e91 and 10 to the power -100 as NaN with `NSCalculationUnderflow` although both
numbers can be written, separators of several characters printed backwards, and zero matrices
for nil transforms.

### Missing

- `NSCoding` and `NSSecureCoding` of `NSUUID`, `NSDecimalNumber`, `NSDecimalNumberHandler` and
  `NSAffineTransform`, with `initWithCoder:`, `encodeWithCoder:`, `supportsSecureCoding` and
  `classForCoder` (F5). The headers do not declare them.
- `-[NSScanner scanDecimal:]` and `NSDecimalNumber` in `NSNumberFormatter`, with those classes.
- `NSPurgeableData`, `NSOrderedCollectionDifference` and `NSOrderedCollectionChange`, after F1b.

### Tests

- `Tests/host/foundation_decimal` runs `Decimal.c` against exact arithmetic on decimal digits
  and against measured values, under ASan and UBSan, on Linux and on a Mac.
- `foundation-uuid.m`, `foundation-decimal.m` and `foundation-transform.m` in
  `Tests/images/userland` run in the image on both processors.
- `Tools/ci/run-host-suites.sh` runs that suite on Linux with clang and gcc and on a Mac.
- `Tests/host/foundation_values/memory.m` makes each allocation of F1c fail in turn, uses up the
  `pthread` keys, and counts blocks for leaks.
- `Tests/host/foundation_values/run.sh` compares with Apple's Foundation on a Mac, line by line:
  the four probes, random values, the image checks, threads. `exceptions.txt` names each difference allowed.
  `run.sh speed` measures both. The usage is `run.sh [compare|speed] [arm64|x86_64]...`;
  `ROUNDS` and `SEED` set the random comparison.

## F1b collections and data design

The choices are ADR-329 and ADR-490 to ADR-501. F1b lands in two changes: collections, data
and `NSError.userInfo` first; counted sets, index sets, index paths, the methods that take
or give index sets, and the class of `CFError` second.

Words used below: **measured** is a line of `Tests/probes/results` (macOS 26.3, arm64),
**documented** is Apple's public documentation or published source, and **assumed** is
neither, with a question in the probe `Tests/probes/foundation/collections` (R40).

### Where the code is

| Part | Library | Files |
|---|---|---|
| `NSArray`, `NSDictionary`, `NSSet`, `NSOrderedSet`, their mutable classes, `NSEnumerator`, and the hidden classes behind them | CoreFoundation (measured) | `Manifests/CoreFoundation/src` |
| `NSData` and `NSMutableData`: the primitives and what CoreFoundation sends | CoreFoundation (measured) | `Manifests/CoreFoundation/src` |
| `_NSInlineData`, `_NSZeroData`, `NSConcreteData`, `NSConcreteMutableData`, `_NSPlaceholderData` | Foundation (measured) | `Frameworks/Foundation/src` |
| Creating data, Base64, searching in data | Foundation (assumed) | `Frameworks/Foundation/src` |
| `NSIndexSet`, `NSIndexPath`, `NSCountedSet` | Foundation (measured) | `Frameworks/Foundation/src` |
| `__NSCFError` | CoreFoundation (measured) | `Manifests/CoreFoundation/src/NSError.m` |
| Methods of collections that take or give an `NSIndexSet` | Foundation (it has the class; CoreFoundation cannot name it) | `Frameworks/Foundation/src` |

The public headers are Foundation's (ADR-312). CoreFoundation's sources keep to
`CFBridgedClasses.h` (ADR-311), and `CFCollections.h` declares what its collection classes
send each other.

### Which class serves which object

| Object | Class | Storage |
|---|---|---|
| empty array | `__NSArray0` (measured) | one object for the process |
| array of one | `__NSSingleObjectArrayI` (measured) | class and object, 16 bytes |
| array of more | `__NSArrayI` (measured) | class, count and the objects in one block |
| mutable array | `__NSArrayM` (measured) | `CFArray`'s deque |
| array of a CF function | `__NSCFArray` (measured) | `CFArray` |
| empty dictionary | `__NSDictionary0` (measured) | one object for the process |
| dictionary of one | `__NSSingleEntryDictionaryI` (measured) | class, key and object |
| dictionary of more | `__NSDictionaryI` (measured) | `CFBasicHash` |
| mutable dictionary | `__NSDictionaryM` (measured) | `CFBasicHash` |
| dictionary of a CF function | `__NSCFDictionary` (measured) | `CFBasicHash` |
| empty set | `__NSSetI` (assumed) | one object for the process |
| set of one | `__NSSingleObjectSetI` (measured) | class and object |
| set of more, mutable set, set of a CF function | `__NSSetI`, `__NSSetM`, `__NSCFSet` (measured) | `CFBasicHash` |
| ordered set, mutable ordered set | `__NSOrderedSetI`, `__NSOrderedSetM` (names measured) | the objects in order, and above eight of them a table from object to index |
| `-array` and `-set` of an ordered set | `__NSOrderedSetArrayProxy`, `__NSOrderedSetSetProxy` (names measured) | the ordered set itself |
| empty data | `_NSZeroData` (measured) | one object for the process |
| data of up to 64 KiB | `_NSInlineData` (assumed limit) | class, length and the bytes in one block |
| longer data, or bytes that are not copied | `NSConcreteData` | class, length, pointer, deallocator |
| mutable data | `NSConcreteMutableData` | class, length, capacity, pointer |
| data of a CF function | `__NSCFData` (measured) | `CFData` |
| index sets | `NSIndexSet`, `NSMutableIndexSet` | sorted ranges, one of them in the object (ADR-499) |
| index path of up to four small indexes | `NSIndexPath`, a tagged pointer (measured for one index) | in the pointer |
| longer index path, or with larger indexes | `NSIndexPath` | class, length and the indexes in one block |
| counted set | `NSCountedSet` | a mutable dictionary from object to count |
| error of a CF function | `__NSCFError` (name measured) | `CFError` (ADR-500) |
| `+alloc` | `__NSPlaceholderArray`, `__NSPlaceholderDictionary`, `__NSPlaceholderSet`, `__NSPlaceholderOrderedSet`, `_NSPlaceholderData` | one object each for the immutable and the mutable class |

`__NSArrayI_Transfer`, `__NSFrozenArrayM` and the other frozen classes, `NSSharedKeySet` and
`NSSubrangeData` are names that 26.3 has and that no measured public call gives. They are not
built. `sharedKeySetForKeys:` and `dictionaryWithSharedKeySet:` are built without a class of
their own: the documentation allows any object as the key set and only promises less memory.

### Growth, hashing and mutation

- An `__NSArrayM` grows as `CFArray` does: a deque of doubled capacity, so an insertion or a
  removal moves the shorter side and one at either end moves nothing. When the shorter side has
  no room, the free room is shared out again; the deque grows once less than a 32nd is free.
- A dictionary and a set grow through `CFBasicHash`'s table of primes, at a load below 0.62
  above the smallest sizes, and shrink again.
- A key's hash is `CFHash`, equality `CFEqual`; both reach `-hash` and `-isEqual:` of an object.
  An object is itself without a call.
- The hash of an array, a dictionary and a set is its count (measured for 2, 1 and 1), so equal
  collections of any class and of either library have equal hashes.
- `setObject:forKey:` copies a key that is new and keeps the one that is there. The CF functions
  retain the key, which is why CoreFoundation sends other selectors for them.
- Every change counts up a word in the storage. Fast enumeration, the block methods and the
  enumerators compare it, and raise `NSGenericException`, `*** Collection <class: address> was
  mutated while being enumerated.` For a subclass of a program's own the count stands in for it.
- An object leaves the storage before it is released, so its `-dealloc` finds the collection
  whole.

### Copies

`-copy` of an immutable collection or data is the object itself (measured), of a mutable one a
new immutable object of the class its count asks for (measured), and `-mutableCopy` always a new
mutable one (measured). A subclass of a program's own gets a real copy: whether it changes is
not known. The objects in a collection are never copied, unless `copyItems:` says so.

### What CoreFoundation sends to a subclass

A subclass with only the primitives below works with every CF function, because the public
classes implement the rest on them. The table in `CFBridgedClasses.h` is the whole contract.

| Class | Primitives |
|---|---|
| `NSArray` | `count`, `objectAtIndex:` |
| `NSMutableArray` | and `insertObject:atIndex:`, `removeObjectAtIndex:`, `addObject:`, `removeLastObject`, `replaceObjectAtIndex:withObject:` |
| `NSDictionary` | `count`, `objectForKey:`, `keyEnumerator` |
| `NSMutableDictionary` | and `setObject:forKey:`, `removeObjectForKey:` |
| `NSSet` | `count`, `member:`, `objectEnumerator` |
| `NSMutableSet` | and `addObject:`, `removeObject:` |
| `NSOrderedSet` | `count`, `objectAtIndex:`, `indexOfObject:` |
| `NSMutableOrderedSet` | and `insertObject:atIndex:`, `removeObjectAtIndex:`, `replaceObjectAtIndex:withObject:` |
| `NSData` | `length`, `bytes` |
| `NSMutableData` | and `mutableBytes`, `setLength:` |

A primitive that a subclass leaves out raises `NSInvalidArgumentException`.

### Threads and ownership

An immutable collection or data may be read from any number of threads, and so may a mutable
one while no thread changes it: a read never writes, not even a cache. The shared empty objects
and the placeholders are made once and ignore `retain` and `release`. All files are manual
retain and release (ADR-297). `NSEnumerationConcurrent` and `NSSortConcurrent` run the block on
`dispatch_apply`; the caller sees them end before the method returns.

### Errors

| Mistake | Exception | Text |
|---|---|---|
| `addObject:nil`, `insertObject:nil` | `NSInvalidArgumentException` | `*** -[__NSArrayM insertObject:atIndex:]: object cannot be nil` (measured) |
| index past the end | `NSRangeException` | `*** -[__NSArrayM objectAtIndex:]: index 5 beyond bounds [0 .. 1]` (measured), `... for empty array` when there is none (measured) |
| an argument of another class for `addObjectsFromArray:` or `unionSet:` | `NSInvalidArgumentException` | `*** -[NSMutableArray addObjectsFromArray:]: array argument is not an NSArray`, `*** -[NSMutableSet unionSet:]: set argument is not an NSSet`, also for a hidden class (measured) |
| nil in a list of objects | `NSInvalidArgumentException` | `*** -[__NSPlaceholderArray initWithObjects:count:]: attempt to insert nil object from objects[0]` (assumed) |
| nil object or key for a dictionary | `NSInvalidArgumentException` | `*** -[__NSDictionaryM setObject:forKey:]: object cannot be nil (key: k)`, `key cannot be nil` (assumed) |
| a mutating message to an immutable CF object | `NSInternalInconsistencyException` | `-[__NSCFArray addObject:]: mutating method sent to immutable object` (assumed) |
| a capacity or a count that no memory holds | `NSInvalidArgumentException` | `*** -[__NSPlaceholderArray initWithCapacity:]: capacity (N) is ridiculous` (assumed) |
| no memory | `NSMallocException` | `*** -[class selector]: no memory for N objects`, or `bytes` for data (assumed) |

`objectForKey:nil` gives nil (measured). `removeLastObject` of an empty array does nothing
(assumed; the documentation says that it raises `NSRangeException`, and request R40 asks). When an
exception ends a mutating method the collection is as it was before. The methods that insert or
replace objects at the indexes of an index set make several changes, and without memory for one of
them those before it stay.

### Speed and memory

`Tests/boot/bench-collections.sh` counts the instructions of each operation in the emulator,
whose clock counts them. They say nothing about the time on a Mac. On arm64, for each element or
byte (for all of it with no element, and for a new data object), and the same with the CF
functions in brackets:

| Operation, number of elements | 0 | 1 | 10 | 1,000 | 1,000,000 |
|---|---|---|---|---|---|
| array, create | 235 (1,219) | 893 (1,349) | 259 (269) | 173 (154) | 172 (148) |
| array, add | 1,156 (1,202) | 2,229 (2,092) | 612 (523) | 362 (302) | 365 (287) |
| array, insert first | 1,129 (1,195) | 2,203 (2,086) | 767 (672) | 469 (403) | 463 (387) |
| array, read | 8 (9) | 51 (59) | 36 (42) | 40 (40) | 40 (40) |
| array, find missing | 190 (59) | 364 (218) | 187 (163) | 167 (157) | 167 (157) |
| array, enumerate | 63 (28) | 130 (83) | 22 (45) | 10 (41) | 10 (41) |
| array, copy | 1,422 (1,226) | 2,291 (2,096) | 380 (342) | 154 (155) | 151 (148) |
| array, sort | 2,078 (1,276) | 3,181 (2,170) | 2,455 (1,767) | 7,463 (4,794) | - |
| array, bytes | 0 (48) | 16 (64) | 96 (128) | 8,192 (8,192) | 8,011,776 (8,011,776) |
| dictionary, create | 263 (2,167) | 1,268 (3,942) | 1,160 (1,094) | 1,071 (1,072) | 866 (856) |
| dictionary, set | 2,331 (2,167) | 4,335 (3,945) | 2,008 (1,915) | 2,660 (2,826) | 2,050 (2,078) |
| dictionary, look up | 8 (9) | 394 (669) | 664 (651) | 935 (928) | 388 (383) |
| dictionary, look up missing | 44 (55) | 188 (192) | 786 (772) | 347 (339) | 368 (368) |
| dictionary, enumerate | 167 (75) | 130 (212) | 100 (92) | 103 (97) | 126 (116) |
| dictionary, copy | 2,555 (1,370) | 4,534 (2,861) | 636 (637) | 391 (412) | 403 (429) |
| dictionary, set and remove | 2,320 (2,177) | 4,743 (4,378) | 2,635 (2,539) | 3,784 (4,054) | 5,000 (5,307) |
| dictionary, bytes | 0 (64) | 32 (128) | 288 (288) | 28,736 (28,736) | 38,043,712 (38,043,712) |
| set, create | 411 (2,068) | 923 (3,149) | 853 (849) | 863 (887) | 635 (664) |
| set, add | 2,123 (2,067) | 3,340 (3,148) | 1,554 (1,539) | 2,405 (2,555) | 1,766 (1,818) |
| set, look up | 8 (9) | 423 (677) | 665 (659) | 942 (936) | 394 (388) |
| set, enumerate | 98 (75) | 130 (210) | 100 (90) | 102 (95) | 125 (114) |
| set, copy | 1,201 (1,280) | 3,702 (2,073) | 386 (392) | 206 (216) | 216 (229) |
| set, bytes | 0 (48) | 16 (80) | 112 (160) | 14,336 (14,384) | 19,021,824 (19,021,872) |
| ordered set, create | 290 | 1,014 | 1,010 | 917 | 687 |
| ordered set, add | 1,760 | 2,814 | 2,696 | 4,221 | 2,803 |
| ordered set, insert first | 1,733 | 2,801 | 2,853 | 4,330 | 2,901 |
| ordered set, look up | 8 | 424 | 703 | 980 | 433 |
| ordered set, remove first | 1,808 | 3,215 | 2,717 | 3,008 | 4,704 |
| ordered set, enumerate | 111 | 198 | 29 | 10 | 10 |
| ordered set, bytes | 0 | 32 | 400 | 36,928 | 46,055,488 |
| index set, add | 771 | 930 | 464 | 190 | 184 |
| index set, add first | 742 | 898 | 498 | 296 | 390 |
| index set, remove first | 807 | 1,010 | 347 | 281 | 380 |
| index set, look up | 8 | 77 | 82 | 144 | 244 |
| index set, enumerate | 245 | 344 | 104 | 74 | 74 |
| index set, copy | 761 | 769 | 128 | 5 | 4 |
| index set, bytes | 64 | 64 | 224 | 16,448 | 19,021,888 |
| index path, create | 991 | 935 | 170 | 5 | 2 |
| index path, read | 8 | 132 | 76 | 74 | 74 |
| index path, compare | 115 | 157 | 14 | 6 | 6 |
| index path, bytes | 0 | 0 | 112 | 8,192 | 8,404,992 |
| counted set, add | 2,813 | 5,098 | 2,550 | 4,326 | 2,902 |
| counted set, look up | 8 | 956 | 911 | 1,188 | 641 |
| counted set, enumerate | 131 | 369 | 104 | 104 | 127 |
| counted set, copy | 4,105 | 5,483 | 774 | 290 | 303 |
| counted set, bytes | 80 | 144 | 240 | 28,688 | 38,043,664 |
| data, create | 453 (1,179) | 903 (1,186) | 911 (1,272) | 1,194 (1,616) | 372,208 (591,184) |
| data, append | 1,071 (1,603) | 1,657 (1,733) | 258 (289) | 131 (133) | 122 (129) |
| data, to Base64 | 1,707 | 2,727 | 288 | 16 | 14 |
| data, from Base64 | 2,722 | 3,105 | 344 | 34 | 31 |
| data, bytes | 0 (64) | 32 (64) | 32 (80) | 1,024 (1,280) | 1,015,840 (1,015,856) |

In the index sets no two indexes are next to each other, so each has a range of its own. `malloc`
can give a large block that it kept from before and that is larger than what was asked for: the
ranges of a million such indexes need 16,000,000 bytes.

The cost of an element does not grow with the number of elements, apart from the logarithm of a
sort and the misses of a larger table, so nothing here is quadratic. The rows `bytes` are what
`malloc` gives out for the whole collection of immutable objects: an empty one takes nothing, as
the process has one of each class. x86_64 has the same picture.

Compared with the published functions, copying a CFArray of a thousand objects takes less than
half the instructions, and appending to it a seventh less. Reading one element takes 11 more: the published
`CFArrayGetValueAtIndex` did not look at the class, and read any other array as a CFArray.

### Methods that wait

| Methods | Phase |
|---|---|
| `...ContentsOfFile:`, `...ContentsOfURL:`, `writeTo...`, `pathsMatchingExtensions:`, the file attributes of `NSDictionary`, `descriptionInStringsFileFormat`, `initWithContentsOfMappedFile:` | F4 |
| `...UsingPredicate:` | F7 |
| `...UsingDescriptors:` | F3 |
| `addObserver:...`, `removeObserver:...` on collections, collection operators in key paths | F2 |
| `initWithCoder:`, `encodeWithCoder:`, and the methods of `NSCoder` for points, sizes and rectangles | F5 |
| `compressed...`, `decompress...` of data | when the system has a compression library |
| `shuffledArray`, `shuffledArrayWithRandomSource:` (GameplayKit), OBEX headers (IOBluetooth), `section`, `row`, `item` and collection views (AppKit) | with those frameworks |

## F1d ordered differences, purgeable data and simple strings

The class table assigns `NSOrderedCollectionChange` and `NSOrderedCollectionDifference` to
Foundation (F1), and `NSPurgeableData` is an `NSMutableData` subclass conforming to
`NSDiscardableContent`; `NSSimpleCString` is the plain 8-bit `NSString` storage class.

### Ordered collection differences

`differenceFromArray:...`, `orderedSetByApplyingDifference:` and their mutating counterparts
work on the same core in `Frameworks/Foundation/src/NSCollectionDifferenceCore.c`, written in C
so it can be compared with macOS in one process (`Tests/host/foundation_difference`, 1,000,000
fixed and random cases in both trace builds, 0 failed on macOS 26.3). The direction is
Apple's (measured, R200): `[receiver differenceFromArray:other]` holds removals at indexes of
`other` and insertions at indexes of `receiver`, and applied to `other` gives `receiver`.
Removals are listed ascending, insertions ascending; enumeration yields removals from the
highest index down and then insertions from the lowest index up; apply removes from the
highest index down and inserts from the lowest index up.

The diff is Myers' shortest edit script over the objects' hashes with `-hash`/`-isEqual:`
(or the caller's block). Up to an edit distance of 1024 the trace is recorded; deeper diffs
fall back to the linear-space middle-snake recursion, so memory is O(N+M) plus a trace of at
most 4 MiB for any input. With the objects' own equality each object is hashed once, equal
objects get one number, and objects with no equal on the other side are set aside before the
search, which then compares integers. A
million equal objects and a million different ones both finish (suite linear build,
`-DDIFFERENCE_TRACE_DEPTH=0UL`).

Moves with `NSOrderedCollectionDifferenceCalculationInferMoves` are inferred only for an
object that appears exactly once among removals and exactly once among insertions; with a
duplicate on either side no move is reported, as macOS 26.3 does (R200 `duplicate-infer`).
A difference built with a custom equivalence block and `InferMoves` raises
`NSInvalidArgumentException` "Inferring moves is not supported when using a custom
equivalence test"; a nil `other` raises "Cannot diff nil parameter"; mismatched counts in
`initWithInsertIndexes:...` raise "Count of inserted objects does not match count of inserted
indexes" (and the removed variant). `arrayByApplyingDifference:` returns nil when a removal
index is out of range, an insertion index is past the end or an inserted object is nil, each
step taken in turn; the removed objects are not compared. `applyDifference:` checks nothing
first: it does the steps, and what raises is the collection's own method (R200
`mutable-after-failure`, `reverse-omit`). Applying to an ordered set skips an insertion whose
object is already a member.

Differences from macOS 26.3 (each deliberate):
- A nil equivalence block or nil transform block raises `NSInvalidArgumentException`; macOS
  crashes (signal 11, R200 `equivalence nil-block`, `shape transform-nil-block`).
- `debugDescription` is `description` followed by ` ()`.
- `NSOrderedCollectionDifference` is not `NSCopying` or `NSSecureCoding`, matching macOS
  (R200 `shape difference copying=0 coding=0`).
- A change's `debugDescription` (`<NSOrderedCollectionChange: 0x...>(insertion of object ...
  at index N associated with index M)`) follows the measured R200 spelling; addresses differ
  and are not compared.

### NSPurgeableData

`NSPurgeableData` is Foundation's (`Frameworks/Foundation/src/NSPurgeableData.m`). Its bytes
are a purgeable region of the VM (`vm_allocate` with `VM_FLAGS_PURGABLE`,
`vm_purgable_control`). It starts with one content access; `beginContentAccess` increments
and `endContentAccess` decrements. While an access is held the region is nonvolatile,
`discardContentIfPossible` does nothing, `isContentDiscarded` is NO and the bytes stay, for
every size (R201, all of whose lines were taken with an access held). When the last access
ends the region becomes volatile and the kernel may empty it; `beginContentAccess` makes it
nonvolatile again and returns NO, for good, when the kernel says it was emptied, and
`isContentDiscarded` asks the kernel. One unfair lock guards the count and the state, as a
cache discards from any thread. `setLength:` above `LONG_MAX` raises `NSMallocException`.

Not measured, and asked of a Mac (R243): everything with the access count at zero. Until then
a read or a write without an access raises `NSGenericException`, `endContentAccess` without
one raises it too, and `discardContentIfPossible` at zero frees the region.

`autoContentAccessingProxy` of an object that adopts `NSDiscardableContent` returns an
`NSAutoContentAccessingProxy`, an `NSProxy` subclass (`isProxy=1`, `isKindOfClass:` the
target's, R201) that holds one content access for as long as it lives and passes every
message on; it is nil when the access is refused, and nil for any other object (R201 `plain
class=(nil)`).

### The numbers a string starts with

`intValue`, `integerValue`, `longLongValue`, `floatValue`, `doubleValue` and `boolValue` are
methods of `NSString`, so every kind of string has them; key-value coding asks a string for them
when it sets a number (measured, R68). The reader is plain C (`src/NSStringNumber.c`, host suite
`foundation_string_number`) and does what the documentation says: it skips the white space set,
takes one sign and ASCII digits, a full stop and an exponent for the real numbers, gives the end
of the width beyond it, HUGE_VAL on overflow and 0 on underflow, and never reads for the user's
locale. What the documentation leaves open (line breaks, other digits, `inf`, `nan`,
hexadecimal, a sign before `Y`) waits for R250.

### The normal forms of a string

`decomposedStringWithCanonicalMapping`, `precomposedStringWithCanonicalMapping`,
`decomposedStringWithCompatibilityMapping` and `precomposedStringWithCompatibilityMapping` answer
Unicode's forms D, C, KD and KC (documented). They are ICU's (`unorm2`, in `libicucore`, which
Foundation links as macOS's does), not `CFStringNormalize`: measured in a boot against Unicode's
conformance file `NormalizationTest.txt` (Unicode 17, 20034 lines), CoreFoundation's normaliser
differs in 205 lines (Hangul sequences, U+01C4 with a mark below, characters newer than its
data) and changes the string in place once a character, so its time grows with the square of
the length; ICU's agrees with every line and takes time in proportion to the text. The text is
looked at once first (`unorm2_spanQuickCheckYes`), so text that is in the form already costs
that look and a copy. A surrogate that stands alone is kept. Only when ICU has no normaliser
(its data file is missing for the compatibility forms) does CoreFoundation's answer. The image
test runs the whole conformance file (`/usr/share/unicode/NormalizationTest.txt` in the userland
image). Open, R251: whether a Mac answers the same object for text that is normal already
(nothing here promises it), what it does with a surrogate that stands alone, which lines of the
file it differs on, and the same and the times for `CFStringNormalize`, which is ours to bring
to the Mac's behaviour later.

### NSSimpleCString

`NSSimpleCString` and its subclass `NSConstantString` have the public layout of `NSString.h`:
a class pointer, the bytes and their count, which a compiler writes for a string literal
under `-fconstant-string-class=NSConstantString`. Foundation makes none itself; it gives
them `length`, `characterAtIndex:` and `getCharacters:range:` (a byte is one character), and
an `NSConstantString` is never counted or freed. macOS 26.3 no longer creates an `NSSimpleCString` from
any public constructor (R202: tagged pointers and `__NSCFString`), so its existence is
compatibility with the class table. Index and range errors raise `NSRangeException` with
macOS's text.

## F2 runtime services

F2 is in progress on `wp/foundation-2-runtime`. Done so far: `NSNotification` (abstract class
and its concrete `NSConcreteNotification`) in `Frameworks/Foundation/src/NSNotification.m`,
and `NSNotificationCenter` (selector and block observers) in
`Frameworks/Foundation/src/NSNotification.m` and `NSNotificationCenter.m`, compared with
Apple's Foundation in one process by `Tests/host/foundation_notification` (61 cases from R66,
0 failed on macOS 26.3). Names are copied and userInfo/object retained;
object equality is pointer identity, userInfo is compared with `-isEqual:`, the hash is the
name's hash, `-copy` returns the same object, description is `Class address {name = ...}`.
Center behaviour measured and matched (R66): registration order delivery; snapshot at post
start, so an observer added during a post is first called by the next post; removal during a
post takes effect before the removed observer is reached; object matching is pointer identity
and nil is a wildcard; name matching is `-isEqual:`; a duplicated registration is called
twice and removing by name and object removes all matches; a deallocated observer is skipped
through zeroing weak storage (`-fobjc-weak` in `Manifests/Foundation/manifest.toml`); an
observer is retained during its call and released after; an exception from an observer
propagates and stops delivery; the recursive lock is not held during callbacks. Differences
from macOS 26.3 (deliberate): the center is not toll-free bridged to `CFNotificationCenter`
(vendored CoreFoundation has the header but no implementation), so description is
`<NSNotificationCenter: 0x...>`; posting on a non-nil `NSOperationQueue` raises
`NSGenericException` until F6 provides the queue; the block token's class is a plain-named
Foundation class.
`NSNotificationQueue` is in `Frameworks/Foundation/src/NSNotificationQueue.m`, compared in the
same suite (102 cases: 61 notification/center, 41 queue, 0 failed on macOS 26.3). Measured and
matched (R66): `+defaultQueue` is one queue per thread (pthread thread-specific data, weak on
the thread); `-init` uses the default center and `initWithNotificationCenter:nil` is accepted;
description is `<NSNotificationQueue: 0x...>`; the queue posts from the run loop of the thread
that enqueued each notification, through two `CFRunLoopObserver`s (`kCFRunLoopBeforeSources`
for `NSPostASAP`, `kCFRunLoopBeforeWaiting` for `NSPostWhenIdle`, neither on a zero-timeout
poll pass) registered in the entry's modes on the current run loop; nil or empty modes mean
the default mode, `NSRunLoopCommonModes` matches the common modes, a mode with no sources
never runs so nothing is posted; an entry is posted once, the first time its mode runs;
`NSPostNow`, `NSPostASAP`, `NSPostWhenIdle` are 3, 2, 1, styles 0, 4 and 5 enqueue and are
never posted; a nil notification raises `NSInvalidArgumentException` (reason text differs:
ours names the queue, macOS names `__NSArrayM`). Coalescing (OnName = 1, OnSender = 2, sender
by pointer identity, names by `-isEqual:`): a matching new notification is dropped in favour
of the oldest match (which keeps its place), newer waiting duplicates of that match are
removed too, a new ASAP notification replaces waiting idle matches, and matching ignores
modes; `NSPostNow` first removes the waiting matches; `dequeueNotificationsMatching:` with
mask 0 removes nothing, with both bits requires name and sender to match; the short form uses
both bits and nil modes. Observers are owned by the run loop and retain the queue, so a queue
released while it has waiting notifications still posts them; observers are removed when both
lists empty. Differences from macOS 26.3 (deliberate): the `forModes:` parameter is typed
`NSArray<NSString *> *` until F6 adds `NSRunLoop.h` and the `NSRunLoopMode` typedef (the same
type underneath); the queue is a plain Foundation class, not a toll-free bridge.
`NSMethodSignature` is in `Frameworks/Foundation/src/NSMethodSignature.m`, compared against
Apple in `Tests/host/foundation_signature` (587 cases over signatures, invocation,
forwarding, `NSProxy` and `NSProtocolChecker`, 0 failed on macOS 26.3 arm64).
Measured and matched (R66 and the follow-up probe): `signatureWithObjCTypes:` returns nil
for NULL and ""; the same type string returns the same instance; offsets between types
(`16`, `+0`) are skipped and are not part of the stored type, so `v@:` equals `v16@0:8`
with the same hash; class info in an object type (`@"NSString"`) is kept in the stored type
and in the hash but ignored by `-isEqual:`; qualifiers `r n N o O R V` are kept in the
stored type and take part in equality; `[[NSMethodSignature alloc] init]` is nil; the class
is `NSMethodSignature` and its superclass `NSObject`. Type text is normalised the way
macOS does: struct field names and bitfields collapse a struct to `{name}` (the size still
comes from the fields), a struct written without `=` stores `{}` and lays its content out
as fields (0 when a field is not a type), an incomplete struct field collapses its parent,
an array count outside 1..65536 collapses a struct that holds it and raises for a top-level
argument, and an overflowing array count raises "malformed array spec". Errors match
macOS's names and reasons: `NSGetSizeAndAlignment(): ...` for a bad type char or a
malformed struct, union, array, extended class info or extended block spec, and
`+[NSMethodSignature signatureWithObjCTypes:]: ...` for a dangling qualifier or pointer, a
union, a leading quote or digit, return arrays and array counts.
`frameLength` is 224 on arm64 when there are arguments (0 when there are none) plus the
bytes spilled past 8 integer and 8 vector registers, following AAPCS64: scalars and
non-homogeneous structs up to 16 bytes take 1 or 2 integer registers, larger structs one
register by reference, a homogeneous float aggregate of 1 to 4 same-type `f`/`d` members
takes that many vector registers, arrays take none, empty and bitfield-only structs take a
zero-size vector slot at 80 + 16·fpr and no register, and spilled arguments are stacked from
224 with natural alignment capped at 16 bytes, advancing by the memory size, rounded up to
8. Once an argument spills from a register bank (integer or vector) that bank closes for
the arguments after it while the other bank stays open, as the compiler lays them out; a
top-level union error reports the offset digits in front of the `(` Apple includes. `debugDescription` reproduces macOS's frame, memory, flags and modifiers lines: register
offsets 0, 8, ...; vector offsets 80, 96, ...; a struct on the stack or in integer registers
prints its fields at its own offset plus the field offset with adjust 0; a homogeneous
aggregate in vector registers prints each member at a 16-byte slot (size 16, adjust = size
− 16 for floats); a struct passed or returned by reference prints as an `out` pointer
`^{...}` with `modifiers {out}` in front of the struct at frame 0/0 whose fields print at
their memory offsets; below an explicit pointer every node prints frame 0/0 and memory
offsets only (an array that is the direct pointee also prints `isPointer`); a pointer to
void has no child and no flags; qualifiers stay part of the stored type text; characters
sit at the front of a struct's text. `is special struct return?` is always NO on arm64.
On x86_64 the places follow the System V standard (`MethodFrame.c`): the six general
registers at 0, the count of vector registers in `rax` at 48, the eight vector registers
from 64, the stack from 192 in words of 8 bytes; a structure is passed by its eightbytes
in general or vector registers, in memory above 16 bytes, a `long double` on the stack and
returned on the x87 stack, and a result in memory has its address in the first register
(`is special struct return?` is YES). These offsets are this project's own and are not
compared with macOS (request R240); what a program can see of them is `frameLength` and
`debugDescription`. Differences from macOS 26.3 (deliberate): macOS lets a homogeneous float aggregate whose vector
registers run past the eighth still take vector slots past the end of the save area
(`v@:dddddd{a=ddd}` ends at 176 + 48 with frame size 224); we place it on the stack per
AAPCS64 (frame 248), because a real callee reads the stack copy. `_typeString` and other
private methods are not provided.
`NSInvocation` is in `Frameworks/Foundation/src/NSInvocation.m`, its call and the entries
of forwarding for arm64 and x86_64 in `NSInvocationTrampoline.c`, where each argument is in
`MethodFrame.c` (plain C, tested on any host by `Tests/host/foundation_frame`), and the
forwarding half in `NSForwarding.m` (`+methodSignatureForSelector:`,
`+instanceMethodSignatureForSelector:`, `-methodSignatureForSelector:` and the process-wide
forward handlers installed with `objc_setForwardHandler`: one, and on x86_64 a second for a
result in memory; `-doesNotRecognizeSelector:` is CoreFoundation's); the header is
`NSInvocation.h`. Measured and matched on macOS 26.3 arm64: `invocationWithMethodSignature:`
returns nil for nil and raises `NSInvalidArgumentException` from the private frame initializer;
`alloc`/`init` is nil; `methodSignature` is the same object; arguments and the return value
live in the call frame after `invoke` so a callee may change them for the caller; returns
are read from the saved registers (vectors at 80 + 16·index) or the indirect buffer;
`getReturnValue:` before `invoke` gives zeros for scalar and struct returns and traps
(SIGTRAP) for a void return as macOS does; `retainArguments` retains object, block and
copied C-string arguments whether it is called before or after `setArgument:`, can be called
again, and retains an object return value when called after `invoke`; the target is not
retained by `setTarget:` (`argumentsRetained` stays NO; after `retainArguments` it is
retained like any argument, and the value an argument had is let go when it is set again,
request R241); an integer narrower than a register is passed widened by its sign; an
invocation made for a forwarded message has its own copy of what the sender passed by
address, so it may be kept; `invokeUsingIMP:` with a nil target
passes nil as the receiver and a NULL implementation ends the process (SIGSEGV) as on macOS;
`description` is `<NSInvocation: 0x…>` and `debugDescription` lists `return value`, `target`,
`selector` and one `argument N` line per argument with the same layout; `copy` returns the
same object. Forwarding follows the measured order: the runtime resolves with
`+resolveInstanceMethod:`, then `forwardingTargetForSelector:`, then
`methodSignatureForSelector:` (which resolves again through `class_getInstanceMethod`), then
`forwardInvocation:` and finally `doesNotRecognizeSelector:`; the invocation handed to
`forwardInvocation:` has target self, `argumentsRetained` NO and `numberOfArguments` from the
signature; `forwardingTargetForSelector:` returning another object skips the signature and
invocation steps; `resolveInstanceMethod:` adding a method answers the first send,
`resolveClassMethod:` covers class objects, and `respondsToSelector:` and
`methodSignatureForSelector:` both trigger resolution; unrecognized selectors name the
receiver's class (subclass included) or the class object. The signature closes a register
bank after an argument spills from it, so stacked aggregates that follow a spilled struct
land at the ABI offsets (`takeStructs:` with eight aggregates). Differences from macOS 26.3
(deliberate): `invoke` on an invocation whose selector is NULL raises
`NSInvalidArgumentException` with the `(null selector)` message instead of crashing, and
`getReturnValue:` before `invoke` on an indirect struct return gives zeros instead of
crashing (the suite skips that case on macOS and checks the nil selector under `OURS`).
`NSProxy` is in `Frameworks/Foundation/src/NSProxy.m` and `NSProtocolChecker` in
`Frameworks/Foundation/src/NSProtocolChecker.m`, compared against Apple in
`Tests/host/foundation_signature` (587 cases with the proxy and checker cases, 0 failed on
macOS 26.3 arm64). Measured and matched: `NSProxy` is a root class; `+alloc` allocates and
`+class` returns the class; a missing instance message goes to `methodSignatureForSelector:`
and then `forwardInvocation:` after `forwardingTargetForSelector:`, and the class's defaults
raise `NSInvalidArgumentException` with the measured `*** -[NSProxy ...] called!` texts;
class-side `+init`, `+dealloc` and `+finalize` raise their measured messages, class-side
`isKindOfClass:` and `isMemberOfClass:` are NO, `isSubclassOfClass:` walks superclasses,
`+retainCount` is `ULONG_MAX`, `+release`/`+autorelease`/`+retain`/`+copy` return self, and
`+performSelector:` variants check a NULL selector first and send the message.
`isKindOfClass:`, `isMemberOfClass:`, `conformsToProtocol:` and `respondsToSelector:` forward
through the signature and invocation when the subclass leaves them to `NSProxy`. `copy` and
`mutableCopy` return self. `NSProtocolChecker` is abstract: `+alloc` on the base returns the
private `NSConcreteProtocolChecker`, whose `-initWithTarget:protocol:` retains the target
(released in `-dealloc`); the base `-initWithTarget:protocol:` and a subclass's raise
`NSInvalidArgumentException` "abstract object ... Create a concrete instance!";
`+protocolCheckerWithTarget:protocol:` returns an autoreleased concrete instance. A required
protocol selector is always allowed, an optional one only when the target responds;
`respondsToSelector:` is target responds and allowed; `methodSignatureForSelector:` takes the
types from the protocol's method descriptions; `forwardingTargetForSelector:` returns the
target when allowed; a refused selector raises `*** NSProtocolChecker: target protocol does
not recognize selector: %s` (with the selector's trailing colon); a nil target answers with
zeros, a nil protocol refuses every selector, and the base `protocol`/`target` return nil.
Differences from macOS 26.3 (deliberate): `methodDescriptionForSelector:` is private and not
provided; on a checker `isKindOfClass:` and `isMemberOfClass:` abort by signal on macOS
(the suite reports `value=crash` on both) while ours raises `NSInvalidArgumentException`
with the protocol's refusal text. When `forwardingTargetForSelector:` returns another
object, the forward handler now places that object in the receiver register, so the
trampoline calls the method on the target, not on the original receiver.
`NSObject` key-value coding is in `Frameworks/Foundation/src/NSKeyValueCoding.m` with the
declarations in `include/Foundation/NSKeyValueCoding.h` (included from `Foundation.h`),
compared against Apple in `Tests/host/foundation_signature` (902 cases in all; the 315
NSObject cases of probe `foundation/kvc` now run against our category loaded on top of
Apple's Foundation in the same process, 0 failed on macOS 26.3 arm64). Measured and matched
(R66): a getter is the first zero-argument instance method found as `get<Key>`, `key`,
`is<Key>`, `_get<Key>` or `_key` (capitalising the key's first letter where shown) whose
return type KVC can box; a void getter is invoked and answers nil; a getter taking arguments
or returning an unsupported type is ignored. A setter is the first three-argument method
named `set<Key>:`, `_set<Key>:` or `setIs<Key>:`, its return type is ignored. Without an
accessor, the direct instance variables `_key`, `_is<Key>`, `key` and `is<Key>` are searched
in that order, only when `+accessInstanceVariablesDirectly` is YES, and an ivar of an
unsupported type is skipped. Who owns the object in such a variable is the runtime's answer
(`_class_getIvarMemoryManagement`, the rule of `object_setIvarWithStrongDefault`): strong or
weak as the class's layouts record, unretained only in a class compiled with ARC, and strong
where nothing is recorded, which is every class compiled without ARC and every class made at
run time; a set retains the new object and releases the old one there. Boxing follows the measured table: `c` → `numberWithChar:`,
`C` and `s` → `numberWithShort:`, `S` and `i` → `numberWithInt:`, `I`, `l` and `q` →
`numberWithLongLong:`, `L` and `Q` → `numberWithUnsignedLongLong:`, `f` → `numberWithFloat:`,
`d` → `numberWithDouble:`, `B` → `numberWithBool:`, `@`/`#` pass through, `{` → `NSValue`
whose `objCType` is the canonical struct type with field names removed
(`{CGPoint="x"d"y"d}` → `{CGPoint=dd}`). `D`, `(`, `^`, `*` and `:` are unsupported and
both the accessor and ivar searches skip them, ending in the undefined-key methods.
Unboxing a set value sends the kind's conversion selector (`charValue`, `intValue`,
`longLongValue`, `unsignedLongLongValue`, `floatValue`, `doubleValue`, `boolValue`) to the
object, so a wrong object raises `NSInvalidArgumentException` from the unrecognised selector,
and a struct is copied with `getValue:`; nil for a non-object raises `setValue:nil` via
`setNilValueForKey:`, whose default raises `NSInvalidArgumentException` with
`[<Class address> setNilValueForKey]: could not set nil as the value for the key <key>.`,
while nil for an object or Class store nil. `valueForUndefinedKey:` and
`setValue:forUndefinedKey:` raise `NSUnknownKeyException` (the `NSUndefinedKeyException`
constant) with the measured reason and a userInfo holding the receiver under
`NSTargetObjectUserInfoKey` and the key under `NSUnknownUserInfoKey`; a nil key raises
`NSInvalidArgumentException` naming the method. Key paths split on `.` (the empty path is the
single key `""`, `.` is two empty keys), reading navigates with `valueForKey:` at every
component and stops at a nil intermediate value, writing uses `valueForKey:` for every
component but the last and `setValue:forKey:` on the last, and a nil path raises naming the
path method. `valueForKey:` finds `self` and `class` as ordinary methods, so `self` answers
the receiver. `dictionaryWithValuesForKeys:` stores `NSNull` for nil values;
`setValuesForKeysWithDictionary:` sets each key. `validateValue:forKey:error:` calls
`validate<Key>:error:` when the receiver has it (four arguments) and answers YES when it
does not; `validateValue:forKeyPath:error:` navigates the path as a write does. `NSNull`
answers every key with itself.
Collection-get and mutable proxies live in `Frameworks/Foundation/src/NSKeyValueProxy.m`
(private header `NSKeyValueProxy.h`); the host suite's `collection-get`, `array-proxy`,
`set-proxy`, `mutable-array`, `mutable-set` and `mutable-ordered-set` sections run against
them (1106 cases in all, 0 failed). `valueForKey:` returns a cached proxy after the getter
search and before the ivar search: with `countOf<Key>` and `objectIn<Key>AtIndex:` or
`<key>AtIndexes:` it answers an `NSKeyValueArray` (or an `NSKeyValueOrderedSet` when
`indexIn<Key>OfObject:` is also present), with `countOf<Key>`, `enumeratorOf<Key>` and
`memberOf<Key>:` an `NSKeyValueSet`; otherwise it falls through to the getter and ivar
lookup (`countOf<Key>` alone, or only with `enumeratorOf<Key>`, then raises
`valueForUndefinedKey:`; when both array and set reading accessors exist the array proxy
wins; a normal getter `<key>` or `_<key>` wins over any proxy).
`mutableArrayValueForKey:`, `mutableSetValueForKey:` and
`mutableOrderedSetValueForKey:` (nil key raises `NSInvalidArgumentException` naming the
method; the `...ForKeyPath:` forms navigate with `valueForKey:` and ask the last object)
answer a cached mutable proxy on the receiver. A fast proxy needs both the insert and the
remove accessor: `insertObject:in<Key>AtIndex:` or `insert<Key>:atIndexes:`, and
`removeObjectFrom<Key>AtIndex:` or `remove<Key>AtIndexes:`; the array and ordered-set
proxies choose Fast1 when the reading accessors are also present (`countOf<Key>` and
`objectIn<Key>AtIndex:` or `<key>AtIndexes:`, plus `indexIn<Key>OfObject:` for ordered
sets) and Fast2 otherwise. Set proxies fast-path `add<Key>Object:` or `add<Key>:` with
`remove<Key>Object:` or `remove<Key>:`; without them they read
`[container valueForKey:key]`, copy it, mutate the copy and write it back with
`setValue:forKey:` (Slow). Without fast accessors, an instance variable found by the
KVC ivar search (only when the receiver has neither a getter nor a setter for the key and
answers YES to `accessInstanceVariablesDirectly`) is read and written directly (Ivar);
otherwise the Slow proxy is used. Measured call orders matched on macOS 26.3 arm64:
Fast1 reads with `countOf<Key>` and `objectIn<Key>AtIndex:` (or `<key>AtIndexes:` / range),
Fast2 reads with `valueForKey:`; a mutation sends the one-by-one selector when the receiver
has it and otherwise the bulk selector with a one-element index set; `addObjectsFromArray:`
and `insertObjects:atIndexes:` validate object count against index count
(`NSInvalidArgumentException`) and index bounds (`NSRangeException`); `removeObject:`
walks from the last index down and removes every equal object; `replaceObjectAtIndex:`
prefers `replaceObjectIn<Key>AtIndex:withObject:`, then a bulk replace
`replace<Key>AtIndexes:with<Key>:`, and otherwise removes and inserts; `setArray:` empties
by `removeAllObjects` and then adds. A Slow proxy reads `valueForKey:` on every access,
raising `NSInternalInconsistencyException` ("value for key ... is nil") when that answers
nil; its `setSet:` and `removeAllObjects` read the value only when the getter exists and
then write through `setValue:forKey:`, so a receiver with neither accessor raises
`setValue:forUndefinedKey` (measured). An Ivar proxy writes a nil mutable ivar as a new
empty mutable collection and leaves an existing ivar object in place, so mutating an
immutable value stored there raises the value's unrecognised selector.
Differences from macOS 26.3 (deliberate): the Notifying proxies that key-value observing
installs are not implemented yet; the private proxy classes carry their own initialisers
and helpers and their method lists are not compared; `NSOrderedSet` uses the same KVC
categories as the others.
Checkpoints when the run loop groups: the two measured lines with the watchers on
(`event/register-opens-group`, `event/explicit-group-inside`) ask the state after each step,
and the state asks `canRedo`, which posts a Checkpoint (measured, `notification/queries`). So
in those lines the Checkpoint in front of each state is read as the one of `canRedo`: the
group of the pass posts DidOpen alone, a begin posts Checkpoint then DidOpen, a close posts
Checkpoint, WillClose, DidClose and nothing after. Not measured apart: the same lines also fit
a `canRedo` that is silent with `groupsByEvent` and opens and closes that post one more
Checkpoint; R247 asks (`by-event-unasked`, `canRedo-by-event`).

`NSUndoManager` is in `Frameworks/Foundation/src/NSUndoManager.m`. Each of its two stacks is
a tree of groups; registering, opening and closing a group are constant time and
`removeAllActionsWithTarget:` is linear in both stacks. The group of a run loop pass is closed
by a run loop observer before the timers, in the order `NSUndoCloseGroupingRunLoopOrdering`
(macOS uses an ordered perform of `NSRunLoop`, which F6 brings). Targets are not retained,
`prepareWithInvocationTarget:` gives an `NSUndoManagerProxy` that records one message, and
the notifications, their order, the exceptions and their texts are the lines of R67. What no
line settles is request R247. Checked by `Tests/images/userland/foundation-undo.m` in the
booted system and, on a Mac, beside Apple's class by `Tests/host/foundation_undo`.

After the review of January 2027 (ADR-722, ADR-723): the notification center is a hash table
by name and object in plain C (`NotificationTable.c`, host suite
`foundation_notification_table`), so a post costs in proportion to the observers that match
and no lock is held while an observer runs; key-value coding finds the accessor or variable
of a key once for a class and keeps it in a table that is read without a lock, calls scalar
accessors through typed function pointers, and reads and writes object variables by their
ownership (strong, weak, unretained); a mutable proxy retains its container and not the
other way. `addObserverForName:object:queue:usingBlock:` with a queue raises until
`NSOperationQueue` exists (F6). Open questions are requests R243 to R248. Every F2 class has
a part in the `foundation` image program (`Tests/images/userland/foundation-*.m`), and
`Tests/host/foundation_headers` compiles each public header alone.

Known cost: the table of key-value coding only grows. An entry (a key's text and what was
found for it, under 100 bytes) is kept for every pair of class and key that was ever used, and
the entries of a class that was disposed of are unlinked, not freed, because a reader may
hold one without a lock. A program that makes and disposes classes without end, each used
with key-value coding, therefore grows by those entries; freeing them safely needs readers to
announce themselves, which is an open item and not done.

Open item: macOS's `NSSimpleCString` also answers `initWithCStringNoCopy:length:` (measured
method list, probe `simple-string`); who then owns the bytes is not measured, so the class
here has no such method yet.

Open in F2: key-value observing with shared observers and notifying proxies.

