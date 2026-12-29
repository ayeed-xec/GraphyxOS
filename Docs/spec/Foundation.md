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
`class_getImageName()`; the `Library` column below stays `pending-probe` until
its result is merged.

The boundaries known before the probe are:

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
- Foundation declares the complete public Objective-C interfaces; CoreFoundation
  sends only the messages named in its `CFBridgedClasses.h` contract (ADR-311).
  A class is implemented once, in the image the Mac probe reports. A public
  header may live in the Foundation framework even when the class image is
  CoreFoundation or libobjc (ADR-312).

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

`NSObject` is in `libobjc`; `NSException` and `NSNull` are already in
CoreFoundation from PR 19; every other class's library is `pending-probe`.
`NSBlock` and the `__NSCF*` classes are private-to-the-framework images and
appear in the bridge section rather than this public class table.

Phase assignment follows the order in the Foundation plan: F1 root and
collections, F2 runtime services, F3 text and locale, F4 files and serialization,
F5 archives, F6 concurrency and processes, F7 predicates/scripting/remaining
local classes, F8 daemon-dependent services, F9 networking and Security.
Swift-only pages are `Swift after F<n>` and are not Objective-C classes; they
are not built in F1-F9 (ADR-305). `objc4` is already on `main` from PR 16.

### Class and library table

| Class | Swift name | 27.x nodes | Availability | Phase | Library | Notes |
|---|---|---:|---|---|---|---|
| `JSONDecoder` | `JSONDecoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `JSONEncoder` | `JSONEncoder` | 1 | in 26.5 | Swift after F4 | pending-probe | Swift overlay; not an Objective-C class |
| `NotificationCenter.Notifications` | `NotificationCenter.Notifications` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C class |
| `NSAffineTransform` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSAppleEventDescriptor` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSAppleEventManager` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSAppleScript` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSArchiver` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSArray` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSAssertionHandler` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSAttributedString` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSAttributedStringMarkdownParsingOptions` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSAttributedStringMarkdownSourcePosition` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSAutoreleasePool` | — | 1 | in 26.5 | F1 | pending-probe | — |
| `NSBackgroundActivityScheduler` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSBlockOperation` | `BlockOperation` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSBundle` | `Bundle` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSBundleResourceRequest` | — | 2 | unknown | not built | — | no macOS availability in Apple docs; not built |
| `NSByteCountFormatter` | `ByteCountFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSCache` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSCachedURLResponse` | `CachedURLResponse` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSCalendar` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSCalendarDate` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSCharacterSet` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSClassDescription` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCloneCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCloseCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCoder` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSComparisonPredicate` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCompoundPredicate` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCondition` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSConditionLock` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSConnection` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSConstantString` | — | 1 | in 26.5 | F1 | pending-probe | — |
| `NSCountCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSCountedSet` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSCreateCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSData` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSDataDetector` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSDate` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSDateComponents` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSDateComponentsFormatter` | `DateComponentsFormatter` | 4 | in 26.5 | F3 | pending-probe | — |
| `NSDateFormatter` | `DateFormatter` | 4 | in 26.5 | F3 | pending-probe | — |
| `NSDateInterval` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSDateIntervalFormatter` | `DateIntervalFormatter` | 4 | in 26.5 | F3 | pending-probe | — |
| `NSDecimalNumber` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSDecimalNumberHandler` | — | 7 | in 26.5 | F1 | pending-probe | — |
| `NSDeleteCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSDictionary` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSDictionary.Iterator` | `NSDictionary.Iterator` | 2 | in 26.5 | Swift after F1 | pending-probe | Swift overlay; not an Objective-C class |
| `NSDimension` | `Dimension` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSDirectoryEnumerator` | `FileManager.DirectoryEnumerator` | 4 | in 26.5 | F4 | pending-probe | — |
| `NSDistantObject` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSDistantObjectRequest` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSDistributedLock` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSDistributedNotificationCenter` | `DistributedNotificationCenter` | 2 | in 26.5 | F8 | pending-probe | — |
| `NSEnergyFormatter` | `EnergyFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSEnumerator` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSError` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSException` | — | 2 | in 26.5 | F1 | CoreFoundation (PR 19) | already in CoreFoundation (PR 19) |
| `NSExistsCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSExpression` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSExtensionContext` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSExtensionItem` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSFileAccessIntent` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSFileCoordinator` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSFileHandle` | `FileHandle` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSFileManager` | `FileManager` | 4 | in 26.5 | F4 | pending-probe | — |
| `NSFileProviderService` | — | 4 | in 26.5 | F8 | pending-probe | — |
| `NSFileSecurity` | — | 2 | in 26.5 | F4 | pending-probe | — |
| `NSFileVersion` | — | 6 | in 26.5 | F4 | pending-probe | — |
| `NSFileWrapper` | `FileWrapper` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSFormatter` | `Formatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSGarbageCollector` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSGetCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSHashTable` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSHost` | `Host` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSHTTPCookie` | `HTTPCookie` | 4 | in 26.5 | F9 | pending-probe | — |
| `NSHTTPCookieStorage` | `HTTPCookieStorage` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSHTTPURLResponse` | `HTTPURLResponse` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSIndexPath` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSIndexSet` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSIndexSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSInflectionRule` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSInflectionRuleExplicit` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSInputStream` | `InputStream` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSInvocation` | — | 1 | in 26.5 | F2 | pending-probe | — |
| `NSInvocationOperation` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSISO8601DateFormatter` | `ISO8601DateFormatter` | 4 | in 26.5 | F3 | pending-probe | — |
| `NSItemProvider` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSJSONSerialization` | `JSONSerialization` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSKeyedArchiver` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSKeyedUnarchiver` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSKeyValueObservation` | `NSKeyValueObservation` | 1 | in 26.5 | Swift after F2 | pending-probe | Swift overlay; not an Objective-C class |
| `NSKeyValueSharedObservers` | — | 2 | in 26.5 | F2 | pending-probe | — |
| `NSKeyValueSharedObserversSnapshot` | — | 2 | in 26.5 | F2 | pending-probe | — |
| `NSLengthFormatter` | `LengthFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSLinguisticTagger` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSListFormatter` | `ListFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSLocale` | — | 6 | in 26.5 | F3 | pending-probe | — |
| `NSLocalizedNumberFormatRule` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSLock` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSLogicalTest` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSMachBootstrapServer` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSMachPort` | — | 3 | in 26.5 | F6 | pending-probe | — |
| `NSMapTable` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSMassFormatter` | `MassFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMeasurement` | — | 3 | in 26.5 | F3 | pending-probe | — |
| `NSMeasurementFormatter` | `MeasurementFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMessagePort` | `MessagePort` | 3 | in 26.5 | F6 | pending-probe | — |
| `NSMessagePortNameServer` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSMetadataItem` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSMetadataQuery` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSMetadataQueryAttributeValueTuple` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSMetadataQueryResultGroup` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSMethodSignature` | — | 1 | in 26.5 | F2 | pending-probe | — |
| `NSMiddleSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSMorphology` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMorphologyCustomPronoun` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMorphologyPronoun` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSMoveCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSMutableArray` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSMutableAttributedString` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMutableCharacterSet` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSMutableData` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSMutableDictionary` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSMutableIndexSet` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSMutableOrderedSet` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSMutableSet` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSMutableString` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSMutableURLRequest` | — | 3 | in 26.5 | F9 | pending-probe | — |
| `NSNameSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSNetService` | `NetService` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSNetServiceBrowser` | `NetServiceBrowser` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSNotification` | — | 2 | in 26.5 | F2 | pending-probe | — |
| `NSNotificationCenter` | `NotificationCenter` | 2 | in 26.5 | F2 | pending-probe | — |
| `NSNotificationQueue` | `NotificationQueue` | 2 | in 26.5 | F2 | pending-probe | — |
| `NSNull` | — | 2 | in 26.5 | F1 | CoreFoundation (PR 19) | already in CoreFoundation (PR 19) |
| `NSNumber` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSNumberFormatter` | `NumberFormatter` | 4 | in 26.5 | F3 | pending-probe | — |
| `NSObject` | — | 2 | in 26.5 | objc4 | libobjc | class in libobjc; CoreFoundation adds a category |
| `NSOperation` | `Operation` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSOperationQueue` | `OperationQueue` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSOrderedCollectionChange` | — | 5 | in 26.5 | F1 | pending-probe | — |
| `NSOrderedCollectionDifference` | — | 5 | in 26.5 | F1 | pending-probe | — |
| `NSOrderedSet` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSOrthography` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSOutputStream` | `OutputStream` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSPersonNameComponents` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSPersonNameComponentsFormatter` | `PersonNameComponentsFormatter` | 1 | in 26.5 | F3 | pending-probe | — |
| `NSPipe` | `Pipe` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSPointerArray` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSPointerFunctions` | — | 6 | in 26.5 | F6 | pending-probe | — |
| `NSPort` | `Port` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSPortCoder` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSPortMessage` | `PortMessage` | 3 | in 26.5 | F6 | pending-probe | — |
| `NSPortNameServer` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSPositionalSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSPredicate` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSPresentationIntent` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSProcessInfo` | `ProcessInfo` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSProgress` | `Progress` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSPropertyListSerialization` | `PropertyListSerialization` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSPropertySpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSProtocolChecker` | — | 3 | in 26.5 | F2 | pending-probe | — |
| `NSProxy` | — | 2 | in 26.5 | F2 | pending-probe | — |
| `NSPurgeableData` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSQuitCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSRandomSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSRangeSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSRecursiveLock` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSRegularExpression` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSRelativeDateTimeFormatter` | `RelativeDateTimeFormatter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSRelativeSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSRunLoop` | `RunLoop` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSScanner` | `Scanner` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSScriptClassDescription` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptCoercionHandler` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptCommandDescription` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptExecutionContext` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptObjectSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptSuiteRegistry` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSScriptWhoseTest` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSSecureUnarchiveFromDataTransformer` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSSet` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSSetCommand` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSSimpleCString` | — | 1 | in 26.5 | F1 | pending-probe | — |
| `NSSocketPort` | `SocketPort` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSSocketPortNameServer` | — | 2 | in 26.5 | F6 | pending-probe | — |
| `NSSortDescriptor` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSSpecifierTest` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSSpellServer` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSStream` | `Stream` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSString` | — | 3 | in 26.5 | F1 | pending-probe | — |
| `NSTask` | `Process` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSTermOfAddress` | — | 1 | in 26.5 | F3 | pending-probe | — |
| `NSTextCheckingResult` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSThread` | `Thread` | 2 | in 26.5 | F6 | pending-probe | — |
| `NSTimer` | `Timer` | 4 | in 26.5 | F6 | pending-probe | — |
| `NSTimeZone` | — | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUbiquitousKeyValueStore` | — | 4 | in 26.5 | F8 | pending-probe | — |
| `NSUnarchiver` | — | 2 | in 26.5 | F5 | pending-probe | — |
| `NSUndoManager` | `UndoManager` | 2 | in 26.5 | F2 | pending-probe | — |
| `NSUniqueIDSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSUnit` | `Unit` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitAcceleration` | `UnitAcceleration` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitAngle` | `UnitAngle` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitArea` | `UnitArea` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitConcentrationMass` | `UnitConcentrationMass` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitConverter` | `UnitConverter` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitConverterLinear` | `UnitConverterLinear` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitDispersion` | `UnitDispersion` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitDuration` | `UnitDuration` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitElectricCharge` | `UnitElectricCharge` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitElectricCurrent` | `UnitElectricCurrent` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitElectricPotentialDifference` | `UnitElectricPotentialDifference` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitElectricResistance` | `UnitElectricResistance` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitEnergy` | `UnitEnergy` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitFrequency` | `UnitFrequency` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitFuelEfficiency` | `UnitFuelEfficiency` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitIlluminance` | `UnitIlluminance` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitInformationStorage` | `UnitInformationStorage` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitLength` | `UnitLength` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitMass` | `UnitMass` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitPower` | `UnitPower` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitPressure` | `UnitPressure` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitSpeed` | `UnitSpeed` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitTemperature` | `UnitTemperature` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSUnitVolume` | `UnitVolume` | 2 | in 26.5 | F3 | pending-probe | — |
| `NSURL` | — | 2 | in 26.5 | F4 | pending-probe | — |
| `NSURLAuthenticationChallenge` | `URLAuthenticationChallenge` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLCache` | `URLCache` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLComponents` | — | 2 | in 26.5 | F4 | pending-probe | — |
| `NSURLConnection` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLCredential` | `URLCredential` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLCredentialStorage` | `URLCredentialStorage` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLDownload` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLHandle` | — | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLProtectionSpace` | `URLProtectionSpace` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLProtocol` | `URLProtocol` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLQueryItem` | — | 4 | in 26.5 | F4 | pending-probe | — |
| `NSURLRequest` | — | 3 | in 26.5 | F9 | pending-probe | — |
| `NSURLResponse` | `URLResponse` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSession` | `URLSession` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionConfiguration` | `URLSessionConfiguration` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionDataTask` | `URLSessionDataTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionDownloadTask` | `URLSessionDownloadTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionStreamTask` | `URLSessionStreamTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionTask` | `URLSessionTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionTaskMetrics` | `URLSessionTaskMetrics` | 6 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionTaskTransactionMetrics` | `URLSessionTaskTransactionMetrics` | 6 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionUploadTask` | `URLSessionUploadTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionWebSocketMessage` | — | 1 | in 26.5 | F9 | pending-probe | — |
| `NSURLSessionWebSocketTask` | `URLSessionWebSocketTask` | 2 | in 26.5 | F9 | pending-probe | — |
| `NSUserActivity` | — | 4 | in 26.5 | F8 | pending-probe | — |
| `NSUserAppleScriptTask` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSUserAutomatorTask` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSUserDefaults` | `UserDefaults` | 2 | in 26.5 | F8 | pending-probe | — |
| `NSUserNotification` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSUserNotificationAction` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSUserNotificationCenter` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSUserScriptTask` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSUserUnixTask` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSUUID` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSValue` | — | 2 | in 26.5 | F1 | pending-probe | — |
| `NSValueTransformer` | `ValueTransformer` | 2 | in 26.5 | F7 | pending-probe | — |
| `NSWhoseSpecifier` | — | 2 | in 26.5 | F7 | pending-probe | — |
| `NSXMLDocument` | `XMLDocument` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXMLDTD` | `XMLDTD` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXMLDTDNode` | `XMLDTDNode` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXMLElement` | `XMLElement` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXMLNode` | `XMLNode` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXMLParser` | `XMLParser` | 2 | in 26.5 | F4 | pending-probe | — |
| `NSXPCCoder` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXPCConnection` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXPCInterface` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXPCListener` | — | 2 | in 26.5 | F8 | pending-probe | — |
| `NSXPCListenerEndpoint` | — | 2 | in 26.5 | F8 | pending-probe | — |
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
definition library is `pending-probe`; the `foundation/classes` probe measures
the protocol count and the image of each protocol in Foundation,
CoreFoundation and libobjc.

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
  Foundation owns the complete public headers. When the Mac probe says a class
  image is Foundation, Foundation implements it there; when it says
  CoreFoundation, it is built or re-exported exactly as Apple does it. A public
  header can still live in Foundation's SDK headers in either case (ADR-312).
- One object has one storage. `CFArray` functions on an `NSArray`, an
  `NSArray` message on a `CFArray`, and subclasses that implement only the
  primitive methods all reach the same concrete object. There are no wrapper
  objects for a bridged type.
- Tagged pointers: `CF_IS_OBJC` treats a tagged pointer as Objective-C.
  Foundation's clusters must accept tagged instances and must not assume an
  object header. The class that registers each tagged class
  (`_objc_registerTaggedPointerClass`) is the library the Mac probe says owns
  that class; Foundation never parses or publishes the tag encoding. The probe
  records the public class and image for each tagged sample.

Foundation's side of the seam is therefore limited to: public class/category
interfaces, class clusters whose concrete classes are in the measured image,
tagged-pointer registration where the measured owner is Foundation, and the
public NS primitives that CF's `CFBridgedClasses.h` contract expects. If a
future class needs a new bridge message, it is added to the CoreFoundation
contract and reviewed with O3, not added as a private Foundation shortcut.

## Dependencies

| Phase | Foundation classes | Depends on |
|---|---|---|
| F1 | Root, collections, strings, numbers, data, exceptions, errors, pools, assertions | libobjc (NSObject), CoreFoundation + O3, ICU through CF |
| F2 | Runtime services, KVC/KVO, notifications, undo, invocation | F1, objc4 public runtime API, CFRunLoop where waiting |
| F3 | Text, locale, dates, calendars, formatters, sort descriptors | F1, CoreFoundation, ICU |
| F4 | URLs, files, bundles, streams, property lists, JSON, XML | F1, CoreFoundation, libSystem file APIs |
| F5 | Archives and secure coding | F1, F4 (property-list/XML support), objc4 runtime |
| F6 | Threads, locks, run loops, timers, operations, processes, caches, tables | F1, libdispatch, CoreFoundation run loop, pthreads, posix_spawn |
| F7 | Predicates, expressions, orthography, scripting, local services | F1-F6 |
| F8 | User defaults, XPC, distributed notifications, file coordination, extensions | launchd and cfprefsd; absent until they exist |
| F9 | URL session, cookies, caches, credentials, network services | networking and Security; absent until they exist |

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

## Test plan

The Mac probes are **not run in this workspace** because there is no Mac. The
owner runs them on macOS with:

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
userland image in `Tests/boot/smoke-userland.sh` on x86_64 and arm64. The objc4
tests that wait for Foundation run after F1. `Tools/ci/objc-exports.sh` checks
that library, stub and spec agree; `Tools/ci/check-parity.sh` checks that the
Foundation parity ratchet rises and never falls. Benchmarks begin in F1 using
the same source on GRAPHYX and on a Mac; emulator results are reported only as
instruction counts and regressions, never as Mac-equivalent times.

## Open points

- The Mac probe must fill the `Library` column, confirm which classes are
  tagged and which library registers each tagged class, and record the concrete
  cluster classes. Until then, every library value except `libobjc`,
  `NSException` and `NSNull` is `pending-probe` (ADR-290, ADR-296).
- `x86_64` and `arm64` results may differ; the owner should run both (Rosetta
  covers `x86_64` on an Apple silicon Mac).
- `NSBlock` and the `__NSCF*` classes are not in the 27.x public class index;
  their ownership follows PR 19 and the probe's image results.
- F8 and F9 remain blocked on launchd, cfprefsd, networking and Security, and
  are listed with their reasons rather than stubbed.
- Swift-only pages and Swift overlay names are documented in the table but
  deferred; no Swift runtime or overlay is faked in F1-F9 (ADR-305).
- PR 19's O3 work is on `main`. F1 now waits for the probe results and the
  owner's review (ADR-302).
